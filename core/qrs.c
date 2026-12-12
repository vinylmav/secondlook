#include "sl_internal.h"

#include <math.h>

#define QRS_MWI_WIN     38   /* ~152 ms at 250 Hz */
#define QRS_REFRACT     50   /* 200 ms at 250 Hz */
#define QRS_NAN_MARGIN  12   /* ~48 ms around NaN runs */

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

/* Measure peak-to-peak bandpass amplitude near detected MWI peak and find R-peak index */
static int refine_qrs_pos(const float *bp, const uint8_t *nan_mask, int n,
                          int mwi_idx, float *out_amp) {
    /* MWI peak lags R-peak by roughly half the MWI window (~19 samples) */
    int lo = mwi_idx - QRS_MWI_WIN;
    int hi = mwi_idx + 10;
    if (lo < 0) lo = 0;
    if (hi >= n) hi = n - 1;

    int   best_i   = mwi_idx;
    float best_abs = -1.0f;
    float min_v    = 1e30f;
    float max_v    = -1e30f;

    for (int i = lo; i <= hi; i++) {
        if (nan_mask[i] != 0u) {
            continue;
        }
        float v = bp[i];
        if (v < min_v) min_v = v;
        if (v > max_v) max_v = v;
        float av = fabsf(v);
        if (av > best_abs) {
            best_abs = av;
            best_i   = i;
        }
    }
    *out_amp = (max_v > min_v) ? (max_v - min_v) : 0.0f;
    return best_i;
}

