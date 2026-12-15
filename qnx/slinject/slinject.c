#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../../core/sl_core.h"
#include "../include/sl_proto.h"
#include "../include/sl_ring.h"

static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s <ecg|ppg|abp> <status | lead-off SEC | noise SEC | flatline SEC | load PATH [START_SEC]>\n"
            "       %s events\n",
            prog, prog);
}

static int dump_events(void) {
    int fd = shm_open(SL_SHM_EVENTS, O_RDONLY, 0);
    if (fd < 0) {
        fprintf(stderr, "shm_open %s: %s\n", SL_SHM_EVENTS, strerror(errno));
        return 1;
    }
    const sl_event_ring_t *r = (const sl_event_ring_t *)mmap(
        NULL, sizeof(sl_event_ring_t), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (r == MAP_FAILED) {
        perror("mmap /sl_events");
        return 1;
    }

    sl_event_ring_t snap;
    for (int i = 0; i < 16; i++) {
        uint_fast64_t s1 = atomic_load_explicit(&r->seq, memory_order_acquire);
        if ((s1 & 1u) != 0u) continue;
        memcpy(&snap, r, sizeof(snap));
        atomic_thread_fence(memory_order_acquire);
        uint_fast64_t s2 = atomic_load_explicit(&r->seq, memory_order_acquire);
        if (s1 == s2) break;
    }
    munmap((void *)r, sizeof(sl_event_ring_t));

    printf("alarms=%llu loud=%llu quiet=%llu late=%llu disc=%llu restarts=%llu max_us=%u up=%u\n",
           (unsigned long long)snap.alarms,
           (unsigned long long)snap.loud,
           (unsigned long long)snap.quiet,
           (unsigned long long)snap.late_verdicts,
           (unsigned long long)snap.verifier_disconnects,
           (unsigned long long)snap.verifier_restarts,
           snap.max_verdict_us,
           snap.verifier_up);

    uint64_t n = snap.write_idx;
    uint64_t start = (n > 16u) ? (n - 16u) : 0u;
    for (uint64_t i = start; i < n; i++) {
        const sl_event_t *e = &snap.events[i & (SL_EVENT_CAP - 1u)];
        printf("ev seq=%llu id=%u state=%u reason=%s hr=%.1f compute_us=%u\n",
               (unsigned long long)e->seq_no,
               e->alarm_id,
               (unsigned)e->state,
               sl_reason_code_str(e->reason),
               (double)e->evidence_hr_x10 / 10.0,
               e->compute_us);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "events") == 0) {
        return dump_events();
    }
    if (argc < 3) {
        usage(argv[0]);
        return 1;
    }

    const char *dev = argv[1];
    const char *cmd = argv[2];
    const char *path = NULL;

    if (strcmp(dev, "ecg") == 0) path = SL_DEV_ECG;
    else if (strcmp(dev, "ppg") == 0) path = SL_DEV_PPG;
    else if (strcmp(dev, "abp") == 0) path = SL_DEV_ABP;
    else {
        usage(argv[0]);
        return 1;
    }

    int fd = open(path, (strcmp(cmd, "status") == 0) ? O_RDONLY : O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "open %s: %s\n", path, strerror(errno));
        return 1;
    }

    if (strcmp(cmd, "status") == 0) {
        char buf[256];
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        if (n < 0) {
            perror("read");
            close(fd);
            return 1;
        }
        buf[n] = '\0';
        printf("%s", buf);
    } else if (strcmp(cmd, "lead-off") == 0 ||
               strcmp(cmd, "noise") == 0 ||
               strcmp(cmd, "flatline") == 0) {
        if (argc < 4) {
            usage(argv[0]);
            close(fd);
            return 1;
        }
        float sec = strtof(argv[3], NULL);
        int dcmd = (strcmp(cmd, "lead-off") == 0) ? SL_DCMD_LEAD_OFF
                 : (strcmp(cmd, "noise") == 0 ? SL_DCMD_NOISE : SL_DCMD_FLATLINE);
        int rc = devctl(fd, dcmd, &sec, sizeof(sec), NULL);
        if (rc != EOK) {
            fprintf(stderr, "devctl %s: %s\n", cmd, strerror(rc));
            close(fd);
            return 1;
        }
        printf("injected %s for %.1f s on %s\n", cmd, (double)sec, dev);
    } else if (strcmp(cmd, "load") == 0) {
        if (argc < 4) {
            usage(argv[0]);
            close(fd);
            return 1;
        }
        sl_load_req_t req;
        memset(&req, 0, sizeof(req));
        snprintf(req.path, sizeof(req.path), "%s", argv[3]);
        req.start_sec = (argc >= 5) ? strtof(argv[4], NULL) : -1.0f;
        int rc = devctl(fd, SL_DCMD_LOAD, &req, sizeof(req), NULL);
        if (rc != EOK) {
            fprintf(stderr, "devctl load: %s\n", strerror(rc));
            close(fd);
            return 1;
        }
        printf("loaded %s on %s (start_sec=%.1f)\n", req.path, dev, (double)req.start_sec);
    } else {
        usage(argv[0]);
        close(fd);
        return 1;
    }

    close(fd);
    return 0;
}
