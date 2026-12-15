#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../../core/sl_core.h"
#include "../../core/slr.h"
#include "../include/sl_proto.h"
#include "../include/sl_ring.h"

#define TICK_MS       40
#define TICK_SAMPLES  10
#define PREFILL_SEC   30
#define EOF_HOLD_TICKS 125 /* 5 s pause at end of record before playlist advance */

static sl_wave_ring_t *g_ring = NULL;
static uint8_t         g_dev_kind = SL_CH_ECG;
static const char     *g_dev_name = "ecg";
static const char     *g_dev_path = SL_DEV_ECG;
static const char     *g_shm_path = SL_SHM_ECG;

static slr_record_t    g_rec;
static int             g_loaded = 0;
static int             g_chan_map[SL_MAX_CHANS];
static uint32_t        g_out_nchan = 0;
static uint32_t        g_cur_sample = 0;
static int             g_alarm_sent = 0;
static uint32_t        g_alarm_seq = 0;
static int             g_eof_ticks = 0;

static int             g_lead_off_rem = 0;
static int             g_noise_rem = 0;
static int             g_flatline_rem = 0;
static int16_t         g_flat_val[SL_MAX_CHANS];
static uint32_t        g_rng_state = 0x12345678u;

static int             g_ann_coid = -1;
static const char     *g_ann_name = SL_ANN_NAME;

static char            g_playlist_paths[128][256];
static int             g_playlist_count = 0;
static int             g_playlist_idx = 0;

static uint64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void extract_rec_name(const char *path, char out[64]) {
    const char *slash = strrchr(path, '/');
    const char *base = slash ? (slash + 1) : path;
    size_t len = strlen(base);
    if (len > 4 && strcmp(base + len - 4, ".slr") == 0) len -= 4;
    if (len >= 64) len = 63;
    memcpy(out, base, len);
    out[len] = '\0';
}

static uint32_t next_rand(void) {
    g_rng_state = g_rng_state * 1664525u + 1013904223u;
    return g_rng_state;
}

static int16_t apply_faults(int c, int16_t raw) {
    int16_t v = raw;
    if (g_lead_off_rem > 0) {
        return INT16_MIN;
    }
    if (g_flatline_rem > 0) {
        v = g_flat_val[c];
    } else if (v != INT16_MIN) {
        g_flat_val[c] = v;
    }
    if (g_noise_rem > 0 && v != INT16_MIN) {
        int32_t jitter = (int32_t)((next_rand() >> 16) % 6000u) - 3000;
        int32_t sum = (int32_t)v + jitter;
        if (sum <= INT16_MIN) sum = INT16_MIN + 1;
        if (sum > INT16_MAX) sum = INT16_MAX;
        v = (int16_t)sum;
    }
    return v;
}

static int load_record(const char *path, float start_sec) {
    slr_record_t next;
    int rc = slr_load_file(path, &next);
    if (rc != 0) {
        fprintf(stderr, "[bedsim:%s] load '%s' failed (%d)\n", g_dev_name, path, rc);
        return rc;
    }

    if (g_loaded) {
        slr_free(&g_rec);
        g_loaded = 0;
    }
    g_rec = next;
    g_loaded = 1;
    g_alarm_sent = 0;
    g_eof_ticks = 0;
    g_lead_off_rem = 0;
    g_noise_rem = 0;
    g_flatline_rem = 0;
    memset(g_flat_val, 0, sizeof(g_flat_val));

    g_out_nchan = 0;
    for (uint16_t c = 0; c < g_rec.nchan && g_out_nchan < SL_MAX_CHANS; c++) {
        if (g_rec.chans[c].kind == g_dev_kind) {
            g_chan_map[g_out_nchan++] = (int)c;
        }
    }

    uint32_t start_sample;
    if (start_sec < 0.0f) {
        start_sample = (g_rec.alarm_sample > 12u * SL_FS)
                     ? (g_rec.alarm_sample - 12u * SL_FS)
                     : 0u;
    } else {
        uint64_t s = (uint64_t)(start_sec * (float)SL_FS);
        start_sample = (s < g_rec.nsamples) ? (uint32_t)s : g_rec.nsamples;
    }

    uint32_t prefill_n = PREFILL_SEC * SL_FS;
    uint32_t prefill_start = (start_sample > prefill_n) ? (start_sample - prefill_n) : 0u;

    sl_wave_begin_write(g_ring);
    g_ring->generation++;
    g_ring->fs          = g_rec.fs;
    g_ring->nchan       = g_out_nchan;
    g_ring->fault_flags = 0;
    g_ring->start_idx   = prefill_start;
    g_ring->write_idx   = start_sample;
    g_ring->heartbeat_ns = mono_ns();
    extract_rec_name(path, g_ring->record_name);
    memset(&g_ring->last_alarm, 0, sizeof(g_ring->last_alarm));
    memset(g_ring->chans, 0, sizeof(g_ring->chans));

    for (uint32_t oc = 0; oc < g_out_nchan; oc++) {
        int sc = g_chan_map[oc];
        memcpy(g_ring->chans[oc].name, g_rec.chans[sc].name, 8);
        g_ring->chans[oc].kind = g_rec.chans[sc].kind;
        g_ring->chans[oc].gain = g_rec.chans[sc].gain;
        g_ring->chans[oc].base = g_rec.chans[sc].base;
    }

    for (uint32_t s = prefill_start; s < start_sample; s++) {
        uint32_t slot = s & (SL_RING_CAP - 1u);
        for (uint32_t oc = 0; oc < g_out_nchan; oc++) {
            int sc = g_chan_map[oc];
            int16_t raw = g_rec.samples[(size_t)s * g_rec.nchan + (size_t)sc];
            g_ring->samples[slot][oc] = raw;
            if (raw != INT16_MIN) g_flat_val[oc] = raw;
        }
    }
    sl_wave_end_write(g_ring);

    g_cur_sample = start_sample;
    printf("[bedsim:%s] loaded %s (chans=%u start=%.1fs alarm=%.1fs)\n",
           g_dev_name, g_ring->record_name, g_out_nchan,
           (double)g_cur_sample / SL_FS, (double)g_rec.alarm_sample / SL_FS);
    fflush(stdout);
    return 0;
}

