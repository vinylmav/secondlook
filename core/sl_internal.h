#ifndef SL_INTERNAL_H
#define SL_INTERNAL_H

#include <stdint.h>
#include "sl_core.h"

typedef struct {
    float   work_a[SL_WIN_SAMPLES];
    float   work_b[SL_WIN_SAMPLES];
    float   work_c[SL_WIN_SAMPLES];
    uint8_t nan_mask[SL_WIN_SAMPLES];
    int32_t beats[SL_MAX_CHANS][SL_MAX_BEATS];
    float   beat_amp[SL_MAX_CHANS][SL_MAX_BEATS];
    int32_t nbeats[SL_MAX_CHANS];
    float   hr_mean[SL_MAX_CHANS];
    float   hr_min5[SL_MAX_CHANS];
    float   hr_max5[SL_MAX_CHANS];
    float   hr_max17[SL_MAX_CHANS];
    float   max_gap_s[SL_MAX_CHANS];
    float   rr_cv[SL_MAX_CHANS];
    float   med_amp[SL_MAX_CHANS];
} sl_scratch_t;

/* filt.c */
int  sl_impute_nan(const float *x, int n, float *out, uint8_t *nan_mask,
                   int *out_finite);
void sl_ecg_bandpass_5_15(const float *in, float *out, int n);
void sl_pulse_lowpass_15(const float *in, float *out, int n);
void sl_moving_mean(const float *in, float *out, int n, int win);
void sl_moving_sum(const float *in, float *out, int n, int win);

/* qrs.c */
int sl_detect_qrs(const float *x, int n, const uint8_t *nan_mask,
                  float *work_bp, float *work_mwi,
                  int32_t *beats_out, float *amp_out, int max_beats);

/* pulse.c */
int sl_detect_pulse(const float *x, int n, const uint8_t *nan_mask,
                    float *work_lp, float *work_ssf,
                    int32_t *beats_out, float *amp_out, int max_beats);

/* sqi.c */
float sl_compute_sqi(int kind, const float *x, const uint8_t *nan_mask, int n,
                     const int32_t *beats, const float *amps, int nbeats,
                     const sl_params_t *p);

/* rules.c */
void sl_apply_rules(sl_alarm_t type, const sl_chan_t *ch, int nch,
                    const sl_params_t *p, sl_scratch_t *sc,
                    sl_result_t *out);

#endif /* SL_INTERNAL_H */
