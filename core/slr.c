#include "slr.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static float read_f32_le(const uint8_t *p) {
    uint32_t u = read_u32_le(p);
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

int slr_load_file(const char *path, slr_record_t *rec) {
    if (!path || !rec) {
        return -EINVAL;
    }
    memset(rec, 0, sizeof(*rec));

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return -errno;
    }

    uint8_t hdr[SLR_HDR_BYTES];
    if (fread(hdr, 1, SLR_HDR_BYTES, fp) != SLR_HDR_BYTES) {
        fclose(fp);
        return -EIO;
    }
    if (hdr[0] != SLR_MAGIC_0 || hdr[1] != SLR_MAGIC_1 ||
        hdr[2] != SLR_MAGIC_2 || hdr[3] != SLR_MAGIC_3) {
        fclose(fp);
        return -EINVAL;
    }

    rec->version      = read_u16_le(hdr + 4);
    rec->nchan        = read_u16_le(hdr + 6);
    rec->fs           = read_u32_le(hdr + 8);
    rec->nsamples     = read_u32_le(hdr + 12);
    rec->alarm_sample = read_u32_le(hdr + 16);
    rec->alarm_type   = hdr[20];
    rec->label        = hdr[21];

    if (rec->version != SLR_VERSION || rec->nchan == 0 ||
        rec->nchan > SL_MAX_CHANS || rec->fs == 0 || rec->nsamples == 0 ||
        rec->alarm_sample > rec->nsamples ||
        rec->alarm_type < SL_ASY || rec->alarm_type > SL_VFB) {
        fclose(fp);
        return -EINVAL;
    }

    uint8_t cbuf[SL_MAX_CHANS * SLR_CHAN_BYTES];
    size_t cbytes = (size_t)rec->nchan * SLR_CHAN_BYTES;
    if (fread(cbuf, 1, cbytes, fp) != cbytes) {
        fclose(fp);
        return -EIO;
    }
    for (uint16_t c = 0; c < rec->nchan; c++) {
        const uint8_t *p = cbuf + (size_t)c * SLR_CHAN_BYTES;
        memcpy(rec->chans[c].name, p, 8);
        rec->chans[c].name[7] = '\0';
        rec->chans[c].kind = p[8];
        rec->chans[c].gain = read_f32_le(p + 12);
        rec->chans[c].base = read_f32_le(p + 16);
    }

    size_t nvals = (size_t)rec->nsamples * (size_t)rec->nchan;
    if (nvals > SIZE_MAX / sizeof(int16_t)) {
        fclose(fp);
        return -EOVERFLOW;
    }
    int16_t *samples = (int16_t *)malloc(nvals * sizeof(int16_t));
    if (!samples) {
        fclose(fp);
        return -ENOMEM;
    }

    /* Read in raw bytes and decode little-endian int16 safely on any endianness */
    uint8_t *raw = (uint8_t *)samples;
    if (fread(raw, 2, nvals, fp) != nvals) {
        free(samples);
        fclose(fp);
        return -EIO;
    }
    fclose(fp);

    for (size_t i = 0; i < nvals; i++) {
        uint16_t u = (uint16_t)raw[2 * i] | ((uint16_t)raw[2 * i + 1] << 8);
        int16_t s;
        memcpy(&s, &u, sizeof(s));
        samples[i] = s;
    }

    rec->samples = samples;
    return 0;
}

void slr_free(slr_record_t *rec) {
    if (!rec) {
        return;
    }
    free(rec->samples);
    memset(rec, 0, sizeof(*rec));
}

int slr_extract_window(const slr_record_t *rec, uint32_t start, uint32_t end,
                       float *const ch_bufs[SL_MAX_CHANS], sl_chan_t *out_ch) {
    if (!rec || !rec->samples || !ch_bufs || !out_ch) {
        return -EINVAL;
    }
    if (start >= end || end > rec->nsamples) {
        return -EINVAL;
    }
    int n = (int)(end - start);
    for (uint16_t c = 0; c < rec->nchan; c++) {
        if (!ch_bufs[c]) {
            return -EINVAL;
        }
        float gain = rec->chans[c].gain;
        float base = rec->chans[c].base;
        for (int i = 0; i < n; i++) {
            uint32_t idx = start + (uint32_t)i;
            int16_t raw = rec->samples[(size_t)idx * rec->nchan + c];
            if (raw == INT16_MIN || gain <= 0.0f) {
                ch_bufs[c][i] = NAN;
            } else {
                ch_bufs[c][i] = ((float)raw - base) / gain;
            }
        }
        out_ch[c].x    = ch_bufs[c];
        out_ch[c].n    = n;
        out_ch[c].kind = (int)rec->chans[c].kind;
    }
    return 0;
}
