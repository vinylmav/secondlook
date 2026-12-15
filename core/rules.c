#include "sl_internal.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

_Static_assert(sizeof(sl_scratch_t) <= SL_SCRATCH_BYTES - 16u,
               "sl_scratch_t must fit inside SL_SCRATCH_BYTES with 16B alignment");

static float median_arr(float *arr, int n) {
    if (n <= 0) return 0.0f;
    for (int i = 1; i < n; i++) {
        float key = arr[i];
        int j = i - 1;
        while (j >= 0 && arr[j] > key) {
            arr[j + 1] = arr[j];
            j--;
        }
        arr[j + 1] = key;
    }
    if ((n & 1) != 0) return arr[n / 2];
    return 0.5f * (arr[n / 2 - 1] + arr[n / 2]);
}

static void summarize_channel(const int32_t *beats, const float *amps, int nbeats,
                              int n, sl_scratch_t *sc, int c) {
    int eval_start = (n > SL_EVAL_SAMPLES) ? (n - SL_EVAL_SAMPLES) : 0;

    sc->hr_mean[c]   = 0.0f;
    sc->hr_min5[c]   = 0.0f;
    sc->hr_max5[c]   = 0.0f;
    sc->hr_max17[c]  = 0.0f;
    sc->max_gap_s[c] = (float)(n - eval_start) / (float)SL_FS;
    sc->rr_cv[c]     = 1.0f;
    sc->med_amp[c]   = 0.0f;

    if (nbeats <= 0) {
        return;
    }

    /* Evaluate gaps across [eval_start, n), using the last pre-eval beat if present */
    int prev_t = eval_start;
    for (int i = 0; i < nbeats; i++) {
        if (beats[i] < eval_start) {
            prev_t = beats[i];
        } else {
            break;
        }
    }

    int max_gap = 0;
    int first_in_eval = -1;
    int last_in_eval  = -1;
    for (int i = 0; i < nbeats; i++) {
        if (beats[i] < eval_start) continue;
        if (first_in_eval < 0) {
            first_in_eval = i;
            int lead = beats[i] - prev_t;
            /* If prev_t was pre-eval, distance from eval_start cannot exceed beats[i]-prev_t */
            if (prev_t < eval_start) {
                int from_start = beats[i] - eval_start;
                if (lead > from_start && lead > max_gap) {
                    /* Pre-eval beat + in-eval beat span */
                    max_gap = lead;
                } else if (from_start > max_gap) {
                    max_gap = from_start;
                }
            } else if (lead > max_gap) {
                max_gap = lead;
            }
        } else {
            int g = beats[i] - beats[i - 1];
            if (g > max_gap) max_gap = g;
        }
        last_in_eval = i;
    }
    if (last_in_eval < 0) {
        max_gap = n - eval_start;
    } else {
        int tail = n - beats[last_in_eval];
        if (tail > max_gap) max_gap = tail;
    }
    sc->max_gap_s[c] = (float)max_gap / (float)SL_FS;

    /* Mean HR & RR CV over beats overlapping [eval_start, n) */
    int start_idx = (first_in_eval > 0) ? (first_in_eval - 1) : first_in_eval;
    if (start_idx >= 0 && last_in_eval > start_idx) {
        int nr = last_in_eval - start_idx;
        double sum = 0.0;
        for (int i = start_idx; i < last_in_eval; i++) {
            sum += (double)(beats[i + 1] - beats[i]);
        }
        double mean_rr = sum / (double)nr;
        if (mean_rr > 0.0) {
            sc->hr_mean[c] = (float)(60.0 * SL_FS / mean_rr);
            double var = 0.0;
            for (int i = start_idx; i < last_in_eval; i++) {
                double d = (double)(beats[i + 1] - beats[i]) - mean_rr;
                var += d * d;
            }
            sc->rr_cv[c] = (float)(sqrt(var / (double)nr) / mean_rr);
        }
    }

    /* 5-beat HR windows ending inside [eval_start, n) */
    float min5 = 1e9f;
    float max5 = 0.0f;
    int   has5 = 0;
    for (int k = 4; k < nbeats; k++) {
        if (beats[k] < eval_start) continue;
        int span = beats[k] - beats[k - 4];
        if (span > 0) {
            float hr5 = 4.0f * 60.0f * (float)SL_FS / (float)span;
            if (hr5 < min5) min5 = hr5;
            if (hr5 > max5) max5 = hr5;
            has5 = 1;
        }
    }
    if (has5) {
        sc->hr_min5[c] = min5;
        sc->hr_max5[c] = max5;
    }

    /* 17-beat HR windows ending inside [eval_start, n) */
    float max17 = 0.0f;
    int   has17 = 0;
    for (int k = 16; k < nbeats; k++) {
        if (beats[k] < eval_start) continue;
        int span = beats[k] - beats[k - 16];
        if (span > 0) {
            float hr17 = 16.0f * 60.0f * (float)SL_FS / (float)span;
            if (hr17 > max17) max17 = hr17;
            has17 = 1;
        }
    }
    sc->hr_max17[c] = has17 ? max17 : -1.0f;

    /* Median pulse/QRS amplitude */
    float tmp_amps[SL_MAX_BEATS];
    int cnt = (nbeats < SL_MAX_BEATS) ? nbeats : SL_MAX_BEATS;
    for (int i = 0; i < cnt; i++) tmp_amps[i] = amps[i];
    sc->med_amp[c] = median_arr(tmp_amps, cnt);
}