int sl_detect_qrs(const float *x, int n, const uint8_t *nan_mask,
                  float *work_bp, float *work_mwi,
                  int32_t *beats_out, float *amp_out, int max_beats) {
    if (!x || !nan_mask || !work_bp || !work_mwi || !beats_out || !amp_out ||
        n < 64 || max_beats <= 0) {
        return 0;
    }

    /* 1. 5-15 Hz bandpass */
    sl_ecg_bandpass_5_15(x, work_bp, n);

    /* 2. 5-point derivative -> squaring -> 38-sample moving mean */
    float ring[QRS_MWI_WIN];
    for (int i = 0; i < QRS_MWI_WIN; i++) {
        ring[i] = 0.0f;
    }
    double acc = 0.0;
    int rpos = 0;

    for (int i = 0; i < n; i++) {
        int im2 = (i >= 2) ? (i - 2) : 0;
        int im1 = (i >= 1) ? (i - 1) : 0;
        int ip1 = (i + 1 < n) ? (i + 1) : (n - 1);
        int ip2 = (i + 2 < n) ? (i + 2) : (n - 1);
        float d = (-work_bp[im2] - 2.0f * work_bp[im1]
                   + 2.0f * work_bp[ip1] + work_bp[ip2]) * 0.125f;
        float sq = d * d;
        /* Ignore derivatives across NaN boundaries so transitions don't spike MWI */
        if (nan_mask[i] != 0u || nan_mask[im2] != 0u || nan_mask[ip2] != 0u) {
            sq = 0.0f;
        }
        acc -= (double)ring[rpos];
        ring[rpos] = sq;
        acc += (double)sq;
        rpos = (rpos + 1) % QRS_MWI_WIN;
        int denom = (i + 1 < QRS_MWI_WIN) ? (i + 1) : QRS_MWI_WIN;
        work_mwi[i] = (float)(acc / (double)denom);
    }

    /* 3. Robust initial thresholds over up to first 2 s (four 0.5 s blocks) */
    float bmax[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    int init_n = (n < 2 * SL_FS) ? n : (2 * SL_FS);
    int blk_len = init_n / 4;
    if (blk_len < 1) blk_len = 1;
    double mean_init = 0.0;
    for (int i = 0; i < init_n; i++) {
        int b = i / blk_len;
        if (b > 3) b = 3;
        if (work_mwi[i] > bmax[b]) {
            bmax[b] = work_mwi[i];
        }
        mean_init += (double)work_mwi[i];
    }
    mean_init /= (double)init_n;
    sort4(bmax);
    /* Median of top 3 blocks resists single giant artifact spikes */
    float spki = 0.35f * bmax[2];
    float npki = 0.50f * (float)mean_init;
    if (spki < 1e-9f) {
        /* Fallback scan of whole window in case first 2 s was flat/missing */
        float gmax = 0.0f;
        for (int i = 0; i < n; i++) {
            if (work_mwi[i] > gmax) gmax = work_mwi[i];
        }
        if (gmax < 1e-10f) {
            return 0;
        }
        spki = 0.25f * gmax;
    }

    int    nbeats         = 0;
    int    last_mwi_beat  = -QRS_REFRACT;
    int    last_r_pos     = -QRS_REFRACT;
    float  last_mwi_pk    = 0.0f;
    float  last_qrs_amp   = 0.0f;
    float  rr_avg         = 1.2f * SL_FS; /* 50 bpm initial prior avoids premature brady search-back */
    int    cand_idx       = -1;
    float  cand_val       = 0.0f;
    float  rr_hist[8];
    int    rr_cnt         = 0;

    for (int i = 1; i < n - 1; i++) {
        /* Search-back if long gap since last accepted beat */
        int sb_limit = (rr_cnt >= 2) ? (int)(1.66f * rr_avg) : (2 * SL_FS);
        if (cand_idx >= 0 && (i - last_mwi_beat) > sb_limit &&
            (cand_idx - last_mwi_beat) >= 90) {
            float thresh1 = npki + 0.25f * (spki - npki);
            float thresh2 = 0.50f * thresh1;
            if (cand_val >= thresh2 &&
                !near_nan(nan_mask, cand_idx, n, QRS_NAN_MARGIN) &&
                nbeats < max_beats) {
                float amp = 0.0f;
                int r_pos = refine_qrs_pos(work_bp, nan_mask, n, cand_idx, &amp);
                if (nbeats == 0 || (r_pos - last_r_pos) >= QRS_REFRACT) {
                    beats_out[nbeats] = r_pos;
                    amp_out[nbeats]   = amp;
                    nbeats++;
                    if (nbeats >= 2) {
                        int rr = r_pos - last_r_pos;
                        if (rr >= QRS_REFRACT && rr <= 3 * SL_FS) {
                            rr_hist[rr_cnt % 8] = (float)rr;
                            rr_cnt++;
                            int m = (rr_cnt < 8) ? rr_cnt : 8;
                            float sum = 0.0f;
                            for (int k = 0; k < m; k++) sum += rr_hist[k];
                            rr_avg = sum / (float)m;
                        }
                    }
                    last_r_pos    = r_pos;
                    last_mwi_beat = cand_idx;
                    last_mwi_pk   = cand_val;
                    last_qrs_amp  = amp;
                    float capped = (cand_val > 4.0f * spki) ? (4.0f * spki) : cand_val;
                    spki = 0.25f * capped + 0.75f * spki;
                }
            }
            cand_idx = -1;
            cand_val = 0.0f;
        }

        if (work_mwi[i] <= work_mwi[i - 1] || work_mwi[i] < work_mwi[i + 1]) {
            continue;
        }
        float pk = work_mwi[i];
        float thresh1 = npki + 0.25f * (spki - npki);

        if ((i - last_mwi_beat) < QRS_REFRACT) {
            continue;
        }

        if (pk >= thresh1 && !near_nan(nan_mask, i, n, QRS_NAN_MARGIN)) {
            float amp = 0.0f;
            int r_pos = refine_qrs_pos(work_bp, nan_mask, n, i, &amp);
            int dt_r = (nbeats > 0) ? (r_pos - last_r_pos) : 1000;
            /* T-wave discrimination in 200..360 ms window */
            int is_twave = (nbeats > 0 && dt_r < 90 &&
                            (pk < 0.45f * last_mwi_pk || amp < 0.50f * last_qrs_amp));
            if (!is_twave && (nbeats == 0 || dt_r >= QRS_REFRACT)) {
                if (nbeats < max_beats) {
                    beats_out[nbeats] = r_pos;
                    amp_out[nbeats]   = amp;
                    nbeats++;
                }
                if (nbeats >= 2) {
                    int rr = r_pos - last_r_pos;
                    if (rr >= QRS_REFRACT && rr <= 3 * SL_FS) {
                        rr_hist[rr_cnt % 8] = (float)rr;
                        rr_cnt++;
                        int m = (rr_cnt < 8) ? rr_cnt : 8;
                        float sum = 0.0f;
                        for (int k = 0; k < m; k++) sum += rr_hist[k];
                        rr_avg = sum / (float)m;
                    }
                }
                last_r_pos    = r_pos;
                last_mwi_beat = i;
                last_mwi_pk   = pk;
                last_qrs_amp  = amp;
                cand_idx      = -1;
                cand_val      = 0.0f;
                float capped  = (pk > 4.0f * spki) ? (4.0f * spki) : pk;
                spki = 0.125f * capped + 0.875f * spki;
            } else if (is_twave) {
                npki = 0.125f * pk + 0.875f * npki;
            }
        } else {
            if ((i - last_mwi_beat) >= 90 && pk > cand_val) {
                cand_idx = i;
                cand_val = pk;
            }
            npki = 0.125f * pk + 0.875f * npki;
        }
    }

    return nbeats;
}
