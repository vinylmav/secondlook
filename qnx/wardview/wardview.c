#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../../core/sl_core.h"
#include "../../core/sl_params.h"
#include "../include/sl_proto.h"
#include "../include/sl_ring.h"

#define MAX_CLIENTS     16
#define REQ_BUF_SZ      2048
#define SSE_PERIOD_MS   100
#define DECIM_FACTOR    5     /* 250 Hz / 5 = 50 Hz (5 samples per 100 ms tick) */
#define CHUNK_SAMPLES   25    /* 100 ms at 250 Hz */
#define DECIM_POINTS    5     /* CHUNK_SAMPLES / DECIM_FACTOR */
#define WEB_MAX_BYTES   (512u * 1024u)

typedef struct {
    const char *shm_path;
    const sl_wave_ring_t *ring;
} wave_map_t;

typedef enum {
    C_FREE = 0,
    C_HTTP_READ,
    C_SSE
} client_mode_t;

typedef struct {
    int           fd;
    client_mode_t mode;
    char          req[REQ_BUF_SZ];
    size_t        req_len;
    uint64_t      last_ev_seq;
} client_t;

static wave_map_t g_waves[3] = {
    { SL_SHM_ECG, NULL },
    { SL_SHM_PPG, NULL },
    { SL_SHM_ABP, NULL }
};
static const sl_event_ring_t *g_ev_ring = NULL;

static char   *g_web_html = NULL;
static size_t  g_web_len = 0;

static float   g_sqi_buf[SL_WIN_SAMPLES];
static uint8_t g_scratch[SL_SCRATCH_BYTES];

static uint64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void try_map_wave(wave_map_t *w) {
    if (w->ring) {
        if (w->ring->magic == SL_WAVE_MAGIC) return;
        munmap((void *)w->ring, sizeof(sl_wave_ring_t));
        w->ring = NULL;
    }
    int fd = shm_open(w->shm_path, O_RDONLY, 0);
    if (fd < 0) return;
    void *p = mmap(NULL, sizeof(sl_wave_ring_t), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p != MAP_FAILED) {
        w->ring = (const sl_wave_ring_t *)p;
    }
}

static void try_map_events(void) {
    if (g_ev_ring) {
        if (g_ev_ring->magic == SL_EVENT_MAGIC) return;
        munmap((void *)g_ev_ring, sizeof(sl_event_ring_t));
        g_ev_ring = NULL;
    }
    int fd = shm_open(SL_SHM_EVENTS, O_RDONLY, 0);
    if (fd < 0) return;
    void *p = mmap(NULL, sizeof(sl_event_ring_t), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p != MAP_FAILED) {
        g_ev_ring = (const sl_event_ring_t *)p;
    }
}

static int send_all(int fd, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return -1;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static void json_append_escaped(char *dst, size_t cap, size_t *pos, const char *s) {
    if (*pos >= cap) return;
    for (const char *p = s; p && *p && *pos + 6 < cap; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch == '"' || ch == '\\') {
            dst[(*pos)++] = '\\';
            dst[(*pos)++] = (char)ch;
        } else if (ch == '\n') {
            dst[(*pos)++] = '\\';
            dst[(*pos)++] = 'n';
        } else if (ch == '\r') {
            dst[(*pos)++] = '\\';
            dst[(*pos)++] = 'r';
        } else if (ch == '\t') {
            dst[(*pos)++] = '\\';
            dst[(*pos)++] = 't';
        } else if (ch < 0x20) {
            dst[(*pos)++] = ' ';
        } else {
            dst[(*pos)++] = (char)ch;
        }
    }
    dst[*pos] = '\0';
}