static int pick_best_good(const sl_result_t *res, int nch) {
    int best = -1;
    for (int c = 0; c < nch; c++) {
        if (best < 0 || res->sqi[c] > res->sqi[best]) {
            best = c;
        }
    }
    return best;
}

void sl_apply_rules(sl_alarm_t type, const sl_chan_t *ch, int nch,
                    const sl_params_t *p, sl_scratch_t *sc,
                    sl_result_t *out) {
    int n_win = ch[0].n;
    for (int c = 1; c < nch; c++) {
        if (ch[c].n > n_win) n_win = ch[c].n;
    }
    int eval_start = (n_win > SL_EVAL_SAMPLES) ? (n_win - SL_EVAL_SAMPLES) : 0;

    int good_cnt = 0;
    int ecg_cnt  = 0;
    int ecg_good = 0;
    for (int c = 0; c < nch; c++) {
        if (ch[c].kind == SL_CH_ECG) {
            ecg_cnt++;
            if (out->sqi[c] >= p->sqi_good) ecg_good++;
        }
        if ((ch[c].kind == SL_CH_ECG || ch[c].kind == SL_CH_PPG || ch[c].kind == SL_CH_ABP) &&
            out->sqi[c] >= p->sqi_good) {
            good_cnt++;
        }
    }

    if (good_cnt == 0) {
        out->verdict     = SL_CONFIRMED;
        out->reason      = SL_R_NO_EVIDENCE;
        out->evidence_ch = -1;
        out->evidence_hr = 0.0f;
        return;
    }

    int best_ch = -1;

    switch (type) {
    case SL_ASY:
        for (int c = 0; c < nch; c++) {
            if (out->sqi[c] < p->sqi_good) continue;
            if (sc->max_gap_s[c] < p->asy_max_gap_s && sc->nbeats[c] >= 3) {
                if (best_ch < 0 || out->sqi[c] > out->sqi[best_ch]) {
                    best_ch = c;
                }
            }
        }
        if (best_ch >= 0) {
            out->verdict     = SL_SUSPECT;
            out->reason      = SL_R_ASY_BEATS;
            out->evidence_ch = best_ch;
            out->evidence_hr = sc->hr_mean[best_ch];
        } else {
            out->verdict = SL_CONFIRMED;
            out->reason  = SL_R_CONFIRMED_EVENT;
        }
        return;

    case SL_EBR:
        for (int c = 0; c < nch; c++) {
            if (out->sqi[c] < p->sqi_good) continue;
            if (sc->hr_min5[c] >= p->ebr_ok && sc->max_gap_s[c] < 3.0f) {
                if (best_ch < 0 || out->sqi[c] > out->sqi[best_ch]) {
                    best_ch = c;
                }
            }
        }
        if (best_ch >= 0) {
            out->verdict     = SL_SUSPECT;
            out->reason      = SL_R_EBR_RATE;
            out->evidence_ch = best_ch;
            out->evidence_hr = sc->hr_min5[best_ch];
        } else {
            out->verdict = SL_CONFIRMED;
            out->reason  = SL_R_CONFIRMED_EVENT;
        }
        return;

    case SL_ETC: {
        int all_ok = 1;
        for (int c = 0; c < nch; c++) {
            if (out->sqi[c] < p->sqi_good) continue;
            if (sc->hr_max17[c] >= 0.0f) {
                if (sc->hr_max17[c] > p->etc_ok) {
                    all_ok = 0;
                    break;
                }
            } else {
                /* Fewer than 17 beats in 16 s (~<64 bpm avg): verify no fast 5-beat burst */
                if (sc->hr_max5[c] > p->etc_ok) {
                    all_ok = 0;
                    break;
                }
            }
            if (best_ch < 0 || out->sqi[c] > out->sqi[best_ch]) {
                best_ch = c;
            }
        }
        if (all_ok && best_ch >= 0) {
            out->verdict     = SL_SUSPECT;
            out->reason      = SL_R_ETC_RATE;
            out->evidence_ch = best_ch;
            out->evidence_hr = (sc->hr_max17[best_ch] >= 0.0f)
                             ? sc->hr_max17[best_ch]
                             : sc->hr_mean[best_ch];
        } else {
            out->verdict = SL_CONFIRMED;
            out->reason  = SL_R_CONFIRMED_EVENT;
        }
        return;
    }

    case SL_VTA:
        /* Require ALL ECG leads to have low SQI AND a good pulsatile channel < 100 bpm regular */
        if (ecg_cnt > 0 && ecg_good > 0) {
            out->verdict = SL_CONFIRMED;
            out->reason  = SL_R_CONFIRMED_EVENT;
            return;
        }
        for (int c = 0; c < nch; c++) {
            if (ch[c].kind != SL_CH_PPG && ch[c].kind != SL_CH_ABP) continue;
            if (out->sqi[c] < p->sqi_good) continue;
            if (sc->max_gap_s[c] < 2.0f &&
                sc->hr_mean[c] > 30.0f &&
                sc->hr_mean[c] < p->vta_max_hr &&
                sc->rr_cv[c] < p->vta_max_cv) {
                if (best_ch < 0 || out->sqi[c] > out->sqi[best_ch]) {
                    best_ch = c;
                }
            }
        }
        if (best_ch >= 0) {
            out->verdict     = SL_SUSPECT;
            out->reason      = SL_R_VTA_PULSE;
            out->evidence_ch = best_ch;
            out->evidence_hr = sc->hr_mean[best_ch];
        } else {
            out->verdict = SL_CONFIRMED;
            out->reason  = SL_R_CONFIRMED_EVENT;
        }
        return;

    case SL_VFB:
        for (int c = 0; c < nch; c++) {
            if (ch[c].kind != SL_CH_PPG && ch[c].kind != SL_CH_ABP) continue;
            if (out->sqi[c] < p->sqi_good) continue;
            if (sc->max_gap_s[c] >= 2.0f) continue;

            /* Baseline amplitude: pre-eval [0, eval_start) if >= 3 beats, else full window */
            float pre_amps[SL_MAX_BEATS];
            int pre_cnt = 0;
            for (int i = 0; i < sc->nbeats[c]; i++) {
                if (sc->beats[c][i] < eval_start) {
                    pre_amps[pre_cnt++] = sc->beat_amp[c][i];
                }
            }
            float base_amp = (pre_cnt >= 3)
                           ? median_arr(pre_amps, pre_cnt)
                           : sc->med_amp[c];
            if (base_amp <= 0.0f) continue;

            float min_allowed = (1.0f - p->vfb_max_drop) * base_amp;
            int sustained = 1;
            int eval_beats = 0;
            for (int i = 0; i < sc->nbeats[c]; i++) {
                if (sc->beats[c][i] >= eval_start) {
                    eval_beats++;
                    if (sc->beat_amp[c][i] < min_allowed) {
                        sustained = 0;
                        break;
                    }
                }
            }
            if (sustained && eval_beats >= 3) {
                if (best_ch < 0 || out->sqi[c] > out->sqi[best_ch]) {
                    best_ch = c;
                }
            }
        }
        if (best_ch >= 0) {
            out->verdict     = SL_SUSPECT;
            out->reason      = SL_R_VFB_PULSE;
            out->evidence_ch = best_ch;
            out->evidence_hr = sc->hr_mean[best_ch];
        } else {
            out->verdict = SL_CONFIRMED;
            out->reason  = SL_R_CONFIRMED_EVENT;
        }
        return;
    }

    (void)pick_best_good;
}

