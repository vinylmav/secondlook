#include "sl_internal.h"

#include <math.h>

static float median_small(float *arr, int count) {
    if (count <= 0) {
        return 0.0f;
    }
    for (int i = 1; i < count; i++) {
        float key = arr[i];
        int j = i - 1;
        while (j >= 0 && arr[j] > key) {
            arr[j + 1] = arr[j];
            j--;
        }
        arr[j + 1] = key;
    }
    if ((count & 1) != 0) {
        return arr[count / 2];
    }
    return 0.5f * (arr[count / 2 - 1] + arr[count / 2]);
}

float sl_compute_sqi(int kind, const float *x, const uint8_t *nan_mask, int n,
                     const int32_t *beats, const float *amps, int nbeats,
                     const sl_params_t *p) {
    if (!x || !nan_mask || !p || n < SL_FS) {
        return 0.0f;
    }
    if (kind != SL_CH_ECG && kind != SL_CH_PPG && kind != SL_CH_ABP) {
        return 0.0f;
    }

    int eval_start = (n > SL_EVAL_SAMPLES) ? (n - SL_EVAL_SAMPLES) : 0;
    int eval_len   = n - eval_start;

    /* 1. Missing samples (NaN) fraction in eval window */
    int nan_eval = 0;
    int finite_eval = 0;
    float eval_vals_sum = 0.0f;
    int out_of_range = 0;

    for (int i = eval_start; i < n; i++) {
        if (nan_mask[i] != 0u) {
            nan_eval++;
        } else {
            finite_eval++;
            eval_vals_sum += x[i];
            if (kind == SL_CH_ECG && fabsf(x[i]) > 15.0f) {
                out_of_range++;
            } else if (kind == SL_CH_ABP && (x[i] < -20.0f || x[i] > 350.0f)) {
                out_of_range++;
            }
        }
    }
    if (finite_eval == 0) {
        return 0.0f;
    }
    float nan_frac = (float)nan_eval / (float)eval_len;
    if (nan_frac > 0.35f) {
        return 0.0f;
    }
    float oor_frac = (float)out_of_range / (float)finite_eval;
    if (oor_frac > 0.15f) {
        return 0.1f;
    }

    /* 2. Flatline & clipping detection in eval window */
    float flat_eps = (kind == SL_CH_ABP) ? 0.05f : 1e-4f;
    float min_bin_pp = (kind == SL_CH_ABP) ? 5.0f
                     : (kind == SL_CH_ECG ? 0.04f : 0.025f);

    int flat_run = 0;
    int max_flat_run = 0;
    int identical_cnt = 0;
    for (int i = eval_start + 1; i < n; i++) {
        if (nan_mask[i] == 0u && nan_mask[i - 1] == 0u &&
            fabsf(x[i] - x[i - 1]) <= flat_eps) {
            flat_run++;
            identical_cnt++;
            if (flat_run > max_flat_run) {
                max_flat_run = flat_run;
            }
        } else {
            flat_run = 0;
        }
    }
    if (max_flat_run >= SL_FS) { /* >= 1.0 s continuous flat segment */
        return 0.05f;
    }

    /* Check 2.5-second sub-windows for low peak-to-peak (handles slow 25-35 bpm rhythms) */
    int bin_len = (5 * SL_FS) / 2; /* 625 samples = 2.5 s */
    int nb_bins = eval_len / bin_len;
    int flat_bins = 0;
    for (int b = 0; b < nb_bins; b++) {
        int s = eval_start + b * bin_len;
        float bmin = 1e30f;
        float bmax = -1e30f;
        int valid = 0;
        for (int i = s; i < s + bin_len; i++) {
            if (nan_mask[i] != 0u) continue;
            if (x[i] < bmin) bmin = x[i];
            if (x[i] > bmax) bmax = x[i];
            valid++;
        }
        if (valid < bin_len / 2 || (bmax - bmin) < min_bin_pp) {
            flat_bins++;
        }
    }
    float flat_bin_frac = (nb_bins > 0) ? ((float)flat_bins / (float)nb_bins) : 1.0f;
    float sat_frac = (float)identical_cnt / (float)eval_len;
    if (sat_frac > 0.35f || flat_bin_frac > 0.40f) {
        return 0.10f;
    }

    /* 3. Beat plausibility in eval window */
    int eval_beats = 0;
    float eval_amps[SL_MAX_BEATS];
    int32_t eval_pos[SL_MAX_BEATS];

    for (int i = 0; i < nbeats && eval_beats < SL_MAX_BEATS; i++) {
        if (beats[i] >= eval_start - SL_FS && beats[i] < n) {
            eval_pos[eval_beats]  = beats[i];
            eval_amps[eval_beats] = amps[i];
            eval_beats++;
        }
    }

    if (eval_beats < 3) {
        return 0.15f;
    }

    float eval_amps_copy[SL_MAX_BEATS];
    for (int i = 0; i < eval_beats; i++) eval_amps_copy[i] = eval_amps[i];
    float med_amp = median_small(eval_amps_copy, eval_beats);
    if (kind == SL_CH_ABP && med_amp < p->abp_min_pp_mmhg) {
        return 0.15f;
    }
    if (kind == SL_CH_PPG && med_amp < 0.03f) {
        return 0.10f;
    }
    if (kind == SL_CH_ECG && med_amp < 0.05f) {
        return 0.15f;
    }

    /* Check amplitude consistency across beats (catches artifact / catheter whip) */
    float amp_devs[SL_MAX_BEATS];
    for (int i = 0; i < eval_beats; i++) amp_devs[i] = fabsf(eval_amps[i] - med_amp);
    float amp_mad = median_small(amp_devs, eval_beats);
    float amp_irreg = (med_amp > 1e-6f) ? (amp_mad / med_amp) : 1.0f;

    /* Check ABP physiological mean pressure */
    if (kind == SL_CH_ABP) {
        float mean_abp = eval_vals_sum / (float)finite_eval;
        if (mean_abp < 15.0f || mean_abp > 260.0f) {
            return 0.20f;
        }
    }

    /* RR intervals: plausible [25, 220] bpm => [250*60/220=68, 250*60/25=600] samples */
    int n_rr = eval_beats - 1;
    int plausible_rr = 0;
    float rrs[SL_MAX_BEATS];
    double rr_sum = 0.0;
    int max_gap = 0;

    if (eval_pos[0] > eval_start) {
        int lead_gap = eval_pos[0] - eval_start;
        if (lead_gap > max_gap) max_gap = lead_gap;
    }
    if (n > eval_pos[eval_beats - 1]) {
        int tail_gap = n - eval_pos[eval_beats - 1];
        if (tail_gap > max_gap) max_gap = tail_gap;
    }

    for (int i = 0; i < n_rr; i++) {
        int rr = eval_pos[i + 1] - eval_pos[i];
        rrs[i] = (float)rr;
        rr_sum += (double)rr;
        if (rr > max_gap) max_gap = rr;
        if (rr >= 68 && rr <= 600) {
            plausible_rr++;
        }
    }

    float rr_plaus_frac = (n_rr > 0) ? ((float)plausible_rr / (float)n_rr) : 0.0f;
    float rr_mean = (n_rr > 0) ? (float)(rr_sum / (double)n_rr) : 0.0f;

    /* RR irregularity (both MAD/median and CV = std/mean) */
    float rrs_copy[SL_MAX_BEATS];
    for (int i = 0; i < n_rr; i++) rrs_copy[i] = rrs[i];
    float rr_med = median_small(rrs_copy, n_rr);
    float devs[SL_MAX_BEATS];
    for (int i = 0; i < n_rr; i++) devs[i] = fabsf(rrs[i] - rr_med);
    float rr_mad = median_small(devs, n_rr);
    float rel_irreg = (rr_med > 1.0f) ? (rr_mad / rr_med) : 1.0f;

    double rr_var = 0.0;
    for (int i = 0; i < n_rr; i++) {
        double d = (double)rrs[i] - (double)rr_mean;
        rr_var += d * d;
    }
    float rr_cv = (n_rr > 0 && rr_mean > 1.0f)
                ? (float)(sqrt(rr_var / (double)n_rr) / (double)rr_mean)
                : 1.0f;

    /* Amplitude consistency (penalize huge artifact spikes) */
    int spike_beats = 0;
    for (int i = 0; i < nbeats; i++) {
        if (beats[i] >= eval_start && amps[i] > 5.0f * med_amp) {
            spike_beats++;
        }
    }
    float spike_frac = (float)spike_beats / (float)eval_beats;

    /* Combine SQI components cleanly into [0, 1] */
    float sqi = 1.0f;
    sqi -= 1.8f * nan_frac;
    sqi -= 0.8f * flat_bin_frac;
    sqi -= 0.6f * sat_frac;
    sqi -= 0.7f * (1.0f - rr_plaus_frac);
    sqi -= 0.7f * spike_frac;
    if (rel_irreg > 0.20f) {
        float excess = rel_irreg - 0.20f;
        sqi -= (excess > 0.5f ? 0.5f : excess) * 1.8f;
    }
    if (rr_cv > 0.35f) {
        float cex = rr_cv - 0.35f;
        sqi -= (cex > 0.5f ? 0.5f : cex) * 1.2f;
    }
    if (amp_irreg > 0.35f) {
        float aex = amp_irreg - 0.35f;
        sqi -= (aex > 0.5f ? 0.5f : aex) * 1.2f;
    }
    if (max_gap > (int)(3.2f * SL_FS)) {
        sqi -= 0.40f;
    } else if (max_gap > (int)(2.4f * SL_FS) && rr_cv > 0.35f) {
        /* Unexpected long pause in an irregular rhythm */
        sqi -= 0.35f;
    }

    if (sqi < 0.0f) sqi = 0.0f;
    if (sqi > 1.0f) sqi = 1.0f;
    return sqi;
}
