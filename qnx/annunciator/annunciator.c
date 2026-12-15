#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../../core/sl_core.h"
#include "../include/sl_proto.h"
#include "../include/sl_ring.h"

#define SL_MAX_SLOTS 8
#define SL_HOLD_NS   250000000LL
#define SL_RECHECK_S 10
#define SL_MAX_QUIET_NS 29500000000ULL

typedef struct {
    int      state;          /* 0 = free, else SL_STATE_* */
    uint32_t gen;
    uint32_t alarm_id;
    uint16_t alarm_type;
    uint8_t  recheck_pending;
    uint64_t onset_ns;
    uint64_t quiet_start_ns;
    uint64_t last_seq_ns;
    timer_t  timer;
    int      timer_code;     /* current armed pulse code */
} sl_slot_t;

static sl_slot_t        g_slots[SL_MAX_SLOTS];
static sl_event_ring_t *g_ev_ring = NULL;
static int              g_self_coid = -1;
static int              g_verifier_up = 0;
static int              g_verifier_scoid = -1;
static int              g_verifier_coid = -1;
static uint32_t         g_bedsim_uid = SL_UID_BEDSIM;
static uint32_t         g_verifier_uid = SL_UID_VERIFIER;
static int              g_had_verifier = 0;

static uint64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void disarm_slot_timer(sl_slot_t *s) {
    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    timer_settime(s->timer, 0, &its, NULL);
    s->timer_code = 0;
    s->gen = (s->gen + 1u) & 0xFFFFFFu;
}

static void arm_slot_timer(sl_slot_t *s, int idx, int pulse_code, time_t sec, long nsec) {
    disarm_slot_timer(s);
    s->gen = (s->gen + 1u) & 0xFFFFFFu;
    s->timer_code = pulse_code;
    struct sigevent ev;
    int tag = (idx << 24) | (int)(s->gen & 0xFFFFFFu);
    SIGEV_PULSE_INIT(&ev, g_self_coid, 60, pulse_code, tag);
    timer_delete(s->timer);
    if (timer_create(CLOCK_MONOTONIC, &ev, &s->timer) == 0) {
        struct itimerspec its;
        memset(&its, 0, sizeof(its));
        its.it_value.tv_sec = sec;
        its.it_value.tv_nsec = nsec;
        timer_settime(s->timer, 0, &its, NULL);
    }
}

static void push_event(const sl_slot_t *s, uint8_t state, uint8_t verdict,
                       uint8_t reason, int16_t ev_ch, uint16_t hr_x10,
                       uint32_t compute_us) {
    if (!g_ev_ring) return;
    sl_result_t res;
    memset(&res, 0, sizeof(res));
    res.verdict = (verdict == SL_SUSPECT) ? SL_SUSPECT : SL_CONFIRMED;
    res.reason = reason;
    res.evidence_ch = ev_ch;
    res.evidence_hr = (float)hr_x10 / 10.0f;

    char msg[128];
    sl_format_reason(&res, SL_CH_OTHER, msg, sizeof(msg));

    sl_event_begin_write(g_ev_ring);
    uint64_t idx = g_ev_ring->write_idx;
    sl_event_t *ev = &g_ev_ring->events[idx & (SL_EVENT_CAP - 1u)];
    memset(ev, 0, sizeof(*ev));
    ev->seq_no          = idx + 1u;
    ev->timestamp_ns    = mono_ns();
    ev->alarm_id        = s->alarm_id;
    ev->alarm_type      = s->alarm_type;
    ev->state           = state;
    ev->verdict         = verdict;
    ev->reason          = reason;
    ev->evidence_ch     = (int8_t)ev_ch;
    ev->evidence_hr_x10 = hr_x10;
    ev->compute_us      = compute_us;
    snprintf(ev->text, sizeof(ev->text), "%s", msg);

    g_ev_ring->write_idx = idx + 1u;
    g_ev_ring->verifier_up = (uint32_t)g_verifier_up;
    if (state == SL_STATE_LOUD) {
        g_ev_ring->loud++;
    } else if (state == SL_STATE_QUIET) {
        g_ev_ring->quiet++;
    }
    sl_event_end_write(g_ev_ring);

    const char *color = (state == SL_STATE_LOUD) ? "\033[1;31mLOUD \033[0m"
                      : (state == SL_STATE_QUIET ? "\033[1;33mQUIET\033[0m"
                                                 : "\033[0;36mHOLD \033[0m");
    printf("[ann] %s id=%u %-24s reason=%s ev_ch=%d hr=%.1f compute=%uus\n",
           color, s->alarm_id, sl_alarm_name((sl_alarm_t)s->alarm_type),
           sl_reason_code_str(reason), ev_ch, (double)hr_x10 / 10.0, compute_us);
    fflush(stdout);
}