int sl_verify(sl_alarm_t type, const sl_chan_t *ch, int nch,
              const sl_params_t *p, void *scratch, size_t scratch_len,
              sl_result_t *out) {
    if (!out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->verdict     = SL_CONFIRMED;
    out->reason      = SL_R_BAD_ARGS;
    out->evidence_ch = -1;

    if (!ch || !p || !scratch || nch <= 0 || nch > SL_MAX_CHANS ||
        type < SL_ASY || type > SL_VFB || scratch_len < SL_SCRATCH_BYTES) {
        return -1;
    }

    uintptr_t addr = (uintptr_t)scratch;
    uintptr_t aligned = (addr + 15u) & ~(uintptr_t)15u;
    if ((size_t)(aligned - addr) + sizeof(sl_scratch_t) > scratch_len) {
        return -1;
    }
    sl_scratch_t *sc = (sl_scratch_t *)aligned;
    memset(sc->nbeats, 0, sizeof(sc->nbeats));

    for (int c = 0; c < nch; c++) {
        out->sqi[c] = 0.0f;
        if (!ch[c].x || ch[c].n <= 0 || ch[c].n > SL_WIN_SAMPLES) {
            continue;
        }
        if (ch[c].kind != SL_CH_ECG && ch[c].kind != SL_CH_PPG && ch[c].kind != SL_CH_ABP) {
            continue;
        }

        int n = ch[c].n;
        int finite_cnt = 0;
        if (sl_impute_nan(ch[c].x, n, sc->work_a, sc->nan_mask, &finite_cnt) < 0 ||
            finite_cnt < SL_FS) {
            continue;
        }

        int nb = 0;
        if (ch[c].kind == SL_CH_ECG) {
            nb = sl_detect_qrs(sc->work_a, n, sc->nan_mask,
                               sc->work_b, sc->work_c,
                               sc->beats[c], sc->beat_amp[c], SL_MAX_BEATS);
        } else {
            nb = sl_detect_pulse(sc->work_a, n, sc->nan_mask,
                                 sc->work_b, sc->work_c,
                                 sc->beats[c], sc->beat_amp[c], SL_MAX_BEATS);
        }
        sc->nbeats[c] = nb;
        out->sqi[c] = sl_compute_sqi(ch[c].kind, sc->work_a, sc->nan_mask, n,
                                     sc->beats[c], sc->beat_amp[c], nb, p);
        summarize_channel(sc->beats[c], sc->beat_amp[c], nb, n, sc, c);
    }

    sl_apply_rules(type, ch, nch, p, sc, out);
    return 0;
}

const char *sl_alarm_name(sl_alarm_t type) {
    switch (type) {
    case SL_ASY: return "ASYSTOLE";
    case SL_EBR: return "BRADYCARDIA";
    case SL_ETC: return "TACHYCARDIA";
    case SL_VTA: return "VENTRICULAR_TACHYCARDIA";
    case SL_VFB: return "VENTRICULAR_FIBRILLATION";
    default:     return "UNKNOWN";
    }
}

const char *sl_reason_code_str(int reason) {
    switch (reason) {
    case SL_R_NO_EVIDENCE:        return "NO_EVIDENCE";
    case SL_R_ASY_BEATS:          return "ASY_BEATS";
    case SL_R_EBR_RATE:           return "EBR_RATE";
    case SL_R_ETC_RATE:           return "ETC_RATE";
    case SL_R_VTA_PULSE:          return "VTA_PULSE";
    case SL_R_VFB_PULSE:          return "VFB_PULSE";
    case SL_R_CONFIRMED_EVENT:    return "CONFIRMED_EVENT";
    case SL_R_BAD_ARGS:           return "BAD_ARGS";
    case SL_R_VERIFIER_DOWN:      return "VERIFIER_DOWN";
    case SL_R_NO_VERDICT_IN_TIME: return "NO_VERDICT_IN_TIME";
    case SL_R_MAX_QUIET_REACHED:  return "MAX_QUIET_REACHED";
    default:                      return "UNKNOWN";
    }
}

int sl_format_reason(const sl_result_t *res, int evidence_kind,
                     char *buf, size_t len) {
    if (!res || !buf || len == 0) {
        return -1;
    }
    int hr = (int)(res->evidence_hr + 0.5f);
    switch (res->reason) {
    case SL_R_ASY_BEATS:
    case SL_R_EBR_RATE:
    case SL_R_ETC_RATE:
        if (evidence_kind == SL_CH_ECG) {
            return snprintf(buf, len, "Second ECG lead shows normal beats at %d/min", hr);
        }
        return snprintf(buf, len, "Pulse waveform shows steady beats at %d/min", hr);
    case SL_R_VTA_PULSE:
        return snprintf(buf, len, "Pulse waveform regular at %d/min with poor ECG lead", hr);
    case SL_R_VFB_PULSE:
        return snprintf(buf, len, "Pulse waveform sustained at %d/min", hr);
    case SL_R_NO_EVIDENCE:
        return snprintf(buf, len, "No independent signal good enough - alarm confirmed");
    case SL_R_CONFIRMED_EVENT:
        return snprintf(buf, len, "Independent channels agree - alarm confirmed");
    case SL_R_VERIFIER_DOWN:
        return snprintf(buf, len, "Verifier unavailable - sounding full alarm");
    case SL_R_NO_VERDICT_IN_TIME:
        return snprintf(buf, len, "Hold deadline expired - sounding full alarm");
    case SL_R_MAX_QUIET_REACHED:
        return snprintf(buf, len, "30 s quiet cap reached - escalating to full alarm");
    default:
        return snprintf(buf, len, "Fail-loud fallback - alarm confirmed");
    }
}
