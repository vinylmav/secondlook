#include "sl_internal.h"

#include <math.h>

#define PULSE_SSF_WIN     32   /* 128 ms at 250 Hz */
#define PULSE_REFRACT     75   /* 300 ms at 250 Hz */
#define PULSE_NAN_MARGIN  12   /* ~48 ms around NaN runs */

static int near_nan(const uint8_t *nan_mask, int idx, int n, int margin) {
    int lo = (idx - margin > 0) ? (idx - margin) : 0;
    int hi = (idx + margin < n - 1) ? (idx + margin) : (n - 1);
    for (int i = lo; i <= hi; i++) {
        if (nan_mask[i] != 0u) {
            return 1;
        }
    }
    return 0;
}

static void sort4(float a[4]) {
    for (int i = 0; i < 4; i++) {
        for (int j = i + 1; j < 4; j++) {
            if (a[j] < a[i]) {
                float t = a[i];
                a[i] = a[j];
                a[j] = t;
            }
        }
    }
}

/* Find foot (diastolic trough) before SSF peak and systolic peak after foot */
static int measure_pulse(const float *lp, const uint8_t *nan_mask, int n,
                         int ssf_idx, float *out_amp) {
    int foot_lo = (ssf_idx - 50 > 0) ? (ssf_idx - 50) : 0;
    int foot_hi = ssf_idx;
    float foot_val = 1e30f;
    int   foot_i   = foot_lo;

    for (int i = foot_lo; i <= foot_hi; i++) {
        if (nan_mask[i] != 0u) continue;
        if (lp[i] < foot_val) {
            foot_val = lp[i];
            foot_i   = i;
        }
    }

    int sys_lo = foot_i;
    int sys_hi = (ssf_idx + 35 < n - 1) ? (ssf_idx + 35) : (n - 1);
    float sys_val = -1e30f;

    for (int i = sys_lo; i <= sys_hi; i++) {
        if (nan_mask[i] != 0u) continue;
        if (lp[i] > sys_val) {
            sys_val = lp[i];
        }
    }

    *out_amp = (sys_val > foot_val) ? (sys_val - foot_val) : 0.0f;
    /* Report systolic upstroke onset/peak time stably */
    return ssf_idx;
}

