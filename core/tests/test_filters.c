#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../sl_internal.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static float rms_range(const float *x, int start, int end) {
    double s = 0.0;
    for (int i = start; i < end; i++) {
        s += (double)x[i] * (double)x[i];
    }
    return (float)sqrt(s / (double)(end - start));
}

static void test_bandpass_response(void) {
    float in[1000], out[1000];
    /* 10 Hz passband sine */
    for (int i = 0; i < 1000; i++) {
        in[i] = sinf(2.0f * (float)M_PI * 10.0f * (float)i / (float)SL_FS);
    }
    sl_ecg_bandpass_5_15(in, out, 1000);
    float r10 = rms_range(out, 250, 950);
    assert(r10 > 0.50f); /* 10 Hz passes cleanly */

    /* 0.5 Hz baseline wander + DC offset */
    for (int i = 0; i < 1000; i++) {
        in[i] = 5.0f + sinf(2.0f * (float)M_PI * 0.5f * (float)i / (float)SL_FS);
    }
    sl_ecg_bandpass_5_15(in, out, 1000);
    float r05 = rms_range(out, 250, 950);
    assert(r05 < 0.05f); /* DC & 0.5 Hz attenuated */

    /* 60 Hz powerline */
    for (int i = 0; i < 1000; i++) {
        in[i] = sinf(2.0f * (float)M_PI * 60.0f * (float)i / (float)SL_FS);
    }
    sl_ecg_bandpass_5_15(in, out, 1000);
    float r60 = rms_range(out, 250, 950);
    assert(r60 < 0.05f); /* 60 Hz attenuated */
    printf("PASS test_bandpass_response (r10=%.3f, r05=%.4f, r60=%.4f)\n", r10, r05, r60);
}

static void test_lowpass_response(void) {
    float in[1000], out[1000];
    /* Pure DC 80 mmHg must have zero step transient at sample 0 */
    for (int i = 0; i < 1000; i++) in[i] = 80.0f;
    sl_pulse_lowpass_15(in, out, 1000);
    assert(fabsf(out[0] - 80.0f) < 1e-4f);

    /* 2 Hz pulse fundamental + 80 mmHg DC */
    for (int i = 0; i < 1000; i++) {
        in[i] = 80.0f + 20.0f * sinf(2.0f * (float)M_PI * 2.0f * (float)i / (float)SL_FS);
    }
    sl_pulse_lowpass_15(in, out, 1000);
    assert(fabsf(out[0] - 80.0f) < 6.0f); /* causal LPF group delay ~5 samples */
    for (int i = 0; i < 1000; i++) {
        out[i] -= 80.0f;
    }
    float r2 = rms_range(out, 250, 950);
    assert(r2 > 13.5f); /* 20 / sqrt(2) = 14.14 */

    /* 60 Hz noise */
    for (int i = 0; i < 1000; i++) {
        in[i] = sinf(2.0f * (float)M_PI * 60.0f * (float)i / (float)SL_FS);
    }
    sl_pulse_lowpass_15(in, out, 1000);
    float r60 = rms_range(out, 250, 950);
    assert(r60 < 0.05f);
    printf("PASS test_lowpass_response (r2=%.3f, r60=%.4f)\n", r2, r60);
}

static void test_nan_imputation(void) {
    float in[20], out[20], bp[20];
    uint8_t mask[20];
    for (int i = 0; i < 20; i++) in[i] = (float)i;
    in[0] = NAN;
    in[1] = NAN;
    in[5] = NAN;
    in[6] = NAN;
    in[19] = NAN;

    int fin = 0;
    assert(sl_impute_nan(in, 20, out, mask, &fin) == 0);
    assert(fin == 15);
    assert(mask[0] == 1 && mask[5] == 1 && mask[19] == 1 && mask[4] == 0);
    assert(fabsf(out[0] - 2.0f) < 1e-5f);
    assert(fabsf(out[5] - 5.0f) < 1e-5f);
    assert(fabsf(out[6] - 6.0f) < 1e-5f);
    assert(fabsf(out[19] - 18.0f) < 1e-5f);

    sl_ecg_bandpass_5_15(out, bp, 20);
    for (int i = 0; i < 20; i++) {
        assert(isfinite(bp[i]));
    }

    for (int i = 0; i < 20; i++) in[i] = NAN;
    assert(sl_impute_nan(in, 20, out, mask, &fin) < 0);
    assert(fin == 0);
    printf("PASS test_nan_imputation\n");
}

int main(void) {
    test_bandpass_response();
    test_lowpass_response();
    test_nan_imputation();
    return 0;
}
