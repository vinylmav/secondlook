#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../sl_internal.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static uint8_t g_scratch[SL_SCRATCH_BYTES];

static void gen_ecg(float *buf, int n, float bpm, float amp_mv,
                    int *true_beats, int *n_true) {
    memset(buf, 0, sizeof(float) * (size_t)n);
    int period = (int)(60.0f * SL_FS / bpm + 0.5f);
    int nb = 0;
    for (int t = 125; t < n - 60; t += period) {
        if (true_beats && nb < 128) true_beats[nb++] = t;
        for (int dt = -12; dt <= 12; dt++) {
            float u = (float)dt / 3.0f;
            /* Sharp QRS complex (~40 ms wide) */
            float qrs = amp_mv * (1.0f - 2.0f * u * u) * expf(-0.5f * u * u);
            buf[t + dt] += qrs;
        }
    }
    if (n_true) *n_true = nb;
}

static void gen_pulse(float *buf, int n, float bpm, float base, float pp,
                      int *true_beats, int *n_true) {
    for (int i = 0; i < n; i++) buf[i] = base;
    int period = (int)(60.0f * SL_FS / bpm + 0.5f);
    int peak_off = (int)(0.15f * (float)period + 0.5f);
    int nb = 0;
    for (int t = 125; t < n - 80; t += period) {
        if (true_beats && nb < 128 && (t + peak_off) < n) {
            true_beats[nb++] = t + peak_off;
        }
        for (int dt = 0; dt < period && (t + dt) < n; dt++) {
            float x = (float)dt / (0.15f * (float)period);
            /* Skewed arterial/pleth wave: fast ~120 ms systolic rise, diastolic decay */
            float w = (x < 6.0f) ? (x * expf(1.0f - x)) : 0.0f;
            buf[t + dt] = base + pp * w;
        }
    }
    if (n_true) *n_true = nb;
}

static void assert_beats_match(const int32_t *det, int ndet,
                               const int *gt, int ngt, int tol_samples) {
    int matched = 0;
    for (int g = 0; g < ngt; g++) {
        if (gt[g] < 200 || gt[g] > SL_WIN_SAMPLES - 200) continue;
        int found = 0;
        for (int d = 0; d < ndet; d++) {
            if (abs((int)det[d] - gt[g]) <= tol_samples) {
                found = 1;
                break;
            }
        }
        if (!found) {
            fprintf(stderr, "MISS gt[%d]=%d (ndet=%d, nearest=%d)\n",
                    g, gt[g], ndet, ndet > 0 ? det[0] : -1);
            for (int d = 0; d < ndet; d++) fprintf(stderr, "  det[%d]=%d\n", d, det[d]);
        }
        assert(found && "ground-truth beat missed beyond +-50 ms tolerance");
        matched++;
    }
    assert(matched >= 5);
}

static void test_qrs_and_pulse_accuracy(void) {
    float ecg[SL_WIN_SAMPLES], abp[SL_WIN_SAMPLES];
    float work_b[SL_WIN_SAMPLES], work_c[SL_WIN_SAMPLES];
    uint8_t nmask[SL_WIN_SAMPLES];
    int gt_ecg[128], gt_abp[128];
    int ngt_ecg = 0, ngt_abp = 0;
    int32_t det[SL_MAX_BEATS];
    float amps[SL_MAX_BEATS];

    memset(nmask, 0, sizeof(nmask));
    gen_ecg(ecg, SL_WIN_SAMPLES, 75.0f, 1.2f, gt_ecg, &ngt_ecg);
    int ndet = sl_detect_qrs(ecg, SL_WIN_SAMPLES, nmask, work_b, work_c,
                             det, amps, SL_MAX_BEATS);
    assert_beats_match(det, ndet, gt_ecg, ngt_ecg, 13); /* +-50 ms = 12.5 samples */

    gen_pulse(abp, SL_WIN_SAMPLES, 72.0f, 80.0f, 40.0f, gt_abp, &ngt_abp);
    ndet = sl_detect_pulse(abp, SL_WIN_SAMPLES, nmask, work_b, work_c,
                           det, amps, SL_MAX_BEATS);
    assert_beats_match(det, ndet, gt_abp, ngt_abp, 13); /* +-50 ms = 12.5 samples */
    assert(amps[ndet / 2] > 25.0f && amps[ndet / 2] < 50.0f);
    printf("PASS test_qrs_and_pulse_accuracy\n");
}

