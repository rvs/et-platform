/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Finite application goodput, not packet echo, mailbox ABI or isolation proof.
 * One bounded TX frame and RX frame; every iteration drains RX before TX.
 * Production has no socket mock, fork, daemon, setup or cleanup operation.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <transports/mxpacket/api.h>
#include <transports/mxpacket/uapi.h>

#define HDR 48u
#define RAW_MAX 1500u
#define STREAM_CHUNK 65536u
#define FRAME_MAX (HDR + STREAM_CHUNK)
#define MAX_BYTES UINT64_C(67108864)
#define PORT 40003
/* Little endian header: magic[8], type32, mode32, total64, offset64,
 * payload_len32, sender32 (0 host / 1 guest), run_id64. No native structs.
 * DATA offset is cumulative direction-local byte offset. DONE offset is the
 * sender's verified RX count. All other controls have offset/length zero.
 */
enum { READY = 1, GO, DATA, DONE, ACK, FINAL };
enum { H2G = 1, G2H, DUPLEX };
struct frame { unsigned char b[FRAME_MAX]; size_t size, pos; };
struct bench {
    int fd, raw, server, mode;
    uint64_t bytes, run_id, deadline, tx, rx, start, end, finish, tx_frames, rx_frames;
    uint64_t tx_wire, rx_wire, tx_blocked, rx_blocked;
    struct frame out, in;
    struct mxp_info pre, post;
};
static volatile sig_atomic_t stopped;
static void stop_signal(int s) { (void)s; stopped = 1; }
static uint64_t now_ns(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) { perror("CLOCK_MONOTONIC"); exit(1); }
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}
static int bad(int e) { errno = e; return -1; }
static int alive(struct bench *b)
{
    return stopped ? bad(EINTR) : now_ns() >= b->deadline ? bad(ETIMEDOUT) : 0;
}
static uint32_t get32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t get64(const unsigned char *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }
static void put32(unsigned char *p, uint32_t v) { for (unsigned i = 0; i < 4; i++) p[i] = (unsigned char)(v >> (8 * i)); }
static void put64(unsigned char *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }
static uint64_t mix(uint64_t x)
{
    x += UINT64_C(0x9e3779b97f4a7c15);
    x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
    return x ^ (x >> 31);
}
/* Counter-based splitmix64: byte offset/8, direction and run_id affect every
 * 8-byte word; unlike i mod 256 this is not a repeated 256-byte pattern.
 * Deterministic integrity detector, NOT a cryptographic authentication scheme.
 */