static void slot_go_loud(sl_slot_t *s, uint8_t reason, int16_t ev_ch,
                         uint16_t hr_x10, uint32_t compute_us) {
    disarm_slot_timer(s);
    s->state = SL_STATE_LOUD;
    s->recheck_pending = 0;
    push_event(s, SL_STATE_LOUD, SL_CONFIRMED, reason, ev_ch, hr_x10, compute_us);
}

static void slot_go_quiet(sl_slot_t *s, int idx, uint8_t reason, int16_t ev_ch,
                          uint16_t hr_x10, uint32_t compute_us) {
    s->state = SL_STATE_QUIET;
    s->recheck_pending = 0;
    s->quiet_start_ns = mono_ns();
    arm_slot_timer(s, idx, SL_PULSE_ESCALATE, SL_RECHECK_S, 0);
    push_event(s, SL_STATE_QUIET, SL_SUSPECT, reason, ev_ch, hr_x10, compute_us);
}

static int find_slot_by_id(uint32_t alarm_id) {
    for (int i = 0; i < SL_MAX_SLOTS; i++) {
        if (g_slots[i].state != 0 && g_slots[i].alarm_id == alarm_id) {
            return i;
        }
    }
    return -1;
}

static int alloc_slot(void) {
    for (int i = 0; i < SL_MAX_SLOTS; i++) {
        if (g_slots[i].state == 0) return i;
    }
    int oldest_loud = -1;
    for (int i = 0; i < SL_MAX_SLOTS; i++) {
        if (g_slots[i].state == SL_STATE_LOUD) {
            if (oldest_loud < 0 || g_slots[i].last_seq_ns < g_slots[oldest_loud].last_seq_ns) {
                oldest_loud = i;
            }
        }
    }
    return oldest_loud;
}

static void drop_verifier(void) {
    if (g_verifier_coid >= 0) {
        ConnectDetach(g_verifier_coid);
        g_verifier_coid = -1;
    }
    g_verifier_scoid = -1;
    if (g_verifier_up) {
        g_verifier_up = 0;
        if (g_ev_ring) {
            sl_event_begin_write(g_ev_ring);
            g_ev_ring->verifier_disconnects++;
            g_ev_ring->verifier_up = 0;
            sl_event_end_write(g_ev_ring);
        }
        printf("[ann] \033[1;31mVERIFIER DOWN\033[0m — forcing active slots LOUD\n");
        fflush(stdout);
    }
    for (int i = 0; i < SL_MAX_SLOTS; i++) {
        if (g_slots[i].state == SL_STATE_HOLDING || g_slots[i].state == SL_STATE_QUIET) {
            slot_go_loud(&g_slots[i], SL_R_VERIFIER_DOWN, -1, 0, 0);
        }
    }
}

