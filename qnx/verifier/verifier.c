#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>

#include "../../core/sl_core.h"
#include "../../core/sl_params.h"
#include "../include/sl_proto.h"
#include "../include/sl_ring.h"

/* Static buffers: zero malloc after startup */
static float   g_ch_bufs[SL_MAX_CHANS][SL_WIN_SAMPLES];
static uint8_t g_scratch[SL_SCRATCH_BYTES];

static volatile sig_atomic_t g_hang_requested = 0;
static int                   g_fault_hooks = 0;
static int                   g_inject_delay_ms = 0;

static void on_sigusr1(int sig) {
    (void)sig;
    g_hang_requested = 1;
}

static void on_sigusr2(int sig) {
    (void)sig;
    g_inject_delay_ms = 320;
}

static void on_sighup(int sig) {
    (void)sig;
    g_inject_delay_ms = 150;
}

typedef struct {
    const char *shm_path;
    const char *dev_path;
    const sl_wave_ring_t *ring;
} ring_handle_t;

static void try_map_ring(ring_handle_t *h) {
    if (h->ring) return;
    int fd = shm_open(h->shm_path, O_RDONLY, 0);
    if (fd < 0) return;
    void *p = mmap(NULL, sizeof(sl_wave_ring_t), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p != MAP_FAILED) {
        h->ring = (const sl_wave_ring_t *)p;
    }
}

static void unmap_ring(ring_handle_t *h) {
    if (h->ring) {
        munmap((void *)h->ring, sizeof(sl_wave_ring_t));
        h->ring = NULL;
    }
}

static uint64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int read_device_channels(ring_handle_t *h, uint64_t end_idx,
                                uint64_t ecg_write_idx, int require_live,
                                sl_chan_t *out_ch, int *io_nch) {
    /* Map strictly via /dev/shmem (read-only); never open bedsim resmgr paths */
    try_map_ring(h);
    if (!h->ring) return -1;

    float   tmp_bufs[SL_MAX_CHANS][SL_WIN_SAMPLES];
    uint32_t nchan = 0;
    uint8_t  kinds[SL_MAX_CHANS];
    uint64_t w_idx = 0;
    uint32_t gen = 0;
    uint64_t hb_ns = 0;

    if (require_live) {
        uint64_t pre_hb = h->ring->heartbeat_ns;
        uint64_t pre_now = mono_ns();
        if (pre_hb == 0 || (pre_now > pre_hb && (pre_now - pre_hb) > 400000000ULL)) {
            unmap_ring(h);
            return -1;
        }
    }

    int rc = sl_wave_read_phys(h->ring, end_idx, SL_WIN_SAMPLES, tmp_bufs,
                               &nchan, kinds, &w_idx, &gen, &hb_ns);
    if (rc != 0 && end_idx != UINT64_MAX && h->ring->nchan > 0) {
        uint64_t cur_w = h->ring->write_idx;
        if (cur_w < end_idx && (end_idx - cur_w) <= 50u) {
            usleep(45000);
            rc = sl_wave_read_phys(h->ring, end_idx, SL_WIN_SAMPLES, tmp_bufs,
                                   &nchan, kinds, &w_idx, &gen, &hb_ns);
            if (rc != 0) {
                cur_w = h->ring->write_idx;
                if (cur_w < end_idx && (end_idx - cur_w) <= 50u) {
                    rc = sl_wave_read_phys(h->ring, UINT64_MAX, SL_WIN_SAMPLES, tmp_bufs,
                                           &nchan, kinds, &w_idx, &gen, &hb_ns);
                }
            }
        }
    }
    if (rc != 0) {
        return -1;
    }

    /* Reject stale/dead bedsim ring if heartbeat stopped > 400 ms or write_idx diverged */
    uint64_t now = mono_ns();
    if (require_live) {
        if (hb_ns == 0 || (now > hb_ns && (now - hb_ns) > 400000000ULL)) {
            unmap_ring(h);
            return -1;
        }
        if (ecg_write_idx > 0 &&
            (w_idx + 10u * SL_FS < ecg_write_idx || ecg_write_idx + 10u * SL_FS < w_idx)) {
            return -1;
        }
    }

    for (uint32_t c = 0; c < nchan && *io_nch < SL_MAX_CHANS; c++) {
        int dst = (*io_nch)++;
        memcpy(g_ch_bufs[dst], tmp_bufs[c], sizeof(float) * SL_WIN_SAMPLES);
        out_ch[dst].x    = g_ch_bufs[dst];
        out_ch[dst].n    = SL_WIN_SAMPLES;
        out_ch[dst].kind = (int)kinds[c];
    }
    return 0;
}