static unsigned char pattern(uint64_t off, int sender, uint64_t id)
{
    uint64_t seed = sender ? UINT64_C(0xd1b54a32d192ed03) : UINT64_C(0xa0761d6478bd642f);
    return (unsigned char)(mix((off >> 3) ^ seed ^ mix(id)) >> ((off & 7u) * 8));
}
static size_t chunk(const struct bench *b) { return b->raw ? RAW_MAX - HDR : STREAM_CHUNK; }
static uint64_t tx_goal(const struct bench *b)
{
    return b->mode == DUPLEX || (b->server ? b->mode == G2H : b->mode == H2G) ? b->bytes : 0;
}
static uint64_t rx_goal(const struct bench *b)
{
    return b->mode == DUPLEX || (b->server ? b->mode == H2G : b->mode == G2H) ? b->bytes : 0;
}
static void make_frame(struct bench *b, unsigned type, uint64_t off, size_t len)
{
    struct frame *f = &b->out;
    memcpy(f->b, "MXPBW001", 8);
    put32(f->b + 8, type); put32(f->b + 12, (uint32_t)b->mode);
    put64(f->b + 16, b->bytes); put64(f->b + 24, off);
    put32(f->b + 32, (uint32_t)len); put32(f->b + 36, (uint32_t)b->server);
    put64(f->b + 40, b->run_id);
    for (size_t i = 0; i < len; i++) f->b[HDR + i] = pattern(off + i, b->server, b->run_id);
    f->size = HDR + len; f->pos = 0;
}
static int header(struct bench *b, struct frame *f)
{
    unsigned type = get32(f->b + 8), len = get32(f->b + 32);
    if (memcmp(f->b, "MXPBW001", 8) || type < READY || type > FINAL ||
        get32(f->b + 12) != (unsigned)b->mode || get64(f->b + 16) != b->bytes ||
        get32(f->b + 36) != (unsigned)!b->server || get64(f->b + 40) != b->run_id ||
        len > chunk(b) || (type != DATA && len) || (type == DATA && !len)) return bad(EPROTO);
    f->size = HDR + len;
    return 0;
}
static int transient(ssize_t n) { return n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK); }
static ssize_t input(struct bench *b, void *p, size_t n)
{
#ifdef BW_TEST_ONLY
    return test_input(b->fd, p, n, b->raw);
#else
    return b->raw ? read(b->fd, p, n) : recv(b->fd, p, n, 0);
#endif
}
static ssize_t output(struct bench *b, const void *p, size_t n)
{
#ifdef BW_TEST_ONLY
    return test_output(b->fd, p, n, b->raw);
#else
    return b->raw ? write(b->fd, p, n) : send(b->fd, p, n, MSG_NOSIGNAL);
#endif
}
/* Step results: -1 failure, 0 blocked/partial, 1 one complete frame. */
static int send_step(struct bench *b)
{
    struct frame *f = &b->out;
    ssize_t n = output(b, f->b + f->pos, f->size - f->pos);
    if (transient(n)) { b->tx_blocked++; return 0; }
    if (n <= 0) return n ? -1 : bad(EPIPE);
    if ((size_t)n > f->size - f->pos || (b->raw && (size_t)n != f->size)) return bad(EMSGSIZE);
    f->pos += (size_t)n; b->tx_wire += (uint64_t)n;
    return f->pos == f->size;
}
static int recv_step(struct bench *b)
{
    struct frame *f = &b->in;
    size_t want = b->raw ? RAW_MAX : (f->pos < HDR ? HDR : f->size) - f->pos;
    ssize_t n = input(b, f->b + f->pos, want);
    if (transient(n)) { b->rx_blocked++; return 0; }
    if (n <= 0) return n ? -1 : bad(EPIPE);
    if ((size_t)n > want) return bad(EMSGSIZE);
    f->pos += (size_t)n; b->rx_wire += (uint64_t)n;
    if (b->raw || f->pos == HDR) {
        if (f->pos < HDR || header(b, f)) return bad(EPROTO);
        if (b->raw && f->pos != f->size) return bad(EMSGSIZE);
    }
    return f->pos == f->size;
}
static void reset_in(struct bench *b) { b->in.pos = 0; b->in.size = HDR; }
static int wait_io(struct bench *b, int tx, int throttle)
{
    if (alive(b)) return -1;
    struct pollfd p = { .fd = b->fd, .events = (short)(POLLIN | (tx && !throttle ? POLLOUT : 0)) };
    uint64_t left = (b->deadline - now_ns() + 999999) / 1000000;
    int ms = throttle ? 2 : 50;
    if (left < (uint64_t)ms) ms = (int)left;
    int r = poll(&p, 1, ms);
    if (r < 0 && errno == EINTR) return alive(b);
    if (r < 0) return -1;
    /* HUP can accompany buffered TCP frames; recv consumes data/EOF. */
    if (p.revents & POLLNVAL) return bad(EBADF);
    if ((p.revents & POLLERR) && !(p.revents & POLLIN)) return bad(EIO);
    return alive(b);
}
static int send_control(struct bench *b, unsigned type)
{
    make_frame(b, type, 0, 0);
    for (;;) {
        if (alive(b)) return -1;
        int r = send_step(b);
        if (r < 0) return -1;
        if (r) return 0;
        if (wait_io(b, 1, b->raw)) return -1;
    }
}
static int receive_control(struct bench *b, unsigned type)
{
    reset_in(b);
    for (;;) {
        if (alive(b)) return -1;
        int r = recv_step(b);
        if (r < 0) return -1;
        if (r) return get32(b->in.b + 8) == type && !get64(b->in.b + 24) ? 0 : bad(EPROTO);
        if (wait_io(b, 0, 0)) return -1;
    }
}
static int info_ioctl(int fd, struct mxp_info *i)
{
#ifdef BW_TEST_ONLY
    return test_info(fd, i);
#else
    return ioctl(fd, MXP_IOC_GET_INFO, i);
#endif
}
static int nonzero(const __u32 *p) { return p[0] || p[1] || p[2] || p[3]; }
static int info_check(struct bench *b, int pre, int empty)
{
    if (!b->raw) return 0;
    struct mxp_info *i = pre ? &b->pre : &b->post;
    memset(i, 0, sizeof(*i));
    if (info_ioctl(b->fd, i)) return -1;
    if (i->version != MXP_INFO_VERSION || i->size != MXP_INFO_BYTES ||
        i->role != (unsigned)b->server || i->local_state != MXP_STATE_UP ||
        i->peer_state != MXP_STATE_UP || i->fault_reason || i->faults ||
        (i->ready & ~(MXP_READY_READ | MXP_READY_WRITE)) ||
        i->flags != (b->server ? MXP_INFO_RAW_TIME_VALID : 0u) || (!b->server && i->raw_time) ||
        !nonzero(i->firmware_id) || !nonzero(i->host_nonce) || !nonzero(i->guest_boot_id) ||
        i->tx_free > MXP_MAX_USED || i->rx_used > MXP_MAX_USED ||
        (i->tx_free & 3u) || (i->rx_used & 3u) ||
        (empty && (i->rx_used || (i->ready & MXP_READY_READ)))) return bad(EPROTO);
    for (unsigned k = 0; k < 6; k++) if (i->reserved[k]) return bad(EPROTO);
    if (!pre && (memcmp(i->firmware_id, b->pre.firmware_id, 16) ||
                 memcmp(i->host_nonce, b->pre.host_nonce, 16) ||
                 memcmp(i->guest_boot_id, b->pre.guest_boot_id, 16))) return bad(ESTALE);
    return 0;
}
static int raw_empty(struct bench *b)
{
    unsigned char extra[RAW_MAX];
    ssize_t n;
    do { if (alive(b)) return -1; n = input(b, extra, sizeof(extra)); } while (n < 0 && errno == EINTR);
    return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : bad(EPROTO);
}
/* No stop-and-wait: RX is attempted during every TX iteration, including
 * EAGAIN/full-device conditions. At most one frame buffered per direction.
 * DONE is queued only after verified RX + fully submitted TX. Final raw status
 * is checked after the timed data+DONE interval, before successful completion.
 */
