#ifndef SL_SLR_H
#define SL_SLR_H

#include <stddef.h>
#include <stdint.h>
#include "sl_core.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SLR_MAGIC_0 'S'
#define SLR_MAGIC_1 'L'
#define SLR_MAGIC_2 'R'
#define SLR_MAGIC_3 '1'
#define SLR_VERSION 1u
#define SLR_HDR_BYTES 24u
#define SLR_CHAN_BYTES 20u

typedef struct {
    char  name[8];
    uint8_t kind;
    float gain;
    float base;
} slr_chan_info_t;

typedef struct {
    uint16_t version;
    uint16_t nchan;
    uint32_t fs;
    uint32_t nsamples;
    uint32_t alarm_sample;
    uint8_t  alarm_type;
    uint8_t  label;
    slr_chan_info_t chans[SL_MAX_CHANS];
    int16_t *samples;  /* owned by slr_record_t when loaded via slr_load_file */
} slr_record_t;

int  slr_load_file(const char *path, slr_record_t *rec);
void slr_free(slr_record_t *rec);

/*
 * Extract sample range [start, end) into physical-unit float buffers (ch_bufs[c]).
 * Converts INT16_MIN to NAN. Caller provides ch_bufs[c] of length >= (end - start).
 */
int slr_extract_window(const slr_record_t *rec, uint32_t start, uint32_t end,
                       float *const ch_bufs[SL_MAX_CHANS], sl_chan_t *out_ch);

#ifdef __cplusplus
}
#endif

#endif /* SL_SLR_H */