int sl_detect_pulse(const float *x, int n, const uint8_t *nan_mask,
                    float *work_lp, float *work_ssf,
                    int32_t *beats_out, float *amp_out, int max_beats) {
    if (!x || !nan_mask || !work_lp || !work_ssf || !beats_out || !amp_out ||
        n < 64 || max_beats <= 0) {
        return 0;
    }

    /* 1. 15 Hz low-pass filter */
    sl_pulse_lowpass_15(x, work_lp, n);

    /* 2. Slope-Sum Function over 128 ms (32 samples) */
    float ring[PULSE_SSF_WIN];
    for (int i = 0; i < PULSE_SSF_WIN; i++) {
        ring[i] = 0.0f;
    }
    double acc = 0.0;
    int rpos = 0;
    work_ssf[0] = 0.0f;

    for (int i = 1; i < n; i++) {
        float dy = work_lp[i] - work_lp[i - 1];
        float pos_dy = (dy > 0.0f) ? dy : 0.0f;
        if (nan_mask[i] != 0u || nan_mask[i - 1] != 0u) {
            pos_dy = 0.0f;
        }
        acc -= (double)ring[rpos];
        ring[rpos] = pos_dy;
        acc += (double)pos_dy;
        rpos = (rpos + 1) % PULSE_SSF_WIN;
        work_ssf[i] = (float)acc;
    }

    /* 3. Robust threshold initialization over first 2 s */
    float bmax[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    int init_n = (n < 2 * SL_FS) ? n : (2 * SL_FS);
    int blk_len = init_n / 4;
    if (blk_len < 1) blk_len = 1;
    double mean_init = 0.0;
    for (int i = 0; i < init_n; i++) {
        int b = i / blk_len;
        if (b > 3) b = 3;
        if (work_ssf[i] > bmax[b]) bmax[b] = work_ssf[i];
        mean_init += (double)work_ssf[i];
    }
    mean_init /= (double)init_n;
    sort4(bmax);
    float spki = 0.35f * bmax[2];
    float npki = 0.50f * (float)mean_init;

    if (spki < 1e-9f) {
        float gmax = 0.0f;
        for (int i = 0; i < n; i++) {
            if (work_ssf[i] > gmax) gmax = work_ssf[i];
        }
        if (gmax < 1e-10f) {
            return 0;
        }
        spki = 0.25f * gmax;
    }

    int   nbeats    = 0;
    int   last_beat = -PULSE_REFRACT;
    float rr_avg    = 0.8f * SL_FS;
    int   cand_idx  = -1;
    float cand_val  = 0.0f;
    float rr_hist[8];
    int   rr_cnt    = 0;

    for (int i = 1; i < n - 1; i++) {
        if (cand_idx >= 0 && (i - last_beat) > (int)(1.66f * rr_avg)) {
            float thresh1 = npki + 0.25f * (spki - npki);
            float thresh2 = 0.50f * thresh1;
            if (cand_val >= thresh2 &&
                (cand_idx - last_beat) >= PULSE_REFRACT &&
                !near_nan(nan_mask, cand_idx, n, PULSE_NAN_MARGIN) &&
                nbeats < max_beats) {
                float amp = 0.0f;
                int pos = measure_pulse(work_lp, nan_mask, n, cand_idx, &amp);
                beats_out[nbeats] = pos;
                amp_out[nbeats]   = amp;
                nbeats++;
                if (nbeats >= 2) {
                    int rr = pos - last_beat;
                    if (rr >= PULSE_REFRACT && rr <= 2 * SL_FS) {
                        rr_hist[rr_cnt % 8] = (float)rr;
                        rr_cnt++;
                        int m = (rr_cnt < 8) ? rr_cnt : 8;
                        float sum = 0.0f;
                        for (int k = 0; k < m; k++) sum += rr_hist[k];
                        rr_avg = sum / (float)m;
                    }
                }
                last_beat = pos;
                float capped = (cand_val > 4.0f * spki) ? (4.0f * spki) : cand_val;
                spki = 0.25f * capped + 0.75f * spki;
            }
            cand_idx = -1;
            cand_val = 0.0f;
        }

        if (work_ssf[i] <= work_ssf[i - 1] || work_ssf[i] < work_ssf[i + 1]) {
            continue;
        }
        float pk = work_ssf[i];
        float thresh1 = npki + 0.25f * (spki - npki);

        if ((i - last_beat) < PULSE_REFRACT) {
            continue;
        }

        if (pk >= thresh1 && !near_nan(nan_mask, i, n, PULSE_NAN_MARGIN)) {
            float amp = 0.0f;
            int pos = measure_pulse(work_lp, nan_mask, n, i, &amp);
            if (nbeats < max_beats) {
                beats_out[nbeats] = pos;
                amp_out[nbeats]   = amp;
                nbeats++;
            }
            if (nbeats >= 2) {
                int rr = pos - last_beat;
                if (rr >= PULSE_REFRACT && rr <= 2 * SL_FS) {
                    rr_hist[rr_cnt % 8] = (float)rr;
                    rr_cnt++;
                    int m = (rr_cnt < 8) ? rr_cnt : 8;
                    float sum = 0.0f;
                    for (int k = 0; k < m; k++) sum += rr_hist[k];
                    rr_avg = sum / (float)m;
                }
            }
            last_beat = pos;
            cand_idx  = -1;
            cand_val  = 0.0f;
            float capped = (pk > 4.0f * spki) ? (4.0f * spki) : pk;
            spki = 0.125f * capped + 0.875f * spki;
        } else {
            if (pk > cand_val) {
                cand_idx = i;
                cand_val = pk;
            }
            npki = 0.125f * pk + 0.875f * npki;
        }
    }

    return nbeats;
}
