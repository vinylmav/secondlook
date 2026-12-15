#ifndef SL_PROTO_H
#define SL_PROTO_H

#include <devctl.h>
#include <stdint.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>

#define SL_ANN_NAME     "secondlook_ann"

#define SL_SHM_EVENTS   "/sl_events"
#define SL_SHM_ECG      "/sl_bed4_ecg"
#define SL_SHM_PPG      "/sl_bed4_ppg"
#define SL_SHM_ABP      "/sl_bed4_abp"

#define SL_DEV_ECG      "/dev/sl/bed4/ecg"
#define SL_DEV_PPG      "/dev/sl/bed4/ppg"
#define SL_DEV_ABP      "/dev/sl/bed4/abp"

#define SL_UID_BEDSIM   1001u
#define SL_UID_VERIFIER 1002u
#define SL_UID_WARDVIEW 1003u

enum {
    SL_MSG_ALARM   = _IO_MAX + 1,
    SL_MSG_VERDICT = _IO_MAX + 2,
    SL_MSG_HELLO   = _IO_MAX + 3
};

enum {
    SL_PULSE_ALARM        = _PULSE_CODE_MINAVAIL,
    SL_PULSE_HOLD_EXPIRED = _PULSE_CODE_MINAVAIL + 1,
    SL_PULSE_RECHECK      = _PULSE_CODE_MINAVAIL + 2,
    SL_PULSE_ESCALATE     = _PULSE_CODE_MINAVAIL + 3,
    SL_PULSE_TICK         = _PULSE_CODE_MINAVAIL + 4
};

typedef struct {
    uint16_t type;
    uint16_t alarm_type;
    uint32_t alarm_id;
    uint64_t onset_ns;
    uint32_t onset_sample;
    uint32_t pad;
} sl_alarm_msg_t;

typedef struct {
    uint16_t type;
    uint8_t  verdict;
    uint8_t  reason;
    uint32_t alarm_id;
    int16_t  evidence_ch;
    uint16_t evidence_hr_x10;
    uint32_t compute_us;
} sl_verdict_msg_t;

typedef struct {
    uint16_t type;
    uint16_t pad;
    int32_t  pid;
    int32_t  chid;
} sl_hello_msg_t;

_Static_assert(sizeof(sl_alarm_msg_t) == 24, "sl_alarm_msg_t size");
_Static_assert(sizeof(sl_verdict_msg_t) == 16, "sl_verdict_msg_t size");
_Static_assert(sizeof(sl_hello_msg_t) == 12, "sl_hello_msg_t size");

typedef struct {
    char  path[128];
    float start_sec;
} sl_load_req_t;

#define SL_DCMD_LEAD_OFF  __DIOT(_DCMD_MISC, 1, float)
#define SL_DCMD_NOISE     __DIOT(_DCMD_MISC, 2, float)
#define SL_DCMD_FLATLINE  __DIOT(_DCMD_MISC, 3, float)
#define SL_DCMD_LOAD      __DIOT(_DCMD_MISC, 4, sl_load_req_t)

#define SL_FAULT_LEAD_OFF (1u << 0)
#define SL_FAULT_NOISE    (1u << 1)
#define SL_FAULT_FLATLINE (1u << 2)

#endif /* SL_PROTO_H */