static void test_rules_and_fail_loud(void) {
    sl_params_t p = sl_default_params();
    sl_result_t res;
    float ecg_flat[SL_WIN_SAMPLES], ppg_ok[SL_WIN_SAMPLES], abp_ok[SL_WIN_SAMPLES];
    float ecg_noise[SL_WIN_SAMPLES], ppg_drop[SL_WIN_SAMPLES];

    memset(ecg_flat, 0, sizeof(ecg_flat));
    gen_pulse(ppg_ok, SL_WIN_SAMPLES, 78.0f, 0.5f, 1.0f, NULL, NULL);
    gen_pulse(abp_ok, SL_WIN_SAMPLES, 78.0f, 80.0f, 40.0f, NULL, NULL);

    /* 1. Invalid args / small scratch fail loud */
    assert(sl_verify(SL_ASY, NULL, 1, &p, g_scratch, SL_SCRATCH_BYTES, &res) < 0);
    assert(res.verdict == SL_CONFIRMED && res.reason == SL_R_BAD_ARGS);
    sl_chan_t bad_ch = { ecg_flat, SL_WIN_SAMPLES, SL_CH_ECG };
    assert(sl_verify(SL_ASY, &bad_ch, 1, &p, g_scratch, 128, &res) < 0);
    assert(res.verdict == SL_CONFIRMED && res.reason == SL_R_BAD_ARGS);

    /* 2. True asystole: flat ECG + flat PPG -> CONFIRMED */
    float ppg_flat[SL_WIN_SAMPLES];
    memset(ppg_flat, 0, sizeof(ppg_flat));
    sl_chan_t true_asy[2] = {
        { ecg_flat, SL_WIN_SAMPLES, SL_CH_ECG },
        { ppg_flat, SL_WIN_SAMPLES, SL_CH_PPG }
    };
    assert(sl_verify(SL_ASY, true_asy, 2, &p, g_scratch, SL_SCRATCH_BYTES, &res) == 0);
    assert(res.verdict == SL_CONFIRMED);

    /* 3. False asystole: flat ECG + healthy PPG 78 bpm -> SUSPECT */
    sl_chan_t false_asy[2] = {
        { ecg_flat, SL_WIN_SAMPLES, SL_CH_ECG },
        { ppg_ok,   SL_WIN_SAMPLES, SL_CH_PPG }
    };
    assert(sl_verify(SL_ASY, false_asy, 2, &p, g_scratch, SL_SCRATCH_BYTES, &res) == 0);
    assert(res.verdict == SL_SUSPECT && res.reason == SL_R_ASY_BEATS);
    assert(res.evidence_ch == 1 && res.evidence_hr > 70.0f && res.evidence_hr < 86.0f);

    /* 4. False VTA: noisy/flat ECG + regular ABP 78 bpm -> SUSPECT */
    for (int i = 0; i < SL_WIN_SAMPLES; i++) {
        ecg_noise[i] = 0.002f * sinf(2.0f * (float)M_PI * 40.0f * (float)i / SL_FS);
    }
    sl_chan_t false_vta[2] = {
        { ecg_noise, SL_WIN_SAMPLES, SL_CH_ECG },
        { abp_ok,    SL_WIN_SAMPLES, SL_CH_ABP }
    };
    assert(sl_verify(SL_VTA, false_vta, 2, &p, g_scratch, SL_SCRATCH_BYTES, &res) == 0);
    assert(res.verdict == SL_SUSPECT && res.reason == SL_R_VTA_PULSE);

    /* 5. True VFB: pulse drops > 50% in last 10 s -> CONFIRMED */
    memcpy(ppg_drop, ppg_ok, sizeof(ppg_drop));
    for (int i = SL_WIN_SAMPLES - SL_EVAL_SAMPLES; i < SL_WIN_SAMPLES; i++) {
        ppg_drop[i] = 0.5f + 0.15f * (ppg_ok[i] - 0.5f);
    }
    sl_chan_t true_vfb[2] = {
        { ecg_noise, SL_WIN_SAMPLES, SL_CH_ECG },
        { ppg_drop,  SL_WIN_SAMPLES, SL_CH_PPG }
    };
    assert(sl_verify(SL_VFB, true_vfb, 2, &p, g_scratch, SL_SCRATCH_BYTES, &res) == 0);
    assert(res.verdict == SL_CONFIRMED);

    /* 6. False ETC at 60 bpm (<17 beats in 16 s) -> SUSPECT */
    float ecg_60[SL_WIN_SAMPLES];
    gen_ecg(ecg_60, SL_WIN_SAMPLES, 60.0f, 1.2f, NULL, NULL);
    sl_chan_t false_etc[2] = {
        { ecg_60, SL_WIN_SAMPLES, SL_CH_ECG },
        { ppg_ok, SL_WIN_SAMPLES, SL_CH_PPG }
    };
    assert(sl_verify(SL_ETC, false_etc, 2, &p, g_scratch, SL_SCRATCH_BYTES, &res) == 0);
    assert(res.verdict == SL_SUSPECT && res.reason == SL_R_ETC_RATE);

    /* 7. NaN gap > 40% in last 10 s -> SQI drops to 0, fail loud */
    float ppg_nan[SL_WIN_SAMPLES];
    memcpy(ppg_nan, ppg_ok, sizeof(ppg_nan));
    for (int i = SL_WIN_SAMPLES - 1500; i < SL_WIN_SAMPLES; i++) {
        ppg_nan[i] = NAN;
    }
    sl_chan_t nan_ch[2] = {
        { ecg_flat, SL_WIN_SAMPLES, SL_CH_ECG },
        { ppg_nan,  SL_WIN_SAMPLES, SL_CH_PPG }
    };
    assert(sl_verify(SL_ASY, nan_ch, 2, &p, g_scratch, SL_SCRATCH_BYTES, &res) == 0);
    assert(res.sqi[1] < 0.1f && res.verdict == SL_CONFIRMED);

    printf("PASS test_rules_and_fail_loud\n");
}

int main(void) {
    test_qrs_and_pulse_accuracy();
    test_rules_and_fail_loud();
    return 0;
}