static int init_event_shm(void) {
    shm_unlink(SL_SHM_EVENTS);
    int fd = shm_open(SL_SHM_EVENTS, O_CREAT | O_RDWR, 0644);
    if (fd < 0) {
        perror("shm_open /sl_events");
        return -1;
    }
    if (ftruncate(fd, (off_t)sizeof(sl_event_ring_t)) != 0) {
        perror("ftruncate /sl_events");
        close(fd);
        return -1;
    }
    fchmod(fd, 0644);
    void *p = mmap(NULL, sizeof(sl_event_ring_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        perror("mmap /sl_events");
        return -1;
    }
    memset(p, 0, sizeof(sl_event_ring_t));
    g_ev_ring = (sl_event_ring_t *)p;
    g_ev_ring->magic   = SL_EVENT_MAGIC;
    g_ev_ring->version = 1u;
    g_ev_ring->cap     = SL_EVENT_CAP;
    return 0;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--bedsim-uid") == 0 && i + 1 < argc) {
            g_bedsim_uid = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--verifier-uid") == 0 && i + 1 < argc) {
            g_verifier_uid = (uint32_t)strtoul(argv[++i], NULL, 10);
        }
    }

    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 60;
    if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0) {
        fprintf(stderr, "[ann] warning: sched_setscheduler(FIFO,60): %s\n", strerror(errno));
    }

    if (init_event_shm() != 0) {
        return 1;
    }

    name_attach_t *attach = name_attach(NULL, SL_ANN_NAME, 0);
    if (!attach) {
        perror("name_attach " SL_ANN_NAME);
        return 1;
    }
    g_self_coid = ConnectAttach(0, 0, attach->chid, _NTO_SIDE_CHANNEL, 0);
    if (g_self_coid < 0) {
        perror("ConnectAttach self");
        return 1;
    }

    for (int i = 0; i < SL_MAX_SLOTS; i++) {
        struct sigevent ev;
        SIGEV_PULSE_INIT(&ev, g_self_coid, 60, SL_PULSE_HOLD_EXPIRED, (i << 24));
        timer_create(CLOCK_MONOTONIC, &ev, &g_slots[i].timer);
    }

    printf("[ann] ready on %s (bedsim_uid=%u verifier_uid=%u)\n",
           SL_ANN_NAME, g_bedsim_uid, g_verifier_uid);
    fflush(stdout);

    union {
        struct _pulse    pulse;
        uint16_t         type;
        sl_alarm_msg_t   alarm;
        sl_verdict_msg_t verdict;
        sl_hello_msg_t   hello;
        uint8_t          raw[128];
    } msg;
    struct _msg_info info;

    for (;;) {
        int rcvid = MsgReceive(attach->chid, &msg, sizeof(msg), &info);
        if (rcvid < 0) {
            if (errno == EINTR) continue;
            perror("MsgReceive");
            break;
        }

        if (rcvid == 0) {
            int code = msg.pulse.code;
            if (code == _PULSE_CODE_DISCONNECT) {
                int scoid = msg.pulse.scoid;
                if (g_verifier_up && scoid == g_verifier_scoid) {
                    drop_verifier();
                }
                ConnectDetach(scoid);
                continue;
            }
            if (code == SL_PULSE_HOLD_EXPIRED || code == SL_PULSE_ESCALATE) {
                int val = msg.pulse.value.sival_int;
                int idx = (val >> 24) & 0x7;
                uint32_t gen = (uint32_t)val & 0xFFFFFFu;
                sl_slot_t *s = &g_slots[idx];
                if (s->state == 0 || s->gen != gen) continue;

                if (code == SL_PULSE_HOLD_EXPIRED && s->state == SL_STATE_HOLDING) {
                    slot_go_loud(s, SL_R_NO_VERDICT_IN_TIME, -1, 0, 0);
                } else if (code == SL_PULSE_ESCALATE && s->state == SL_STATE_QUIET) {
                    uint64_t elapsed = mono_ns() - s->quiet_start_ns;
                    if (s->recheck_pending) {
                        slot_go_loud(s, SL_R_NO_VERDICT_IN_TIME, -1, 0, 0);
                    } else if (elapsed >= SL_MAX_QUIET_NS) {
                        slot_go_loud(s, SL_R_MAX_QUIET_REACHED, -1, 0, 0);
                    } else if (!g_verifier_up || g_verifier_coid < 0) {
                        slot_go_loud(s, SL_R_VERIFIER_DOWN, -1, 0, 0);
                    } else {
                        s->recheck_pending = 1;
                        arm_slot_timer(s, idx, SL_PULSE_ESCALATE, SL_RECHECK_S, 0);
                        if (MsgSendPulse(g_verifier_coid, 60, SL_PULSE_RECHECK,
                                         (int)s->alarm_id) != 0) {
                            drop_verifier();
                        }
                    }
                }
            }
            continue;
        }

        /* Resource-manager / name_open() system messages */
        if (msg.type <= _IO_MAX) {
            if (msg.type == _IO_CONNECT || msg.type == _IO_CLOSE) {
                MsgReply(rcvid, EOK, NULL, 0);
            } else {
                MsgError(rcvid, ENOSYS);
            }
            continue;
        }

        struct _client_info cinfo;
        if (ConnectClientInfo(info.scoid, &cinfo, 0) != 0) {
            MsgError(rcvid, EPERM);
            continue;
        }

        if (msg.type == SL_MSG_HELLO) {
            if ((uint32_t)cinfo.cred.euid != g_verifier_uid) {
                MsgError(rcvid, EPERM);
                continue;
            }
            sl_hello_msg_t h = msg.hello;
            MsgReply(rcvid, EOK, NULL, 0);

            if (g_verifier_up) {
                drop_verifier();
            }
            int coid = ConnectAttach(0, h.pid, h.chid, _NTO_SIDE_CHANNEL, 0);
            if (coid >= 0) {
                g_verifier_coid  = coid;
                g_verifier_scoid = info.scoid;
                g_verifier_up    = 1;
                sl_event_begin_write(g_ev_ring);
                g_ev_ring->verifier_up = 1u;
                if (g_had_verifier) g_ev_ring->verifier_restarts++;
                g_had_verifier = 1;
                sl_event_end_write(g_ev_ring);
                printf("[ann] \033[1;32mVERIFIER UP\033[0m pid=%d chid=%d scoid=%d\n",
                       h.pid, h.chid, info.scoid);
                fflush(stdout);
            }
        } else if (msg.type == SL_MSG_ALARM) {
            if ((uint32_t)cinfo.cred.euid != g_bedsim_uid) {
                MsgError(rcvid, EPERM);
                continue;
            }
            sl_alarm_msg_t a = msg.alarm;
            MsgReply(rcvid, EOK, NULL, 0);

            sl_event_begin_write(g_ev_ring);
            g_ev_ring->alarms++;
            sl_event_end_write(g_ev_ring);

            int idx = alloc_slot();
            if (idx < 0) {
                sl_slot_t tmp;
                memset(&tmp, 0, sizeof(tmp));
                tmp.alarm_id = a.alarm_id;
                tmp.alarm_type = a.alarm_type;
                slot_go_loud(&tmp, SL_R_NO_VERDICT_IN_TIME, -1, 0, 0);
                continue;
            }

            sl_slot_t *s = &g_slots[idx];
            disarm_slot_timer(s);
            s->alarm_id        = a.alarm_id;
            s->alarm_type      = a.alarm_type;
            s->onset_ns        = a.onset_ns;
            s->last_seq_ns     = mono_ns();
            s->recheck_pending = 0;

            if (!g_verifier_up || g_verifier_coid < 0) {
                slot_go_loud(s, SL_R_VERIFIER_DOWN, -1, 0, 0);
            } else {
                s->state = SL_STATE_HOLDING;
                arm_slot_timer(s, idx, SL_PULSE_HOLD_EXPIRED, 0, SL_HOLD_NS);
                if (MsgSendPulse(g_verifier_coid, 60, SL_PULSE_ALARM, (int)a.alarm_id) != 0) {
                    fprintf(stderr, "[ann] MsgSendPulse(ALARM) failed: %s\n", strerror(errno));
                    drop_verifier();
                }
            }
        } else if (msg.type == SL_MSG_VERDICT) {
            if (!g_verifier_up || info.scoid != g_verifier_scoid) {
                MsgError(rcvid, EPERM);
                continue;
            }
            sl_verdict_msg_t v = msg.verdict;
            MsgReply(rcvid, EOK, NULL, 0);

            sl_event_begin_write(g_ev_ring);
            if (v.compute_us > g_ev_ring->max_verdict_us) {
                g_ev_ring->max_verdict_us = v.compute_us;
            }
            sl_event_end_write(g_ev_ring);

            int idx = find_slot_by_id(v.alarm_id);
            if (idx < 0) {
                sl_event_begin_write(g_ev_ring);
                g_ev_ring->late_verdicts++;
                sl_event_end_write(g_ev_ring);
                continue;
            }
            sl_slot_t *s = &g_slots[idx];
            if (s->state == SL_STATE_HOLDING) {
                if (v.verdict == SL_SUSPECT) {
                    slot_go_quiet(s, idx, v.reason, v.evidence_ch, v.evidence_hr_x10, v.compute_us);
                } else {
                    slot_go_loud(s, v.reason, v.evidence_ch, v.evidence_hr_x10, v.compute_us);
                }
            } else if (s->state == SL_STATE_QUIET && s->recheck_pending) {
                s->recheck_pending = 0;
                if (v.verdict == SL_SUSPECT) {
                    push_event(s, SL_STATE_QUIET, SL_SUSPECT, v.reason,
                               v.evidence_ch, v.evidence_hr_x10, v.compute_us);
                } else {
                    slot_go_loud(s, v.reason, v.evidence_ch, v.evidence_hr_x10, v.compute_us);
                }
            } else {
                sl_event_begin_write(g_ev_ring);
                g_ev_ring->late_verdicts++;
                sl_event_end_write(g_ev_ring);
            }
        } else {
            MsgError(rcvid, ENOSYS);
        }
    }

    name_detach(attach, 0);
    return 0;
}
