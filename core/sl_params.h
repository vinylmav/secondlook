#ifndef SL_PARAMS_H
#define SL_PARAMS_H

#define SL_FS             250
#define SL_WIN_SAMPLES    4000   /* 16 s ending at alarm onset */
#define SL_EVAL_SAMPLES   2500   /* last 10 s evaluated for alarm rules */
#define SL_MAX_CHANS      8
#define SL_MAX_BEATS      128
#define SL_SCRATCH_BYTES  (96u * 1024u)

typedef struct {
    float sqi_good;         /* minimum SQI [0..1] for an independent channel to be trusted */
    float ebr_ok;           /* minimum 5-beat HR (bpm) to refute bradycardia */
    float etc_ok;           /* maximum 17-beat HR (bpm) to refute tachycardia */
    float asy_max_gap_s;    /* maximum allowed gap (s) to refute asystole */
    float vta_max_hr;       /* maximum regular pulse HR (bpm) to refute VT when ECG SQI is low */
    float vta_max_cv;       /* maximum RR coefficient of variation for regular pulse in VTA */
    float vfb_max_drop;     /* max fractional pulse amplitude drop allowed in VFB (0.50 = 50%) */
    float abp_min_pp_mmhg;  /* minimum median ABP pulse pressure (mmHg) for valid ABP */
} sl_params_t;

static inline sl_params_t sl_default_params(void) {
    sl_params_t p;
    /* Frozen consensus parameters from 5-fold stratified CV (seed=2015) */
    p.sqi_good        = 0.90f;
    p.ebr_ok          = 50.0f;
    p.etc_ok          = 105.0f;
    p.asy_max_gap_s   = 3.0f;
    p.vta_max_hr      = 100.0f;
    p.vta_max_cv      = 0.20f;
    p.vfb_max_drop    = 0.50f;
    p.abp_min_pp_mmhg = 10.0f;
    return p;
}

#endif /* SL_PARAMS_H */