static void append_fmt(char *dst, size_t cap, size_t *pos, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static void append_fmt(char *dst, size_t cap, size_t *pos, const char *fmt, ...) {
    if (*pos >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(dst + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if (n > 0) {
        size_t adv = (size_t)n;
        if (*pos + adv >= cap) *pos = cap - 1;
        else *pos += adv;
    }
}

typedef struct {
    const char *label;
    uint8_t     kind;
    const char *sqi_text;
    float       sqi_val;
    int         has_pts;
    float       pts[DECIM_POINTS];
    uint8_t     pt_valid[DECIM_POINTS];
} chan_snap_t;

static void sample_display_channel(const sl_wave_ring_t *r, uint32_t ring_ch,
                                   const char *fallback_label, uint8_t kind,
                                   uint64_t now_ns, chan_snap_t *out) {
    out->label = fallback_label;
    out->kind = kind;
    out->sqi_text = "Missing";
    out->sqi_val = 0.0f;
    out->has_pts = 0;
    memset(out->pts, 0, sizeof(out->pts));
    memset(out->pt_valid, 0, sizeof(out->pt_valid));

    if (!r || r->magic != SL_WAVE_MAGIC || r->cap != SL_RING_CAP) return;

    uint64_t hb = r->heartbeat_ns;
    if (hb == 0 || (now_ns > hb && (now_ns - hb) > 600000000ULL)) {
        return;
    }
    if (ring_ch >= r->nchan || ring_ch >= SL_MAX_CHANS) return;

    static char label_bufs[4][16];
    int lslot = (kind == SL_CH_ECG) ? (ring_ch & 1u) : (kind == SL_CH_PPG ? 2 : 3);
    char cname[9];
    memcpy(cname, r->chans[ring_ch].name, 8);
    cname[8] = '\0';
    if (cname[0] != '\0') {
        if (kind == SL_CH_ECG && strncmp(cname, "ECG", 3) != 0) {
            snprintf(label_bufs[lslot], sizeof(label_bufs[lslot]), "ECG %s", cname);
        } else {
            snprintf(label_bufs[lslot], sizeof(label_bufs[lslot]), "%s", cname);
        }
        out->label = label_bufs[lslot];
    }

    uint64_t w = r->write_idx;
    uint64_t smin = r->start_idx;
    float gain = r->chans[ring_ch].gain;
    float base = r->chans[ring_ch].base;
    if (gain <= 0.0f || w < CHUNK_SAMPLES || w - CHUNK_SAMPLES < smin) return;

    int missing_recent = 0;
    for (int k = 0; k < DECIM_POINTS; k++) {
        uint64_t s_idx = (w - CHUNK_SAMPLES) + (uint64_t)(k * DECIM_FACTOR);
        uint32_t slot = (uint32_t)(s_idx & (SL_RING_CAP - 1u));
        int16_t raw = r->samples[slot][ring_ch];
        if (raw == INT16_MIN) {
            out->pt_valid[k] = 0;
            missing_recent++;
        } else {
            out->pt_valid[k] = 1;
            out->pts[k] = ((float)raw - base) / gain;
        }
    }
    out->has_pts = 1;

    uint32_t ff = r->fault_flags;
    if ((ff & SL_FAULT_LEAD_OFF) || missing_recent >= 3) {
        out->sqi_text = "Missing";
        out->sqi_val = 0.0f;
        return;
    }
    if (ff & (SL_FAULT_NOISE | SL_FAULT_FLATLINE)) {
        out->sqi_text = "Poor";
        out->sqi_val = 0.25f;
        return;
    }

    if (w >= SL_WIN_SAMPLES && (w - SL_WIN_SAMPLES) >= smin) {
        uint64_t start = w - SL_WIN_SAMPLES;
        for (int i = 0; i < SL_WIN_SAMPLES; i++) {
            uint32_t slot = (uint32_t)((start + (uint64_t)i) & (SL_RING_CAP - 1u));
            int16_t raw = r->samples[slot][ring_ch];
            g_sqi_buf[i] = (raw == INT16_MIN) ? NAN : (((float)raw - base) / gain);
        }
        sl_chan_t ch = { g_sqi_buf, SL_WIN_SAMPLES, (int)kind };
        sl_params_t params = sl_default_params();
        sl_result_t res;
        sl_verify(SL_ASY, &ch, 1, &params, g_scratch, sizeof(g_scratch), &res);
        float q = res.sqi[0];
        out->sqi_val = q;
        out->sqi_text = (q >= params.sqi_good) ? "Good" : "Poor";
    } else {
        out->sqi_val = 1.0f;
        out->sqi_text = "Good";
    }
}

static const char *state_label(uint8_t state) {
    switch (state) {
    case SL_STATE_HOLDING: return "HOLDING";
    case SL_STATE_QUIET:   return "QUIET";
    case SL_STATE_LOUD:    return "LOUD";
    default:               return "UNKNOWN";
    }
}

static size_t build_state_json(char *buf, size_t cap, int max_events,
                               uint64_t since_seq, int include_samples,
                               uint64_t *out_max_seq) {
    try_map_wave(&g_waves[0]);
    try_map_wave(&g_waves[1]);
    try_map_wave(&g_waves[2]);
    try_map_events();

    uint64_t now = mono_ns();
    chan_snap_t chs[4];
    sample_display_channel(g_waves[0].ring, 0, "ECG II", SL_CH_ECG, now, &chs[0]);
    sample_display_channel(g_waves[0].ring, 1, "ECG V",  SL_CH_ECG, now, &chs[1]);
    sample_display_channel(g_waves[1].ring, 0, "PLETH",  SL_CH_PPG, now, &chs[2]);
    sample_display_channel(g_waves[2].ring, 0, "ABP",    SL_CH_ABP, now, &chs[3]);

    char rec_name[64] = "none";
    uint32_t active_alarm_id = 0;
    uint16_t active_alarm_type = 0;
    if (g_waves[0].ring && g_waves[0].ring->magic == SL_WAVE_MAGIC) {
        sl_alarm_desc_t d;
        char rn[64];
        if (sl_wave_read_alarm(g_waves[0].ring, &d, rn) == 0) {
            snprintf(rec_name, sizeof(rec_name), "%s", rn);
            if (d.valid) {
                active_alarm_id = d.alarm_id;
                active_alarm_type = d.alarm_type;
            }
        }
    }

    uint32_t verifier_up = 0;
    uint64_t alarms = 0, loud = 0, quiet = 0, late = 0, disc = 0, restarts = 0;
    uint32_t max_us = 0;
    uint64_t ev_write_idx = 0;
    sl_event_t evs[32];
    int n_evs = 0;
    uint64_t max_seq = since_seq;

    if (g_ev_ring && g_ev_ring->magic == SL_EVENT_MAGIC) {
        for (int attempt = 0; attempt < 8; attempt++) {
            uint64_t s1 = atomic_load_explicit(&g_ev_ring->seq, memory_order_acquire);
            if (s1 & 1u) continue;
            verifier_up = g_ev_ring->verifier_up;
            alarms      = g_ev_ring->alarms;
            loud        = g_ev_ring->loud;
            quiet       = g_ev_ring->quiet;
            late        = g_ev_ring->late_verdicts;
            disc        = g_ev_ring->verifier_disconnects;
            restarts    = g_ev_ring->verifier_restarts;
            max_us      = g_ev_ring->max_verdict_us;
            ev_write_idx = g_ev_ring->write_idx;

            n_evs = 0;
            max_seq = since_seq;
            uint64_t avail = (ev_write_idx < SL_EVENT_CAP) ? ev_write_idx : SL_EVENT_CAP;
            uint64_t start = (avail > (uint64_t)max_events) ? (ev_write_idx - (uint64_t)max_events)
                                                            : (ev_write_idx - avail);
            for (uint64_t s = start; s < ev_write_idx && n_evs < 32; s++) {
                const sl_event_t *e = &g_ev_ring->events[s & (SL_EVENT_CAP - 1u)];
                if (e->seq_no > since_seq) {
                    evs[n_evs++] = *e;
                    if (e->seq_no > max_seq) max_seq = e->seq_no;
                }
            }
            atomic_thread_fence(memory_order_acquire);
            uint64_t s2 = atomic_load_explicit(&g_ev_ring->seq, memory_order_acquire);
            if (s1 == s2) break;
        }
    }
    if (out_max_seq) *out_max_seq = max_seq;

    size_t pos = 0;
    buf[0] = '\0';
    append_fmt(buf, cap, &pos, "{\"t_ms\":%llu,\"record\":\"",
               (unsigned long long)(now / 1000000ULL));
    json_append_escaped(buf, cap, &pos, rec_name);
    append_fmt(buf, cap, &pos,
               "\",\"alarm_id\":%u,\"alarm_type\":\"%s\",\"verifier_up\":%u,"
               "\"counters\":{\"alarms\":%llu,\"loud\":%llu,\"quiet\":%llu,"
               "\"late_verdicts\":%llu,\"verifier_disconnects\":%llu,"
               "\"verifier_restarts\":%llu,\"max_verdict_us\":%u},"
               "\"channels\":[",
               active_alarm_id,
               active_alarm_type ? sl_alarm_name((sl_alarm_t)active_alarm_type) : "NONE",
               verifier_up,
               (unsigned long long)alarms,
               (unsigned long long)loud,
               (unsigned long long)quiet,
               (unsigned long long)late,
               (unsigned long long)disc,
               (unsigned long long)restarts,
               max_us);

    for (int i = 0; i < 4; i++) {
        if (i > 0) append_fmt(buf, cap, &pos, ",");
        append_fmt(buf, cap, &pos, "{\"name\":\"");
        json_append_escaped(buf, cap, &pos, chs[i].label);
        append_fmt(buf, cap, &pos, "\",\"kind\":%u,\"quality\":\"%s\",\"sqi\":%.2f",
                   chs[i].kind, chs[i].sqi_text, (double)chs[i].sqi_val);
        if (include_samples) {
            append_fmt(buf, cap, &pos, ",\"samples\":[");
            if (chs[i].has_pts) {
                for (int k = 0; k < DECIM_POINTS; k++) {
                    if (k > 0) append_fmt(buf, cap, &pos, ",");
                    if (chs[i].pt_valid[k] && isfinite(chs[i].pts[k])) {
                        append_fmt(buf, cap, &pos, "%.3f", (double)chs[i].pts[k]);
                    } else {
                        append_fmt(buf, cap, &pos, "null");
                    }
                }
            }
            append_fmt(buf, cap, &pos, "]");
        }
        append_fmt(buf, cap, &pos, "}");
    }

    append_fmt(buf, cap, &pos, "],\"events\":[");
    for (int i = 0; i < n_evs; i++) {
        const sl_event_t *e = &evs[i];
        if (i > 0) append_fmt(buf, cap, &pos, ",");
        append_fmt(buf, cap, &pos,
                   "{\"seq\":%llu,\"t_ms\":%llu,\"alarm_id\":%u,\"alarm_type\":\"%s\","
                   "\"state\":\"%s\",\"verdict\":\"%s\",\"reason\":\"%s\","
                   "\"ev_ch\":%d,\"hr\":%.1f,\"compute_us\":%u,\"record\":\"",
                   (unsigned long long)e->seq_no,
                   (unsigned long long)(e->timestamp_ns / 1000000ULL),
                   e->alarm_id,
                   sl_alarm_name((sl_alarm_t)e->alarm_type),
                   state_label(e->state),
                   (e->verdict == SL_SUSPECT) ? "SUSPECT" : "CONFIRMED",
                   sl_reason_code_str(e->reason),
                   (int)e->evidence_ch,
                   (double)e->evidence_hr_x10 / 10.0,
                   e->compute_us);
        json_append_escaped(buf, cap, &pos, rec_name);
        append_fmt(buf, cap, &pos, "\",\"text\":\"");
        json_append_escaped(buf, cap, &pos, e->text);
        append_fmt(buf, cap, &pos, "\"}");
    }
    append_fmt(buf, cap, &pos, "]}");
    return pos;
}

static int load_web_asset(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "[wardview] warning: cannot open %s (%s)\n", path, strerror(errno));
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0 || (size_t)st.st_size > WEB_MAX_BYTES) {
        close(fd);
        return -1;
    }
    size_t sz = (size_t)st.st_size;
    char *buf = (char *)malloc(sz + 1);
    if (!buf) {
        close(fd);
        return -1;
    }
    size_t got = 0;
    while (got < sz) {
        ssize_t n = read(fd, buf + got, sz - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    if (got != sz) {
        free(buf);
        return -1;
    }
    buf[sz] = '\0';
    g_web_html = buf;
    g_web_len = sz;
    return 0;
}

static void close_client(client_t *c) {
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
    c->mode = C_FREE;
    c->req_len = 0;
    c->last_ev_seq = 0;
}

static void handle_http_request(client_t *c) {
    char method[16] = {0};
    char path[256] = {0};
    if (sscanf(c->req, "%15s %255s", method, path) != 2) {
        close_client(c);
        return;
    }

    char *q = strchr(path, '?');
    if (q) *q = '\0';

    if (strcmp(method, "GET") != 0 && strcmp(method, "HEAD") != 0) {
        const char *resp = "HTTP/1.1 405 Method Not Allowed\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
        send_all(c->fd, resp, strlen(resp));
        close_client(c);
        return;
    }

    if (strcmp(path, "/api/stream") == 0) {
        const char *hdr =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/event-stream\r\n"
            "Cache-Control: no-cache\r\n"
            "Connection: keep-alive\r\n"
            "Access-Control-Allow-Origin: *\r\n\r\n";
        if (send_all(c->fd, hdr, strlen(hdr)) != 0) {
            close_client(c);
            return;
        }
        c->mode = C_SSE;
        c->last_ev_seq = 0;

        static char init_json[24576];
        static char sse_frame[25000];
        uint64_t mseq = 0;
        size_t jlen = build_state_json(init_json, sizeof(init_json), 24, 0, 1, &mseq);
        int flen = snprintf(sse_frame, sizeof(sse_frame), "event: tick\ndata: %.*s\n\n",
                            (int)jlen, init_json);
        if (flen > 0 && send_all(c->fd, sse_frame, (size_t)flen) == 0) {
            c->last_ev_seq = mseq;
        } else {
            close_client(c);
        }
        return;
    }

    if (strcmp(path, "/api/state") == 0) {
        static char json[24576];
        uint64_t mseq = 0;
        size_t jlen = build_state_json(json, sizeof(json), 32, 0, 1, &mseq);
        char hdr[256];
        int hlen = snprintf(hdr, sizeof(hdr),
                            "HTTP/1.1 200 OK\r\n"
                            "Content-Type: application/json\r\n"
                            "Cache-Control: no-store\r\n"
                            "Access-Control-Allow-Origin: *\r\n"
                            "Content-Length: %zu\r\n"
                            "Connection: close\r\n\r\n", jlen);
        if (hlen > 0 && send_all(c->fd, hdr, (size_t)hlen) == 0 && strcmp(method, "GET") == 0) {
            send_all(c->fd, json, jlen);
        }
        close_client(c);
        return;
    }

    if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
        const char *body = g_web_html ? g_web_html
                                      : "<!doctype html><h1>SecondLook</h1><p>web/index.html missing</p>";
        size_t blen = g_web_html ? g_web_len : strlen(body);
        char hdr[256];
        int hlen = snprintf(hdr, sizeof(hdr),
                            "HTTP/1.1 200 OK\r\n"
                            "Content-Type: text/html; charset=utf-8\r\n"
                            "Cache-Control: no-store\r\n"
                            "Content-Length: %zu\r\n"
                            "Connection: close\r\n\r\n", blen);
        if (hlen > 0 && send_all(c->fd, hdr, (size_t)hlen) == 0 && strcmp(method, "GET") == 0) {
            send_all(c->fd, body, blen);
        }
        close_client(c);
        return;
    }

    const char *notf = "HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 9\r\n\r\nNot Found";
    send_all(c->fd, notf, strlen(notf));
    close_client(c);
}

int main(int argc, char **argv) {
    uint16_t port = 8080;
    const char *web_path = "/data/secondlook/web/index.html";
    uid_t target_uid = SL_UID_WARDVIEW;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = (uint16_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--web") == 0 && i + 1 < argc) {
            web_path = argv[++i];
        } else if (strcmp(argv[i], "--uid") == 0 && i + 1 < argc) {
            target_uid = (uid_t)strtoul(argv[++i], NULL, 10);
        }
    }

    signal(SIGPIPE, SIG_IGN);

    load_web_asset(web_path);

    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 10;
    sched_setscheduler(0, SCHED_FIFO, &sp);

    if (getuid() == 0 && target_uid != 0) {
        if (setgid(target_uid) != 0 || setuid(target_uid) != 0) {
            perror("setuid/setgid wardview");
            return 1;
        }
    }

    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        perror("socket");
        return 1;
    }
    int yes = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        close(listen_fd);
        return 1;
    }
    if (listen(listen_fd, 16) != 0) {
        perror("listen");
        close(listen_fd);
        return 1;
    }

    int flags = fcntl(listen_fd, F_GETFL, 0);
    if (flags >= 0) fcntl(listen_fd, F_SETFL, flags | O_NONBLOCK);

    client_t clients[MAX_CLIENTS];
    for (int i = 0; i < MAX_CLIENTS; i++) {
        clients[i].fd = -1;
        clients[i].mode = C_FREE;
        clients[i].req_len = 0;
        clients[i].last_ev_seq = 0;
    }

    printf("[wardview] listening on :%u uid=%u web=%s (%zu bytes)\n",
           (unsigned)port, (unsigned)getuid(), web_path, g_web_len);
    fflush(stdout);

    uint64_t next_tick_ms = mono_ns() / 1000000ULL + SSE_PERIOD_MS;

    for (;;) {
        struct pollfd pfds[1 + MAX_CLIENTS];
        int pmap[1 + MAX_CLIENTS];
        nfds_t nfds = 0;

        pfds[nfds].fd = listen_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        pmap[nfds] = -1;
        nfds++;

        int has_sse = 0;
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].mode != C_FREE && clients[i].fd >= 0) {
                pfds[nfds].fd = clients[i].fd;
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                pmap[nfds] = i;
                nfds++;
                if (clients[i].mode == C_SSE) has_sse = 1;
            }
        }

        uint64_t now_ms = mono_ns() / 1000000ULL;
        int timeout_ms = 500;
        if (has_sse) {
            timeout_ms = (next_tick_ms > now_ms) ? (int)(next_tick_ms - now_ms) : 0;
            if (timeout_ms > SSE_PERIOD_MS) timeout_ms = SSE_PERIOD_MS;
        }

        int pr = poll(pfds, nfds, timeout_ms);
        if (pr > 0) {
            if (pfds[0].revents & POLLIN) {
                for (;;) {
                    int cfd = accept(listen_fd, NULL, NULL);
                    if (cfd < 0) break;
                    int slot = -1;
                    for (int i = 0; i < MAX_CLIENTS; i++) {
                        if (clients[i].mode == C_FREE) { slot = i; break; }
                    }
                    if (slot < 0) {
                        close(cfd);
                    } else {
                        int nodelay = 1;
                        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
                        struct timeval tv = { 2, 0 };
                        setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                        clients[slot].fd = cfd;
                        clients[slot].mode = C_HTTP_READ;
                        clients[slot].req_len = 0;
                        clients[slot].last_ev_seq = 0;
                    }
                }
            }

            for (nfds_t p = 1; p < nfds; p++) {
                int idx = pmap[p];
                if (idx < 0 || clients[idx].mode == C_FREE) continue;
                client_t *c = &clients[idx];
                if (pfds[p].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                    close_client(c);
                    continue;
                }
                if (pfds[p].revents & POLLIN) {
                    char tmp[512];
                    ssize_t n = recv(c->fd, tmp, sizeof(tmp), 0);
                    if (n <= 0) {
                        close_client(c);
                        continue;
                    }
                    if (c->mode == C_HTTP_READ) {
                        size_t copy = (size_t)n;
                        if (c->req_len + copy >= REQ_BUF_SZ) {
                            close_client(c);
                            continue;
                        }
                        memcpy(c->req + c->req_len, tmp, copy);
                        c->req_len += copy;
                        c->req[c->req_len] = '\0';
                        if (strstr(c->req, "\r\n\r\n") != NULL || strstr(c->req, "\n\n") != NULL) {
                            handle_http_request(c);
                        }
                    }
                }
            }
        }

        now_ms = mono_ns() / 1000000ULL;
        if (has_sse && now_ms >= next_tick_ms) {
            next_tick_ms = now_ms + SSE_PERIOD_MS;

            uint64_t min_seq = UINT64_MAX;
            for (int i = 0; i < MAX_CLIENTS; i++) {
                if (clients[i].mode == C_SSE && clients[i].last_ev_seq < min_seq) {
                    min_seq = clients[i].last_ev_seq;
                }
            }
            if (min_seq == UINT64_MAX) min_seq = 0;

            static char json_buf[24576];
            static char frame_buf[25000];
            uint64_t max_seq = min_seq;
            size_t jlen = build_state_json(json_buf, sizeof(json_buf), 32, min_seq, 1, &max_seq);
            int flen = snprintf(frame_buf, sizeof(frame_buf), "event: tick\ndata: %.*s\n\n",
                                (int)jlen, json_buf);
            if (flen > 0) {
                for (int i = 0; i < MAX_CLIENTS; i++) {
                    if (clients[i].mode == C_SSE) {
                        if (send_all(clients[i].fd, frame_buf, (size_t)flen) != 0) {
                            close_client(&clients[i]);
                        } else {
                            clients[i].last_ev_seq = max_seq;
                        }
                    }
                }
            }
        }
    }

    return 0;
}
