#ifndef SL_RING_H
#define SL_RING_H

#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include "../../core/sl_params.h"

#define SL_WAVE_MAGIC   0x534C5247u /* "SLRG" */
#define SL_EVENT_MAGIC  0x534C4556u /* "SLEV" */
#define SL_RING_CAP     16384u      /* power of 2: ~65.5 s at 250 Hz */
#define SL_EVENT_CAP    256u        /* power of 2 */

enum {
    SL_STATE_HOLDING = 1,
    SL_STATE_QUIET   = 2,
    SL_STATE_LOUD    = 3
};

typedef struct {
    char    name[8];
    uint8_t kind;
    uint8_t pad[3];
    float   gain;
    float   base;
} sl_ring_chan_t;

typedef struct {
    uint32_t valid;
    uint32_t alarm_id;
    uint16_t alarm_type;
    uint16_t label;
    uint32_t onset_sample;
    uint64_t onset_ns;
} sl_alarm_desc_t;

typedef struct {
    atomic_uint_fast64_t seq; /* seqlock: odd = update in progress, even = stable */
    uint32_t magic;
    uint32_t version;
    uint32_t fs;
    uint32_t nchan;
    uint32_t cap;
    uint32_t generation;
    uint32_t fault_flags;
    uint32_t pad0;
    uint64_t write_idx;       /* next monotonic sample index to be written */
    uint64_t start_idx;       /* earliest valid sample index in current generation */
    uint64_t heartbeat_ns;    /* CLOCK_MONOTONIC timestamp updated every 40 ms tick */
    char     record_name[64];
    sl_ring_chan_t  chans[SL_MAX_CHANS];
    sl_alarm_desc_t last_alarm;
    int16_t  samples[SL_RING_CAP][SL_MAX_CHANS];
} sl_wave_ring_t;

typedef struct {
    uint64_t seq_no;
    uint64_t timestamp_ns;
    uint32_t alarm_id;
    uint16_t alarm_type;
    uint8_t  state;
    uint8_t  verdict;
    uint8_t  reason;
    int8_t   evidence_ch;
    uint16_t evidence_hr_x10;
    uint32_t compute_us;
    char     record_name[32];
    char     text[128];
} sl_event_t;

typedef struct {
    atomic_uint_fast64_t seq;
    uint32_t magic;
    uint32_t version;
    uint32_t cap;
    uint32_t verifier_up;
    uint64_t write_idx;
    uint64_t alarms;
    uint64_t loud;
    uint64_t quiet;
    uint64_t late_verdicts;
    uint64_t verifier_disconnects;
    uint64_t verifier_restarts;
    uint32_t max_verdict_us;
    uint32_t pad0;
    sl_event_t events[SL_EVENT_CAP];
} sl_event_ring_t;

static inline void sl_wave_begin_write(sl_wave_ring_t *r) {
    uint_fast64_t s = atomic_load_explicit(&r->seq, memory_order_relaxed);
    atomic_store_explicit(&r->seq, s + 1u, memory_order_release);
}

static inline void sl_wave_end_write(sl_wave_ring_t *r) {
    uint_fast64_t s = atomic_load_explicit(&r->seq, memory_order_relaxed);
    atomic_store_explicit(&r->seq, s + 1u, memory_order_release);
}

/*
 * Lock-free snapshot of `n` samples ending at `end_idx` (or latest if end_idx == UINT64_MAX).
 * Converts int16_t to physical float (INT16_MIN -> NAN).
 * Returns 0 on success, -1 on inconsistent read or missing/insufficient samples.
 */
