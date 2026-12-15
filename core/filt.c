#include "sl_internal.h"

#include <math.h>
#include <string.h>

int sl_impute_nan(const float *x, int n, float *out, uint8_t *nan_mask,
                  int *out_finite) {
    int first_valid = -1;
    int last_valid  = -1;
    int finite_cnt  = 0;

    for (int i = 0; i < n; i++) {
        if (isfinite(x[i])) {
            nan_mask[i] = 0u;
            out[i]      = x[i];
            if (first_valid < 0) {
                first_valid = i;
            }
            last_valid = i;
            finite_cnt++;
        } else {
            nan_mask[i] = 1u;
            out[i]      = 0.0f;
        }
    }

    if (out_finite) {
        *out_finite = finite_cnt;
    }
    if (finite_cnt == 0) {
        return -1;
    }

    for (int i = 0; i < first_valid; i++) {
        out[i] = out[first_valid];
    }
    for (int i = last_valid + 1; i < n; i++) {
        out[i] = out[last_valid];
    }

    int prev = first_valid;
    for (int i = first_valid + 1; i <= last_valid; i++) {
        if (nan_mask[i] == 0u) {
            int gap = i - prev;
            if (gap > 1) {
                float v0 = out[prev];
                float dv = (out[i] - v0) / (float)gap;
                for (int k = 1; k < gap; k++) {
                    out[prev + k] = v0 + dv * (float)k;
                }
            }
            prev = i;
        }
    }
    return 0;
}

/*
 * Direct Form II Transposed biquad in double precision with reflection warmup
 * and exact DC steady-state initialization so t=0 has no step transient.
 */
static void biquad_df2t(const float *in, float *out, int n,
                        double b0, double b1, double b2,
                        double a1, double a2, int is_highpass) {
    if (n <= 0) {
        return;
    }
    double dc = (double)in[0];
    double z1 = 0.0;
    double z2 = 0.0;

    if (!is_highpass) {
        /* Steady-state for y == x == dc when DC gain (b0+b1+b2)/(1+a1+a2) == 1 */
        z2 = (b2 - a2) * dc;
        z1 = (b1 - a1) * dc + z2;
    }

    int pad = (n > 1) ? ((n - 1 < 64) ? (n - 1) : 64) : 0;
    for (int k = pad; k >= 1; k--) {
        double ref = 2.0 * dc - (double)in[k];
        double x = ref - (is_highpass ? dc : 0.0);
        double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
    }

    for (int i = 0; i < n; i++) {
        double x = (double)in[i] - (is_highpass ? dc : 0.0);
        double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        out[i] = (float)y;
    }
}

void sl_ecg_bandpass_5_15(const float *in, float *out, int n) {
    /* 2nd-order Butterworth HPF, fc = 5 Hz, fs = 250 Hz */
    const double h_b0 =  0.914969144113083;
    const double h_b1 = -1.829938288226165;
    const double h_b2 =  0.914969144113083;
    const double h_a1 = -1.822694925196308;
    const double h_a2 =  0.837181651256023;

    /* 2nd-order Butterworth LPF, fc = 15 Hz, fs = 250 Hz */
    const double l_b0 =  0.027859766117136;
    const double l_b1 =  0.055719532234272;
    const double l_b2 =  0.027859766117136;
    const double l_a1 = -1.475480443592646;
    const double l_a2 =  0.586919508061190;

    biquad_df2t(in, out, n, h_b0, h_b1, h_b2, h_a1, h_a2, 1);
    biquad_df2t(out, out, n, l_b0, l_b1, l_b2, l_a1, l_a2, 0);
}

void sl_pulse_lowpass_15(const float *in, float *out, int n) {
    /* 2nd-order Butterworth LPF, fc = 15 Hz, fs = 250 Hz */
    const double l_b0 =  0.027859766117136;
    const double l_b1 =  0.055719532234272;
    const double l_b2 =  0.027859766117136;
    const double l_a1 = -1.475480443592646;
    const double l_a2 =  0.586919508061190;

    biquad_df2t(in, out, n, l_b0, l_b1, l_b2, l_a1, l_a2, 0);
}

void sl_moving_sum(const float *in, float *out, int n, int win) {
    if (n <= 0 || win <= 0) {
        return;
    }
    double acc = 0.0;
    for (int i = 0; i < n; i++) {
        acc += (double)in[i];
        if (i >= win) {
            acc -= (double)in[i - win];
        }
        out[i] = (float)acc;
    }
}

void sl_moving_mean(const float *in, float *out, int n, int win) {
    if (n <= 0 || win <= 0) {
        return;
    }
    double acc = 0.0;
    for (int i = 0; i < n; i++) {
        acc += (double)in[i];
        if (i >= win) {
            acc -= (double)in[i - win];
        }
        int denom = (i + 1 < win) ? (i + 1) : win;
        out[i] = (float)(acc / (double)denom);
    }
}
