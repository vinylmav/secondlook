#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../include/sl_proto.h"

/* Minimal SLM placeholder for P4; replaced with HTTP+SSE server in P5. */
int main(int argc, char **argv) {
    uid_t uid = SL_UID_WARDVIEW;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--uid") == 0 && i + 1 < argc) {
            uid = (uid_t)strtoul(argv[++i], NULL, 10);
        }
    }
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 10;
    sched_setscheduler(0, SCHED_FIFO, &sp);

    if (getuid() == 0 && uid != 0) {
        if (setgid(uid) != 0 || setuid(uid) != 0) {
            perror("setuid wardview");
            return 1;
        }
    }
    for (;;) {
        pause();
    }
    return 0;
}