static void send_alarm_to_annunciator(void) {
    if (g_dev_kind != SL_CH_ECG) return;

    uint64_t t_ns = mono_ns();
    uint32_t aid  = ++g_alarm_seq;

    sl_wave_begin_write(g_ring);
    g_ring->last_alarm.valid        = 1u;
    g_ring->last_alarm.alarm_id     = aid;
    g_ring->last_alarm.alarm_type   = g_rec.alarm_type;
    g_ring->last_alarm.label        = g_rec.label;
    g_ring->last_alarm.onset_sample = g_rec.alarm_sample;
    g_ring->last_alarm.onset_ns     = t_ns;
    sl_wave_end_write(g_ring);

    sl_alarm_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type         = SL_MSG_ALARM;
    msg.alarm_type   = g_rec.alarm_type;
    msg.alarm_id     = aid;
    msg.onset_ns     = t_ns;
    msg.onset_sample = g_rec.alarm_sample;

    for (int attempt = 0; attempt < 2; attempt++) {
        if (g_ann_coid < 0) {
            g_ann_coid = name_open(g_ann_name, 0);
        }
        if (g_ann_coid >= 0) {
            if (MsgSend(g_ann_coid, &msg, sizeof(msg), NULL, 0) == 0) {
                printf("[bedsim:ecg] sent ALARM id=%u type=%s (%s)\n",
                       aid, sl_alarm_name((sl_alarm_t)g_rec.alarm_type),
                       g_rec.label ? "true" : "false");
                fflush(stdout);
                return;
            }
            name_close(g_ann_coid);
            g_ann_coid = -1;
        }
    }
    fprintf(stderr, "[bedsim:ecg] warning: could not deliver ALARM id=%u to annunciator\n", aid);
}