static int pump(struct bench *b)
{
    int local_done = 0, peer_done = 0, queued = 0;
    reset_in(b);
    while (!local_done || !peer_done) {
        if (alive(b)) return -1;
        int progress = 0;
        if (!peer_done) {
            size_t before = b->in.pos;
            int r = recv_step(b);
            if (r < 0) return -1;
            progress |= b->in.pos != before;
            if (r) {
                unsigned type = get32(b->in.b + 8);
                uint64_t off = get64(b->in.b + 24);
                size_t len = get32(b->in.b + 32);
                if (type == DATA) {
                    uint64_t remain = rx_goal(b) - b->rx;
                    size_t expected = remain < chunk(b) ? (size_t)remain : chunk(b);
                    if (!expected || off != b->rx || len != expected) return bad(EPROTO);
                    for (size_t k = 0; k < len; k++)
                        if (b->in.b[HDR + k] != pattern(off + k, !b->server, b->run_id)) return bad(EILSEQ);
                    b->rx += len; b->rx_frames++;
                } else if (type == DONE && b->rx == rx_goal(b) && off == tx_goal(b)) {
                    peer_done = 1;
                } else return bad(EPROTO);
                reset_in(b); progress = 1;
            }
        }
        if (!queued && !local_done) {
            if (b->tx < tx_goal(b)) {
                uint64_t remain = tx_goal(b) - b->tx;
                size_t n = remain < chunk(b) ? (size_t)remain : chunk(b);
                make_frame(b, DATA, b->tx, n); queued = 1;
            } else if (b->rx == rx_goal(b)) {
                make_frame(b, DONE, b->rx, 0); queued = 1;
            }
        }
        if (queued) {
            size_t before = b->out.pos;
            int r = send_step(b);
            if (r < 0) return -1;
            progress |= b->out.pos != before;
            if (r) {
                if (get32(b->out.b + 8) == DATA) { b->tx += b->out.size - HDR; b->tx_frames++; }
                else local_done = 1;
                queued = 0; progress = 1;
            }
        }
        if (!progress && (!local_done || !peer_done) && wait_io(b, queued, b->raw && queued)) return -1;
    }
    return b->tx == tx_goal(b) && b->rx == rx_goal(b) ? 0 : bad(EPROTO);
}
static int eof_check(struct bench *b)
{
    if (shutdown(b->fd, SHUT_WR)) return -1;
    for (;;) {
        if (alive(b)) return -1;
        unsigned char c;
        ssize_t n = input(b, &c, 1);
        if (!n) return 0;
        if (n > 0) return bad(EPROTO);
        if (!transient(n) || wait_io(b, 0, 0)) return -1;
    }
}
static int exchange(struct bench *b)
{
    reset_in(b);
    if (b->server) {
        if (send_control(b, READY) || receive_control(b, GO)) return -1;
        b->start = now_ns(); /* guest local only; host primary is below */
    } else {
        if (receive_control(b, READY)) return -1;
        b->start = now_ns(); /* BEFORE GO write, AFTER peer startup READY */
        if (send_control(b, GO)) return -1;
    }
    if (pump(b)) return -1;
    /* All useful RX bytes verified, TX complete, peer DONE/count checked.
     * Freeze the denominator BEFORE ACK/FINAL, EOF and post-status checks.
     * A later failure still returns failure and publishes no successful rate.
     */
    b->end = now_ns();
    if (b->end <= b->start) return bad(EPROTO);
    if (b->server) {
        if (receive_control(b, ACK)) return -1;
        if (b->raw && (raw_empty(b) || info_check(b, 0, 1))) return -1;
        if (send_control(b, FINAL)) return -1;
    } else {
        /* Peer DONE has already proved its RX count and byte verification. */
        if (send_control(b, ACK) || receive_control(b, FINAL)) return -1;
        if (b->raw && (raw_empty(b) || info_check(b, 0, 1))) return -1;
    }
    if (!b->raw && eof_check(b)) return -1;
    b->finish = now_ns();
    return 0;
}
static const char *mode_name(int mode) { return mode == H2G ? "host-to-guest" : mode == G2H ? "guest-to-host" : "duplex"; }
static void id_json(const __u32 *id) { printf("[%u,%u,%u,%u]", id[0], id[1], id[2], id[3]); }
static void info_json(const struct mxp_info *i)
{
    printf("{\"version\":%u,\"size\":%u,\"role\":%u,\"local_state\":%u,\"peer_state\":%u,"
           "\"fault_reason\":%u,\"ready\":%u,\"rx_used\":%u,\"firmware_id\":",
           i->version, i->size, i->role, i->local_state, i->peer_state, i->fault_reason, i->ready, i->rx_used);
    id_json(i->firmware_id); printf(",\"host_nonce\":"); id_json(i->host_nonce);
    printf(",\"guest_boot_id\":"); id_json(i->guest_boot_id);
    printf(",\"tx_packets\":%" PRIu64 ",\"rx_packets\":%" PRIu64 ",\"tx_bytes\":%" PRIu64 ",\"rx_bytes\":%" PRIu64 "}",
           (uint64_t)i->tx_packets, (uint64_t)i->rx_packets, (uint64_t)i->tx_bytes, (uint64_t)i->rx_bytes);
}
static void result(struct bench *b, int rc, int error)
{
#ifdef BW_TEST_ONLY
    printf("{\"test_only\":true,");
#else
    printf("{");
#endif
    uint64_t elapsed = b->start ? (b->end ? b->end : now_ns()) - b->start : 0;
    long double denom = (long double)(elapsed ? elapsed : 1);
    printf("\"command\":\"bandwidth\",\"protocol\":\"%s\",\"role\":\"%s\",\"direction\":\"%s\","
           "\"run_id\":%" PRIu64 ",\"ok\":%s,\"errno\":%d,\"planned_bytes_per_active_direction\":%" PRIu64 ","
           "\"tx_bytes\":%" PRIu64 ",\"rx_bytes\":%" PRIu64 ",\"verified_rx_bytes\":%" PRIu64 ","
           "\"peer_verified_tx_bytes\":%" PRIu64 ",\"tx_data_frames\":%" PRIu64 ",\"rx_data_frames\":%" PRIu64 ","
           "\"framed_tx_bytes\":%" PRIu64 ",\"framed_rx_bytes\":%" PRIu64 ",\"tx_retry_calls\":%" PRIu64 ",\"rx_retry_calls\":%" PRIu64 ","
           "\"local_elapsed_ns\":%" PRIu64 ",\"host_elapsed_ns\":",
           b->raw ? "raw" : "tcp", b->server ? "guest-server" : "host-client", mode_name(b->mode),
           b->run_id, rc ? "false" : "true", error, b->bytes, b->tx, b->rx, b->rx,
           rc ? UINT64_C(0) : b->tx, b->tx_frames, b->rx_frames, b->tx_wire, b->rx_wire,
           b->tx_blocked, b->rx_blocked, elapsed);
    if (b->server) printf("null"); else printf("%" PRIu64, elapsed);
    printf(",\"local_start_ns\":%" PRIu64 ",\"local_data_done_ns\":%" PRIu64 ",\"local_completion_ns\":%" PRIu64,
           b->start, b->end, b->finish);
    printf(",\"timed_interval\":\"before GO through verified useful data and peer DONE\",\"postchecks_untimed\":true,"
           "\"elapsed_clock\":\"CLOCK_MONOTONIC\",\"rate_clock\":\"%s\",\"byte_unit\":\"8-bit application payload octet\","
           "\"rate_unit\":\"bits/second (decimal)\",\"tx_bits_per_second\":", b->server ? "guest-local-not-primary" : "host-primary");
    if (rc || !elapsed) printf("null"); else printf("%.3Lf", (long double)b->tx * 8000000000.0L / denom);
    printf(",\"rx_bits_per_second\":");
    if (rc || !elapsed) printf("null"); else printf("%.3Lf", (long double)b->rx * 8000000000.0L / denom);
    printf(",\"aggregate_bits_per_second\":");
    if (rc || !elapsed) printf("null"); else printf("%.3Lf", (long double)(b->tx + b->rx) * 8000000000.0L / denom);
    if (b->raw) { printf(",\"pre_info\":"); info_json(&b->pre); printf(",\"post_info\":"); info_json(&b->post); }
    printf("}\n"); fflush(stdout);
}
static uint64_t number(const char *s, uint64_t max)
{
    char *end;
    if (!*s || strspn(s, "0123456789") != strlen(s)) return 0;
    errno = 0; unsigned long long n = strtoull(s, &end, 10);
    return errno || *end || !n || n > max ? 0 : (uint64_t)n;
}
static int tcp_open(struct bench *b)
{
    struct stat self, init;
    if (stat("/proc/self/ns/net", &self) || stat("/proc/1/ns/net", &init)) return -1;
    if (self.st_dev == init.st_dev && self.st_ino == init.st_ino) {
        fprintf(stderr, "REFUSED PID1 network namespace (defense-in-depth, not isolation proof)\n");
        return bad(EPERM);
    }
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    b->fd = fd;
    const char dev[] = "mxp0";
    int one = 1, df = IP_PMTUDISC_DO, mss = 1460;
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, dev, sizeof(dev)) ||
        (b->server && setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one))) ||
        setsockopt(fd, IPPROTO_IP, IP_MTU_DISCOVER, &df, sizeof(df)) ||
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)) ||
        setsockopt(fd, IPPROTO_TCP, TCP_MAXSEG, &mss, sizeof(mss))) return -1;
    struct sockaddr_in local = { .sin_family = AF_INET, .sin_port = htons(b->server ? PORT : 0) };
    struct sockaddr_in peer = { .sin_family = AF_INET, .sin_port = htons(PORT) };
    if (inet_pton(AF_INET, b->server ? "192.0.2.2" : "192.0.2.1", &local.sin_addr) != 1 ||
        inet_pton(AF_INET, b->server ? "192.0.2.1" : "192.0.2.2", &peer.sin_addr) != 1) return bad(EINVAL);
    if (bind(fd, (struct sockaddr *)&local, sizeof(local))) return -1;
    if (b->server) {
        if (listen(fd, 1)) return -1;
        fprintf(stderr, "{\"event\":\"ready\",\"protocol\":\"tcp\",\"local\":\"192.0.2.2\",\"port\":40003,\"run_id\":%" PRIu64 "}\n", b->run_id);
        fflush(stderr);
        int accepted;
        struct sockaddr_in from; socklen_t len;
        for (;;) {
            if (alive(b)) return -1;
            len = sizeof(from);
            accepted = accept4(fd, (struct sockaddr *)&from, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (accepted >= 0) break;
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return -1;
            if (wait_io(b, 0, 0)) return -1;
        }
        if (len != sizeof(from) || from.sin_family != AF_INET || from.sin_addr.s_addr != peer.sin_addr.s_addr) {
            close(accepted); return bad(EPROTO);
        }
        close(fd); b->fd = accepted;
        return 0;
    }
    if (connect(fd, (struct sockaddr *)&peer, sizeof(peer))) {
        if (errno != EINPROGRESS) return -1;
        /* wait_io includes RX for the transfer pump; connection needs POLLOUT. */
        for (;;) {
            if (alive(b)) return -1;
            struct pollfd p = { .fd = fd, .events = POLLOUT };
            int r = poll(&p, 1, 50);
            if (r < 0 && errno == EINTR) continue;
            if (r < 0) return -1;
            if (r) break;
        }
        int e = 0; socklen_t len = sizeof(e);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &len)) return -1;
        if (e) return bad(e);
    }
    return 0;
}
int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--help")) {
        puts("mxp-bandwidth raw host|guest host-to-guest|guest-to-host|duplex BYTES RUN_ID TIMEOUT_MS --device /absolute/path\n"
             "mxp-bandwidth tcp host|guest host-to-guest|guest-to-host|duplex BYTES RUN_ID TIMEOUT_MS --isolated-netns-confirmed\n"
             "BYTES 1..67108864 per active direction; planned 4194304. RUN_ID nonzero u64, same on both peers.\n"
             "TIMEOUT_MS 1..180000, total local-monotonic deadline including startup. Host supervision required.\n"
             "Host always coordinator/client (.1); guest always server (.2); TCP only mxp0 numeric 192.0.2.1/.2 port40003.\n"
             "TCP requires independent parent namespace/isolation proof before explicit confirmation. No network setup.\n"
             "One pair, no fork/daemon/reset/quiesce. Finite application goodput, NOT per-packet echo/wire capacity.\n"
             "Require ok:true and exit0 from BOTH peers. Host clock is primary. No production mock backend.");
        return 0;
    }
    if ((argc != 9 && argc != 8) || (strcmp(argv[1], "raw") && strcmp(argv[1], "tcp")) ||
        (strcmp(argv[2], "host") && strcmp(argv[2], "guest"))) return 2;
    struct bench b = { .fd = -1, .raw = !strcmp(argv[1], "raw"), .server = !strcmp(argv[2], "guest") };
    b.mode = !strcmp(argv[3], "host-to-guest") ? H2G : !strcmp(argv[3], "guest-to-host") ? G2H : !strcmp(argv[3], "duplex") ? DUPLEX : 0;
    b.bytes = number(argv[4], MAX_BYTES); b.run_id = number(argv[5], UINT64_MAX);
    uint64_t timeout = number(argv[6], 180000);
    if (!b.mode || !b.bytes || !b.run_id || !timeout ||
        (b.raw && (argc != 9 || strcmp(argv[7], "--device") || argv[8][0] != '/')) ||
        (!b.raw && (argc != 8 || strcmp(argv[7], "--isolated-netns-confirmed")))) return 2;
    signal(SIGPIPE, SIG_IGN); signal(SIGINT, stop_signal); signal(SIGTERM, stop_signal);
    b.deadline = now_ns() + timeout * UINT64_C(1000000);
    int rc = -1;
    if (b.raw) {
        b.fd = open(argv[8], O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (b.fd < 0) goto out;
        struct stat s;
        if (fstat(b.fd, &s)) goto out;
        if (!S_ISCHR(s.st_mode)) { bad(ENOTTY); goto out; }
        /* Server starts first: a valid READY may already await the host.
         * Host validates that first frame rather than demanding an empty RX. */
        if (info_check(&b, 1, b.server) || (b.server && raw_empty(&b))) goto out;
        if (b.server) {
            fprintf(stderr, "{\"event\":\"ready\",\"protocol\":\"raw\",\"run_id\":%" PRIu64 "}\n", b.run_id);
            fflush(stderr);
        }
    } else if (tcp_open(&b)) goto out;
    rc = exchange(&b);
out:;
    int e = rc ? errno : 0;
    if (rc) fprintf(stderr, "bandwidth failed: %s (errno=%d); STOP, no automatic retry/drain/reset\n", strerror(e), e);
    result(&b, rc, e);
    if (b.fd >= 0) close(b.fd);
    return rc ? 1 : 0;
}
