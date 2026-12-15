#ifndef SL_CORE_H
#define SL_CORE_H

#include <stddef.h>
#include "sl_params.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SL_CONFIRMED = 1,
    SL_SUSPECT   = 2
} sl_verdict_t;

typedef enum {
    SL_ASY = 1,
    SL_EBR = 2,
    SL_ETC = 3,
    SL_VTA = 4,
    SL_VFB = 5
} sl_alarm_t;

typedef enum {
    SL_CH_OTHER = 0,
    SL_CH_ECG   = 1,
    SL_CH_PPG   = 2,
    SL_CH_ABP   = 3
} sl_ch_kind_t;

typedef enum {
    SL_R_NO_EVIDENCE        = 1,
    SL_R_ASY_BEATS          = 2,
    SL_R_EBR_RATE           = 3,
    SL_R_ETC_RATE           = 4,
    SL_R_VTA_PULSE          = 5,
    SL_R_VFB_PULSE          = 6,
    SL_R_CONFIRMED_EVENT    = 7,
    SL_R_BAD_ARGS           = 8,
    SL_R_VERIFIER_DOWN      = 9,
    SL_R_NO_VERDICT_IN_TIME = 10,
    SL_R_MAX_QUIET_REACHED  = 11
} sl_reason_t;

typedef struct {               /* one channel window, physical units */
    const float *x;            /* samples, NAN = missing */
    int          n;            /* samples in window */
    int          kind;         /* 1 ECG, 2 PPG, 3 ABP, 0 OTHER */
} sl_chan_t;

typedef struct {
    sl_verdict_t verdict;
    int          reason;       /* SL_R_* code */
    int          evidence_ch;  /* channel index that justified SUSPECT, -1 if none */
    float        evidence_hr;  /* bpm on that channel */
    float        sqi[SL_MAX_CHANS];
} sl_result_t;

/*
 * Uses ONLY data at or before alarm onset (caller provides window ending at onset).
 * No malloc, no I/O, bounded loops. Caller provides scratch (>= SL_SCRATCH_BYTES).
 * Returns 0 on success, < 0 on invalid arguments (still populates *out as SL_CONFIRMED).
 */
int sl_verify(sl_alarm_t type, const sl_chan_t *ch, int nch,
              const sl_params_t *p, void *scratch, size_t scratch_len,
              sl_result_t *out);

const char *sl_alarm_name(sl_alarm_t type);
const char *sl_reason_code_str(int reason);
int sl_format_reason(const sl_result_t *res, int evidence_kind,
                     char *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* SL_CORE_H */
