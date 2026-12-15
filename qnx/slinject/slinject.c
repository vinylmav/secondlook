#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../include/sl_proto.h"

static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s <ecg|ppg|abp> <status | lead-off SEC | noise SEC | flatline SEC | load PATH [START_SEC]>\n",
            prog);
}

int main(int argc, char **argv) {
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