static int on_tick(message_context_t *ctp, int code, unsigned flags, void *handle) {
    (void)ctp;
    (void)code;
    (void)flags;
    (void)handle;

    if (!g_loaded) {
        if (g_ring) {
            sl_wave_begin_write(g_ring);
            g_ring->heartbeat_ns = mono_ns();
            sl_wave_end_write(g_ring);
        }
        return 0;
    }

    if (g_cur_sample >= g_rec.nsamples) {
        sl_wave_begin_write(g_ring);
        g_ring->heartbeat_ns = mono_ns();
        sl_wave_end_write(g_ring);
        g_eof_ticks++;
        if (g_playlist_count > 0 && g_eof_ticks >= EOF_HOLD_TICKS) {
            g_playlist_idx = (g_playlist_idx + 1) % g_playlist_count;
            load_record(g_playlist_paths[g_playlist_idx], -1.0f);
        }
        return 0;
    }

    uint32_t rem = g_rec.nsamples - g_cur_sample;
    uint32_t n = (rem < TICK_SAMPLES) ? rem : TICK_SAMPLES;

    uint32_t fflags = 0;
    if (g_lead_off_rem > 0) fflags |= SL_FAULT_LEAD_OFF;
    if (g_noise_rem > 0)    fflags |= SL_FAULT_NOISE;
    if (g_flatline_rem > 0) fflags |= SL_FAULT_FLATLINE;

    sl_wave_begin_write(g_ring);
    g_ring->fault_flags = fflags;
    g_ring->heartbeat_ns = mono_ns();
    for (uint32_t i = 0; i < n; i++) {
        uint32_t s_idx = g_cur_sample + i;
        uint32_t slot = s_idx & (SL_RING_CAP - 1u);
        for (uint32_t oc = 0; oc < g_out_nchan; oc++) {
            int sc = g_chan_map[oc];
            int16_t raw = g_rec.samples[(size_t)s_idx * g_rec.nchan + (size_t)sc];
            g_ring->samples[slot][oc] = apply_faults(oc, raw);
        }
        if (g_lead_off_rem > 0) g_lead_off_rem--;
        if (g_noise_rem > 0)    g_noise_rem--;
        if (g_flatline_rem > 0) g_flatline_rem--;
    }
    g_cur_sample += n;
    g_ring->write_idx = g_cur_sample;
    sl_wave_end_write(g_ring);

    if (!g_alarm_sent && g_cur_sample >= g_rec.alarm_sample) {
        g_alarm_sent = 1;
        send_alarm_to_annunciator();
    }
    return 0;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
    iofunc_ocb_t *iocb = (iofunc_ocb_t *)ocb;
    int nonblock = 0;
    int status = iofunc_read_verify(ctp, msg, iocb, &nonblock);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    char buf[256];
    uint32_t fflags = g_ring ? g_ring->fault_flags : 0u;
    int len = snprintf(buf, sizeof(buf),
                       "%s,t=%.2f,nchan=%u,faults=0x%x(%s%s%s)\n",
                       (g_loaded && g_ring) ? g_ring->record_name : "none",
                       (double)g_cur_sample / (double)SL_FS,
                       g_out_nchan,
                       fflags,
                       (fflags & SL_FAULT_LEAD_OFF) ? "LEAD_OFF " : "",
                       (fflags & SL_FAULT_NOISE)    ? "NOISE " : "",
                       (fflags & SL_FAULT_FLATLINE) ? "FLATLINE" : (fflags ? "" : "none"));
    if (len < 0) len = 0;

    if (iocb->offset >= (off_t)len) {
        _IO_SET_READ_NBYTES(ctp, 0);
        return _RESMGR_NPARTS(0);
    }
    size_t avail = (size_t)len - (size_t)iocb->offset;
    size_t nbytes = (msg->i.nbytes < avail) ? msg->i.nbytes : avail;
    MsgReply(ctp->rcvid, (int)nbytes, buf + iocb->offset, nbytes);
    iocb->offset += (off_t)nbytes;
    return _RESMGR_NOREPLY;
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb) {
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT) return status;

    void *data = _DEVCTL_DATA(msg->i);
    int rc = EOK;

    switch (msg->i.dcmd) {
    case SL_DCMD_LEAD_OFF: {
        float sec = *(const float *)data;
        g_lead_off_rem = (sec > 0.0f) ? (int)(sec * (float)SL_FS) : 0;
        break;
    }
    case SL_DCMD_NOISE: {
        float sec = *(const float *)data;
        g_noise_rem = (sec > 0.0f) ? (int)(sec * (float)SL_FS) : 0;
        break;
    }
    case SL_DCMD_FLATLINE: {
        float sec = *(const float *)data;
        g_flatline_rem = (sec > 0.0f) ? (int)(sec * (float)SL_FS) : 0;
        break;
    }
    case SL_DCMD_LOAD: {
        sl_load_req_t req;
        memcpy(&req, data, sizeof(req));
        req.path[sizeof(req.path) - 1] = '\0';
        g_playlist_count = 0; /* explicit LOAD overrides playlist loop */
        if (load_record(req.path, req.start_sec) != 0) {
            rc = EINVAL;
        }
        break;
    }
    default:
        return ENOSYS;
    }

    if (rc != EOK) {
        return rc;
    }
    memset(&msg->o, 0, sizeof(msg->o));
    msg->o.ret_val = 0;
    return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o));
}

static int load_playlist_file(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) {
        perror("fopen playlist");
        return -1;
    }
    char line[256];
    while (g_playlist_count < 128 && fgets(line, sizeof(line), fp)) {
        char *nl = strpbrk(line, "\r\n#");
        if (nl) *nl = '\0';
        if (line[0] == '\0') continue;
        snprintf(g_playlist_paths[g_playlist_count], 256, "%s", line);
        g_playlist_count++;
    }
    fclose(fp);
    return (g_playlist_count > 0) ? 0 : -1;
}

