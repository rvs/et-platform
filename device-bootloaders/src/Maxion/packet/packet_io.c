/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause) */
#define _GNU_SOURCE
#include "packet_io.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <poll.h>
#include <inttypes.h>
#include <limits.h>
_Static_assert(sizeof(struct mxp_info) == MXP_INFO_BYTES, "shared UAPI size");
uint64_t monotonic_ns(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) { perror("CLOCK_MONOTONIC"); exit(1); }
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
uint64_t deadline_ms(unsigned ms) { return monotonic_ns() + (uint64_t)ms * 1000000u; }
int fail(const char *message) { fprintf(stderr, "%s: %s\n", message, strerror(errno)); return -1; }
uint64_t parse_number(const char *s, uint64_t min, uint64_t max) {
    char *end; unsigned long long v;
    errno = 0; v = strtoull(s, &end, 0);
    if (errno || !*s || *s == '-' || *end || v < min || v > max) {
        fprintf(stderr, "invalid number: %s (range %"PRIu64"..%"PRIu64")\n", s, min, max); exit(2);
    }
    return v;
}
int endpoint_fd(struct endpoint *e, int fd) {
    int type, flags; socklen_t n = sizeof(type);
    memset(e, 0, sizeof(*e)); e->fd = fd;
    if (!getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &n)) {
        int domain; socklen_t domain_size = sizeof(domain);
        if (getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &domain, &domain_size)) return fail("socket domain");
        if (type != SOCK_SEQPACKET || domain != AF_UNIX) { errno = EPROTOTYPE; return fail("expected AF_UNIX SOCK_SEQPACKET"); }
        e->socket = 1;
    } else if (errno != ENOTSOCK) return fail("socket type");
    flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return fail("nonblocking fd");
    return 0;
}
int endpoint_open(struct endpoint *e, const char *device, const char *unix_path, int fd) {
    if ((!!device + !!unix_path + (fd >= 0)) != 1) { errno = EINVAL; return fail("choose exactly one --device/--unix/--fd"); }
    if (device) fd = open(device, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (unix_path) {
        struct sockaddr_un a = { .sun_family = AF_UNIX };
        if (strlen(unix_path) >= sizeof(a.sun_path)) { errno = ENAMETOOLONG; return fail("unix path"); }
        strcpy(a.sun_path, unix_path);
        fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof(a))) { int saved = errno; close(fd); errno = saved; return fail("connect mock"); }
    }
    if (fd < 0) return fail("open endpoint");
    return endpoint_fd(e, fd);
}
static int io_result(struct endpoint *e, ssize_t n, size_t requested, int writing) {
    if (n < 0) {
        if (errno == EINTR) return 0;
        if (errno == EAGAIN || errno == EWOULDBLOCK) { e->again++; return 0; }
        if (errno == ENOTCONN) { e->not_up++; return 0; }
        return fail(writing ? "write packet" : "read packet");
    }
    if (!n) { errno = ENODEV; return fail("endpoint EOF/removal"); }
    if ((size_t)n > requested || (writing && (size_t)n != requested)) {
        errno = EMSGSIZE; return fail("whole-packet contract violated");
    }
    if (writing) { e->tx++; e->tx_bytes += (uint64_t)n; }
    else { e->rx++; e->rx_bytes += (uint64_t)n; }
    return 1;
}
int packet_read(struct endpoint *e, void *buf, size_t cap, size_t *len) {
    ssize_t n = e->socket ? recv(e->fd, buf, cap, MSG_TRUNC | MSG_DONTWAIT) : read(e->fd, buf, cap);
    int r = io_result(e, n, cap, 0);
    *len = r == 1 ? (size_t)n : 0; return r;
}
int packet_write(struct endpoint *e, const void *buf, size_t len) {
    ssize_t n = e->socket ? send(e->fd, buf, len, MSG_NOSIGNAL | MSG_DONTWAIT) : write(e->fd, buf, len);
    return io_result(e, n, len, 1);
}
int packet_wait(struct endpoint *e, short events, uint64_t deadline, int throttle) {
    uint64_t now = monotonic_ns(); struct pollfd p = { .fd = e->fd, .events = events };
    int r, ms;
    if (now >= deadline) { errno = ETIMEDOUT; return fail("local CLOCK_MONOTONIC deadline"); }
    ms = (int)((deadline - now + 999999u) / 1000000u); if (ms > 10) ms = 10;
    r = poll(&p, 1, ms);
    if (r < 0 && errno != EINTR) return fail("poll");
    if (r > 0 && (p.revents & (POLLERR | POLLNVAL))) { errno = EIO; return fail("poll error"); }
    /* HUP with readable data may still deliver that last whole packet. */
    if (r > 0 && (p.revents & POLLHUP) && !(p.revents & POLLIN)) { errno = ENODEV; return fail("poll hangup"); }
    if (throttle && r > 0 && !(p.revents & POLLIN)) {
        /* POLLOUT guarantees length1 only; do not spin when length1500 is full. */
        struct timespec t = { .tv_nsec = 1000000 }; nanosleep(&t, NULL);
    }
    return 0;
}
int info_read(struct endpoint *e, struct mxp_info *i) {
    memset(i, 0, sizeof(*i));
    if (ioctl(e->fd, MXP_IOC_GET_INFO, i)) return fail("GET_INFO (not available on a seqpacket mock)");
    if (i->version != MXP_INFO_VERSION || i->size != sizeof(*i) || i->role > MXP_GUEST ||
        (i->flags & ~MXP_INFO_RAW_TIME_VALID) ||
        ((i->flags & MXP_INFO_RAW_TIME_VALID) && i->role != MXP_GUEST)) {
        errno = EPROTO; return fail("GET_INFO version/size/role/flags");
    }
    for (unsigned n = 0; n < 6; ++n) if (i->reserved[n]) { errno = EPROTO; return fail("GET_INFO reserved"); }
    return 0;
}
static void identity(const __u32 id[4]) { printf("[%u,%u,%u,%u]", id[0], id[1], id[2], id[3]); }
static void info_json_format(const struct mxp_info *i, int quiesced) {
    if (quiesced) printf("{\"command\":\"quiesce\",\"ok\":true,");
    else putchar('{');
    printf("\"version\":%u,\"size\":%u,\"compiled_abi\":%u,\"role\":%u,\"local_state\":%u,\"peer_state\":%u,\"fault_reason\":%u,\"ready\":%u,\"flags\":%u,\"firmware_id\":",
        i->version, i->size, MXP_ABI_VERSION, i->role, i->local_state, i->peer_state, i->fault_reason, i->ready, i->flags);
    identity(i->firmware_id); printf(",\"host_nonce\":"); identity(i->host_nonce);
    printf(",\"guest_boot_id\":"); identity(i->guest_boot_id);
    printf(",\"tx_free\":%u,\"rx_used\":%u,\"tx_sequence\":%u,\"rx_sequence\":%u,\"raw_time_valid\":%s,\"raw_time\":%"PRIu64,
        i->tx_free, i->rx_used, i->tx_sequence, i->rx_sequence,
        i->flags & MXP_INFO_RAW_TIME_VALID ? "true" : "false", (uint64_t)i->raw_time);
    printf(",\"tx_packets\":%"PRIu64",\"rx_packets\":%"PRIu64",\"tx_bytes\":%"PRIu64",\"rx_bytes\":%"PRIu64",\"tx_full\":%"PRIu64",\"rx_empty\":%"PRIu64",\"rx_short\":%"PRIu64",\"faults\":%"PRIu64"}\n",
        (uint64_t)i->tx_packets, (uint64_t)i->rx_packets, (uint64_t)i->tx_bytes, (uint64_t)i->rx_bytes,
        (uint64_t)i->tx_full, (uint64_t)i->rx_empty, (uint64_t)i->rx_short, (uint64_t)i->faults);
}
void info_json(const struct mxp_info *i) { info_json_format(i, 0); }
void info_json_quiesce(const struct mxp_info *i) { info_json_format(i, 1); }
void result_json(FILE *out, const char *cmd, const struct endpoint *e, uint64_t start, int ok, uint64_t checked) {
    fprintf(out, "{\"command\":\"%s\",\"ok\":%s,\"tx_packets\":%"PRIu64",\"rx_packets\":%"PRIu64",\"tx_bytes\":%"PRIu64",\"rx_bytes\":%"PRIu64",\"eagain\":%"PRIu64",\"enotconn\":%"PRIu64",\"checked\":%"PRIu64",\"elapsed_ns\":%"PRIu64"}\n",
        cmd, ok ? "true" : "false", e->tx, e->rx, e->tx_bytes, e->rx_bytes, e->again, e->not_up, checked, monotonic_ns() - start);
}
void put64(unsigned char *p, uint64_t n) { for (unsigned k = 0; k < 8; ++k) p[k] = (unsigned char)(n >> (8*k)); }
uint64_t get64(const unsigned char *p) { uint64_t n = 0; for (unsigned k = 0; k < 8; ++k) n |= (uint64_t)p[k] << (8*k); return n; }
