#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../../core/sl_core.h"
#include "../../core/sl_params.h"
#include "../../core/slr.h"

static uint8_t g_scratch[SL_SCRATCH_BYTES];
static float   g_ch_bufs[SL_MAX_CHANS][SL_WIN_SAMPLES];

typedef struct {
    int tp, fn, fp, tn;
} counts_t;

static const char *alarm_short(sl_alarm_t t) {
    switch (t) {
    case SL_ASY: return "ASY";
    case SL_EBR: return "EBR";
    case SL_ETC: return "ETC";
    case SL_VTA: return "VTA";
    case SL_VFB: return "VFB";
    default:     return "UNK";
    }
}

static void record_basename(const char *path, char *out, size_t out_sz) {
    const char *slash = strrchr(path, '/');
    const char *base = slash ? (slash + 1) : path;
    size_t len = strlen(base);
    if (len > 4 && strcmp(base + len - 4, ".slr") == 0) {
        len -= 4;
    }
    if (len >= out_sz) len = out_sz - 1;
    memcpy(out, base, len);
    out[len] = '\0';
}

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int eval_one(const char *path, const sl_params_t *params, float *ch_ptrs[SL_MAX_CHANS],
                    counts_t per_type[6], counts_t *total) {
    slr_record_t rec;
    int rc = slr_load_file(path, &rec);
    if (rc != 0) {
        fprintf(stderr, "error: failed to load %s (%d)\n", path, rc);
        return -1;
    }

    uint32_t end = rec.alarm_sample;
    uint32_t start = (end > SL_WIN_SAMPLES) ? (end - SL_WIN_SAMPLES) : 0u;
    sl_chan_t ch[SL_MAX_CHANS];
    if (slr_extract_window(&rec, start, end, ch_ptrs, ch) != 0) {
        fprintf(stderr, "error: extract window failed for %s\n", path);
        slr_free(&rec);
        return -1;
    }

    sl_result_t res;
    uint64_t t0 = now_ns();
    sl_verify((sl_alarm_t)rec.alarm_type, ch, (int)rec.nchan,
              params, g_scratch, sizeof(g_scratch), &res);
    uint64_t t1 = now_ns();
    uint64_t compute_us = (t1 - t0) / 1000ULL;

    char rname[64];
    record_basename(path, rname, sizeof(rname));

    const char *verdict_str = (res.verdict == SL_SUSPECT) ? "SUSPECT" : "CONFIRMED";
    printf("%s,%s,%u,%s,%s,%d,%.1f,%llu\n",
           rname,
           alarm_short((sl_alarm_t)rec.alarm_type),
           (unsigned)rec.label,
           verdict_str,
           sl_reason_code_str(res.reason),
           res.evidence_ch,
           (double)res.evidence_hr,
           (unsigned long long)compute_us);

    int sounded = (res.verdict == SL_CONFIRMED) ? 1 : 0;
    int is_true = (rec.label == 1) ? 1 : 0;
    counts_t *ct = &per_type[rec.alarm_type];

    if (is_true && sounded)       { ct->tp++; total->tp++; }
    else if (is_true && !sounded) { ct->fn++; total->fn++; }
    else if (!is_true && sounded) { ct->fp++; total->fp++; }
    else                          { ct->tn++; total->tn++; }

    slr_free(&rec);
    return 0;
}

int main(int argc, char **argv) {
    sl_params_t params = sl_default_params();
    const char *list_file = NULL;
    int first_file = 1;

    if (argc >= 3 && strcmp(argv[1], "--list") == 0) {
        list_file = argv[2];
        first_file = 3;
    } else if (argc < 2) {
        fprintf(stderr, "Usage: %s [--list paths.txt] [record.slr ...]\n", argv[0]);
        return 1;
    }

    counts_t per_type[6];
    memset(per_type, 0, sizeof(per_type));
    counts_t total = {0, 0, 0, 0};

    float *ch_ptrs[SL_MAX_CHANS];
    for (int c = 0; c < SL_MAX_CHANS; c++) {
        ch_ptrs[c] = g_ch_bufs[c];
    }

    printf("record,type,label,verdict,reason,evidence_ch,evidence_hr,compute_us\n");

    if (list_file) {
        FILE *fp = fopen(list_file, "r");
        if (!fp) {
            fprintf(stderr, "error: cannot open list %s: %s\n", list_file, strerror(errno));
            return 1;
        }
        char line[512];
        while (fgets(line, sizeof(line), fp)) {
            char *nl = strpbrk(line, "\r\n");
            if (nl) *nl = '\0';
            if (line[0] == '\0') continue;
            if (eval_one(line, &params, ch_ptrs, per_type, &total) != 0) {
                fclose(fp);
                return 1;
            }
        }
        fclose(fp);
    }

    for (int i = first_file; i < argc; i++) {
        if (eval_one(argv[i], &params, ch_ptrs, per_type, &total) != 0) {
            return 1;
        }
    }

    fprintf(stderr, "\n=== SecondLook QNX Target Evaluation Summary ===\n");
    fprintf(stderr, "%-6s %5s %5s %5s %5s %8s\n", "Type", "TP", "FN", "FP", "TN", "Score");
    for (int t = SL_ASY; t <= SL_VFB; t++) {
        counts_t *ct = &per_type[t];
        int denom = ct->tp + ct->tn + ct->fp + 5 * ct->fn;
        double sc = denom > 0 ? 100.0 * (double)(ct->tp + ct->tn) / (double)denom : 0.0;
        fprintf(stderr, "%-6s %5d %5d %5d %5d %7.2f%%\n",
                alarm_short((sl_alarm_t)t), ct->tp, ct->fn, ct->fp, ct->tn, sc);
    }
    int tot_denom = total.tp + total.tn + total.fp + 5 * total.fn;
    double tot_sc = tot_denom > 0 ? 100.0 * (double)(total.tp + total.tn) / (double)tot_denom : 0.0;
    fprintf(stderr, "------------------------------------------\n");
    fprintf(stderr, "%-6s %5d %5d %5d %5d %7.2f%%\n",
            "ALL", total.tp, total.fn, total.fp, total.tn, tot_sc);

    return 0;
}