static inline int sl_wave_read_phys(const sl_wave_ring_t *r, uint64_t end_idx,
                                    int n, float out_bufs[SL_MAX_CHANS][SL_WIN_SAMPLES],
                                    uint32_t *out_nchan, uint8_t out_kinds[SL_MAX_CHANS],
                                    uint64_t *out_write_idx, uint32_t *out_gen,
                                    uint64_t *out_hb_ns) {
    if (!r || n <= 0 || n > SL_WIN_SAMPLES) {
        return -1;
    }
    for (int attempt = 0; attempt < 16; attempt++) {
        uint_fast64_t s1 = atomic_load_explicit(&r->seq, memory_order_acquire);
        if ((s1 & 1u) != 0u) {
            continue;
        }
        if (r->magic != SL_WAVE_MAGIC || r->cap != SL_RING_CAP) {
            return -1;
        }
        uint32_t nchan = r->nchan;
        if (nchan > SL_MAX_CHANS) {
            return -1;
        }
        uint64_t w = r->write_idx;
        uint64_t s_min = r->start_idx;
        uint64_t hb = r->heartbeat_ns;
        uint32_t gen = r->generation;
        uint64_t target_end = (end_idx == UINT64_MAX) ? w : end_idx;
        if (target_end > w || target_end < (uint64_t)n ||
            (target_end - (uint64_t)n) < s_min ||
            (w - (target_end - (uint64_t)n)) > SL_RING_CAP) {
            atomic_thread_fence(memory_order_acquire);
            uint_fast64_t s2 = atomic_load_explicit(&r->seq, memory_order_acquire);
            if (s1 == s2) return -1;
            continue;
        }

        uint64_t start = target_end - (uint64_t)n;
        sl_ring_chan_t ch_meta[SL_MAX_CHANS];
        memcpy(ch_meta, r->chans, sizeof(ch_meta));

        for (uint32_t c = 0; c < nchan; c++) {
            out_kinds[c] = ch_meta[c].kind;
            float gain = ch_meta[c].gain;
            float base = ch_meta[c].base;
            for (int i = 0; i < n; i++) {
                uint64_t idx = (start + (uint64_t)i) & (SL_RING_CAP - 1u);
                int16_t raw = r->samples[idx][c];
                if (raw == INT16_MIN || gain <= 0.0f) {
                    out_bufs[c][i] = NAN;
                } else {
                    out_bufs[c][i] = ((float)raw - base) / gain;
                }
            }
        }

        atomic_thread_fence(memory_order_acquire);
        uint_fast64_t s2 = atomic_load_explicit(&r->seq, memory_order_acquire);
        if (s1 == s2) {
            if (out_nchan) *out_nchan = nchan;
            if (out_write_idx) *out_write_idx = w;
            if (out_gen) *out_gen = gen;
            if (out_hb_ns) *out_hb_ns = hb;
            return 0;
        }
    }
    return -1;
}

static inline int sl_wave_read_alarm(const sl_wave_ring_t *r, sl_alarm_desc_t *out,
                                     char record_name[64]) {
    if (!r || !out) return -1;
    for (int attempt = 0; attempt < 16; attempt++) {
        uint_fast64_t s1 = atomic_load_explicit(&r->seq, memory_order_acquire);
        if ((s1 & 1u) != 0u) continue;
        if (r->magic != SL_WAVE_MAGIC) return -1;
        sl_alarm_desc_t tmp = r->last_alarm;
        char rec[64];
        memcpy(rec, r->record_name, sizeof(rec));
        atomic_thread_fence(memory_order_acquire);
        uint_fast64_t s2 = atomic_load_explicit(&r->seq, memory_order_acquire);
        if (s1 == s2) {
            *out = tmp;
            if (record_name) memcpy(record_name, rec, 64);
            return 0;
        }
    }
    return -1;
}

static inline void sl_event_begin_write(sl_event_ring_t *e) {
    uint_fast64_t s = atomic_load_explicit(&e->seq, memory_order_relaxed);
    atomic_store_explicit(&e->seq, s + 1u, memory_order_release);
}

static inline void sl_event_end_write(sl_event_ring_t *e) {
    uint_fast64_t s = atomic_load_explicit(&e->seq, memory_order_relaxed);
    atomic_store_explicit(&e->seq, s + 1u, memory_order_release);
}

#endif /* SL_RING_H */