int main(int argc, char **argv) {
    const char *slr_path = NULL;
    const char *playlist_path = NULL;
    float start_sec = -1.0f;
    uid_t target_uid = SL_UID_BEDSIM;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dev") == 0 && i + 1 < argc) {
            g_dev_name = argv[++i];
            if (strcmp(g_dev_name, "ecg") == 0) {
                g_dev_kind = SL_CH_ECG; g_dev_path = SL_DEV_ECG; g_shm_path = SL_SHM_ECG;
            } else if (strcmp(g_dev_name, "ppg") == 0) {
                g_dev_kind = SL_CH_PPG; g_dev_path = SL_DEV_PPG; g_shm_path = SL_SHM_PPG;
            } else if (strcmp(g_dev_name, "abp") == 0) {
                g_dev_kind = SL_CH_ABP; g_dev_path = SL_DEV_ABP; g_shm_path = SL_SHM_ABP;
            } else {
                fprintf(stderr, "unknown --dev %s\n", g_dev_name);
                return 1;
            }
        } else if (strcmp(argv[i], "--slr") == 0 && i + 1 < argc) {
            slr_path = argv[++i];
        } else if (strcmp(argv[i], "--playlist") == 0 && i + 1 < argc) {
            playlist_path = argv[++i];
        } else if (strcmp(argv[i], "--start-sec") == 0 && i + 1 < argc) {
            start_sec = strtof(argv[++i], NULL);
        } else if (strcmp(argv[i], "--uid") == 0 && i + 1 < argc) {
            target_uid = (uid_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--ann-name") == 0 && i + 1 < argc) {
            g_ann_name = argv[++i];
        }
    }

    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        perror("dispatch_create");
        return 1;
    }

    resmgr_connect_funcs_t connect_funcs;
    resmgr_io_funcs_t      io_funcs;
    iofunc_attr_t          attr;
    resmgr_attr_t          resmgr_attr;
    memset(&resmgr_attr, 0, sizeof(resmgr_attr));
    resmgr_attr.nparts_max = 1;
    resmgr_attr.msg_max_size = 2048;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                     _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read   = io_read;
    io_funcs.devctl = io_devctl;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);

    if (resmgr_attach(dpp, &resmgr_attr, g_dev_path, _FTYPE_ANY, 0,
                      &connect_funcs, &io_funcs, &attr) < 0) {
        perror("resmgr_attach");
        return 1;
    }

    shm_unlink(g_shm_path);
    int sfd = shm_open(g_shm_path, O_CREAT | O_RDWR, 0644);
    if (sfd < 0 || ftruncate(sfd, (off_t)sizeof(sl_wave_ring_t)) != 0) {
        perror("shm_open/ftruncate wave ring");
        return 1;
    }
    fchmod(sfd, 0644);
    g_ring = (sl_wave_ring_t *)mmap(NULL, sizeof(sl_wave_ring_t),
                                    PROT_READ | PROT_WRITE, MAP_SHARED, sfd, 0);
    close(sfd);
    if (g_ring == MAP_FAILED) {
        perror("mmap wave ring");
        return 1;
    }
    memset(g_ring, 0, sizeof(*g_ring));
    g_ring->magic   = SL_WAVE_MAGIC;
    g_ring->version = 1u;
    g_ring->fs      = SL_FS;
    g_ring->cap     = SL_RING_CAP;

    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 50;
    if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0) {
        fprintf(stderr, "[bedsim:%s] warning: sched_setscheduler(50): %s\n",
                g_dev_name, strerror(errno));
    }

    if (getuid() == 0 && target_uid != 0) {
        if (setgid(target_uid) != 0 || setuid(target_uid) != 0) {
            perror("setuid/setgid bedsim");
            return 1;
        }
    }

    if (pulse_attach(dpp, 0, SL_PULSE_TICK, on_tick, NULL) < 0) {
        perror("pulse_attach");
        return 1;
    }
    int tick_coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    if (tick_coid < 0) {
        perror("message_connect");
        return 1;
    }

    if (playlist_path) {
        if (load_playlist_file(playlist_path) != 0) return 1;
        if (load_record(g_playlist_paths[0], -1.0f) != 0) return 1;
    } else if (slr_path) {
        if (load_record(slr_path, start_sec) != 0) return 1;
    }

    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, tick_coid, 50, SL_PULSE_TICK, 0);
    timer_t tick_timer;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tick_timer) != 0) {
        perror("timer_create");
        return 1;
    }
    struct itimerspec its;
    its.it_value.tv_sec = 0;
    its.it_value.tv_nsec = TICK_MS * 1000000L;
    its.it_interval.tv_sec = 0;
    its.it_interval.tv_nsec = TICK_MS * 1000000L;
    if (timer_settime(tick_timer, 0, &its, NULL) != 0) {
        perror("timer_settime");
        return 1;
    }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp) {
        perror("dispatch_context_alloc");
        return 1;
    }
    printf("[bedsim:%s] running on %s shm=%s uid=%u\n",
           g_dev_name, g_dev_path, g_shm_path, (unsigned)getuid());
    fflush(stdout);

    for (;;) {
        ctp = dispatch_block(ctp);
        if (!ctp) {
            if (errno == EINTR) continue;
            perror("dispatch_block");
            break;
        }
        dispatch_handler(ctp);
    }
    return 0;
}