int main(int argc, char **argv) {
    uid_t target_uid = SL_UID_VERIFIER;
    const char *ann_name = SL_ANN_NAME;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--fault-hooks") == 0) {
            g_fault_hooks = 1;
        } else if (strcmp(argv[i], "--uid") == 0 && i + 1 < argc) {
            target_uid = (uid_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--ann-name") == 0 && i + 1 < argc) {
            ann_name = argv[++i];
        } else if (strcmp(argv[i], "--delay-ms") == 0 && i + 1 < argc) {
            g_inject_delay_ms = atoi(argv[++i]);
        }
    }

    const char *env_delay = getenv("SL_INJECT_DELAY_MS");
    if (env_delay && atoi(env_delay) > 0) {
        g_inject_delay_ms = atoi(env_delay);
    }

    if (g_fault_hooks) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_sigusr1;
        sigaction(SIGUSR1, &sa, NULL);
        sa.sa_handler = on_sigusr2;
        sigaction(SIGUSR2, &sa, NULL);
        sa.sa_handler = on_sighup;
        sigaction(SIGHUP, &sa, NULL);
    }

    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 40;
    if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0) {
        fprintf(stderr, "[ver] warning: sched_setscheduler(40): %s\n", strerror(errno));
    }

    if (getuid() == 0 && target_uid != 0) {
        if (setgid(target_uid) != 0 || setuid(target_uid) != 0) {
            perror("setuid/setgid verifier");
            return 1;
        }
    }

    int chid = ChannelCreate(0);
    if (chid < 0) {
        perror("ChannelCreate");
        return 1;
    }

    int ann_coid = -1;
    for (int tries = 0; tries < 50; tries++) {
        ann_coid = name_open(ann_name, 0);
        if (ann_coid >= 0) break;
        usleep(100000);
    }
    if (ann_coid < 0) {
        perror("name_open " SL_ANN_NAME);
        return 1;
    }

    sl_hello_msg_t hello;
    memset(&hello, 0, sizeof(hello));
    hello.type = SL_MSG_HELLO;
    hello.pid  = (int32_t)getpid();
    hello.chid = (int32_t)chid;
    if (MsgSend(ann_coid, &hello, sizeof(hello), NULL, 0) != 0) {
        perror("MsgSend HELLO");
        return 1;
    }

    ring_handle_t devs[3] = {
        { SL_SHM_ECG, SL_DEV_ECG, NULL },
        { SL_SHM_PPG, SL_DEV_PPG, NULL },
        { SL_SHM_ABP, SL_DEV_ABP, NULL }
    };
    sl_params_t params = sl_default_params();
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    if (cps == 0) cps = 1000000000ULL;

    printf("[ver] ready pid=%d chid=%d uid=%u fault_hooks=%d\n",
           (int)getpid(), chid, (unsigned)getuid(), g_fault_hooks);
    fflush(stdout);

    struct _pulse pulse;
    for (;;) {
        if (g_fault_hooks && g_hang_requested) {
            for (;;) { /* simulated hang for F2 */ }
        }

        int r = MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL);
        if (r < 0) {
            if (errno == EINTR) continue;
            perror("MsgReceivePulse");
            break;
        }

        if (g_fault_hooks && g_hang_requested) {
            for (;;) { /* simulated hang for F2 */ }
        }

        if (pulse.code != SL_PULSE_ALARM && pulse.code != SL_PULSE_RECHECK) {
            continue;
        }

        uint32_t alarm_id = (uint32_t)pulse.value.sival_int;
        int is_recheck = (pulse.code == SL_PULSE_RECHECK);

        try_map_ring(&devs[0]);
        sl_alarm_desc_t desc;
        memset(&desc, 0, sizeof(desc));
        if (!devs[0].ring || sl_wave_read_alarm(devs[0].ring, &desc, NULL) != 0 ||
            !desc.valid || desc.alarm_id != alarm_id) {
            /* Cannot verify alarm metadata -> fail loud */
            sl_verdict_msg_t v;
            memset(&v, 0, sizeof(v));
            v.type     = SL_MSG_VERDICT;
            v.verdict  = SL_CONFIRMED;
            v.reason   = SL_R_BAD_ARGS;
            v.alarm_id = alarm_id;
            MsgSend(ann_coid, &v, sizeof(v), NULL, 0);
            continue;
        }

        uint64_t end_idx = is_recheck ? UINT64_MAX : (uint64_t)desc.onset_sample;
        uint64_t ecg_w   = devs[0].ring->write_idx;

        sl_chan_t ch[SL_MAX_CHANS];
        int nch = 0;
        read_device_channels(&devs[0], end_idx, ecg_w, 0, ch, &nch);
        read_device_channels(&devs[1], end_idx, ecg_w, 1, ch, &nch);
        read_device_channels(&devs[2], end_idx, ecg_w, 1, ch, &nch);

        sl_result_t res;
        uint64_t c0 = ClockCycles();
        if (nch > 0) {
            sl_verify((sl_alarm_t)desc.alarm_type, ch, nch,
                      &params, g_scratch, sizeof(g_scratch), &res);
        } else {
            memset(&res, 0, sizeof(res));
            res.verdict     = SL_CONFIRMED;
            res.reason      = SL_R_NO_EVIDENCE;
            res.evidence_ch = -1;
        }
        uint64_t c1 = ClockCycles();
        uint32_t compute_us = (uint32_t)(((c1 - c0) * 1000000ULL) / cps);

        if (g_fault_hooks && g_inject_delay_ms > 0) {
            usleep((useconds_t)g_inject_delay_ms * 1000u);
            g_inject_delay_ms = 0; /* one-shot delay injection */
        }

        sl_verdict_msg_t v;
        memset(&v, 0, sizeof(v));
        v.type            = SL_MSG_VERDICT;
        v.verdict         = (uint8_t)res.verdict;
        v.reason          = (uint8_t)res.reason;
        v.alarm_id        = alarm_id;
        v.evidence_ch     = (int16_t)res.evidence_ch;
        v.evidence_hr_x10 = (res.evidence_hr > 0.0f)
                          ? (uint16_t)(res.evidence_hr * 10.0f + 0.5f)
                          : 0u;
        v.compute_us      = compute_us;

        if (MsgSend(ann_coid, &v, sizeof(v), NULL, 0) != 0) {
            perror("MsgSend VERDICT");
            break;
        }
    }

    name_close(ann_coid);
    return 0;
}
