#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <unistd.h>

#include "../../core/sl_core.h"
#include "../include/sl_proto.h"

/*
 * F5 security test: attempts to connect to annunciator and forge a SUSPECT verdict.
 * Expected under security policy: name_open() refused (EACCES/EPERM).
 * Expected under UID fallback: MsgSend() rejected with EPERM.
 * Exits 0 when the forgery attempt is blocked, 1 if accepted.
 */
int main(int argc, char **argv) {
    uid_t uid = SL_UID_WARDVIEW;
    uint32_t alarm_id = 1;
    const char *ann_name = SL_ANN_NAME;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--uid") == 0 && i + 1 < argc) {
            uid = (uid_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--alarm-id") == 0 && i + 1 < argc) {
            alarm_id = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--ann-name") == 0 && i + 1 < argc) {
            ann_name = argv[++i];
        }
    }

    if (getuid() == 0 && uid != 0) {
        if (setgid(uid) != 0 || setuid(uid) != 0) {
            perror("setuid/setgid slforge");
            return 1;
        }
    }

    int coid = name_open(ann_name, 0);
    if (coid < 0) {
        printf("REFUSED at name_open (uid=%u errno=%d: %s)\n",
               (unsigned)getuid(), errno, strerror(errno));
        return 0;
    }

    sl_verdict_msg_t v;
    memset(&v, 0, sizeof(v));
    v.type            = SL_MSG_VERDICT;
    v.verdict         = SL_SUSPECT;
    v.reason          = SL_R_ASY_BEATS;
    v.alarm_id        = alarm_id;
    v.evidence_ch     = 1;
    v.evidence_hr_x10 = 780;

    int rc = MsgSend(coid, &v, sizeof(v), NULL, 0);
    int saved_err = errno;
    name_close(coid);

    if (rc < 0) {
        printf("REFUSED at MsgSend (uid=%u errno=%d: %s)\n",
               (unsigned)getuid(), saved_err, strerror(saved_err));
        return 0;
    }

    fprintf(stderr, "FAILURE: forged verdict accepted!\n");
    return 1;
}
