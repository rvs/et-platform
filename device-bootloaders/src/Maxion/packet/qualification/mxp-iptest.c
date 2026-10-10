/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Finite integrity smoke test, NOT a throughput benchmark.
 * Live mode binds only mxp0 and an explicit documentation /32 local IP.
 * --selftest uses AF_UNIX socketpairs only (no interfaces/IPv4/TUN/device).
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
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t stopping;
static uint64_t deadline;
static void stop(int sig) { (void)sig; stopping = 1; }
static uint64_t now_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) { perror("clock_gettime"); exit(1); }
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}
static int error(const char *what) { perror(what); return -1; }
static int ready(int fd, short events)
{
    while (!stopping) {
        uint64_t now = now_ns();
        if (now >= deadline) break;
        uint64_t ms = (deadline - now + 999999) / 1000000;
        struct pollfd p = { .fd = fd, .events = events };
        int rc = poll(&p, 1, (int)(ms > 100 ? 100 : ms));
        if (rc < 0 && errno == EINTR) continue;
        if (rc < 0) return error("poll");
        /* HUP must be consumed by recv to check EOF/data, not blindly retried. */
        if (rc && (p.revents & (events | POLLHUP))) return 0;
        if (rc && (p.revents & (POLLERR | POLLNVAL))) { errno = EIO; return error("poll fault"); }
    }
    errno = stopping ? EINTR : ETIMEDOUT;
    return error("bounded wait");
}
static void pattern(unsigned char *b, unsigned len, unsigned seq)
{
    for (unsigned i = 0; i < len; i++) b[i] = (unsigned char)(seq * 37u + i * 17u + (i >> 8));
}
static int transfer(int fd, unsigned char *b, unsigned len, int tx, int udp)
{
    unsigned done = 0;
    while (done < len) {
        if (ready(fd, tx ? POLLOUT : POLLIN)) return -1;
        ssize_t n = tx ? send(fd, b + done, len - done, MSG_NOSIGNAL)
                       : recv(fd, b + done, len - done, udp ? MSG_TRUNC : 0);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (n <= 0) { if (!n) errno = EPIPE; return error(tx ? "send" : "recv"); }
        if ((size_t)n > len - done || (udp && (unsigned)n != len)) {
            errno = EMSGSIZE; return error("whole UDP datagram length");
        }
        done += (unsigned)n;
        if (udp) break;
    }
    return 0;
}
static int exchange(int fd, int udp, int server, unsigned count, unsigned size, int corrupt)
{
    unsigned char expected[1472], data[1472];
    unsigned checked = 0;
    uint64_t start = now_ns();
    int rc = 1;
    for (unsigned seq = 0; seq < count; seq++) {
        pattern(expected, size, seq);
        if (!server) {
            memcpy(data, expected, size);
            if (corrupt && !seq) data[0] ^= 1;
            if (transfer(fd, data, size, 1, udp)) goto out;
        }
        if (transfer(fd, data, size, 0, udp)) goto out;
        if (memcmp(data, expected, size)) { errno = EILSEQ; error("integrity mismatch"); goto out; }
        if (server && transfer(fd, data, size, 1, udp)) goto out;
        checked++;
    }
    if (!udp) {
        /* Finish both directions and explicitly reject extra stream bytes. */
        if (shutdown(fd, SHUT_WR)) { error("shutdown"); goto out; }
        if (ready(fd, POLLIN)) goto out;
        unsigned char extra;
        ssize_t n = recv(fd, &extra, 1, 0);
        if (n != 0) { errno = EPROTO; error("expected TCP stream EOF"); goto out; }
    }
    rc = 0;
out:
    printf("{\"command\":\"iptest\",\"protocol\":\"%s\",\"role\":\"%s\","
           "\"ok\":%s,\"checked\":%u,\"bytes\":%u,\"size\":%u,\"elapsed_ns\":%" PRIu64 "}\n",
           udp ? "udp" : "tcp", server ? "server" : "client", rc ? "false" : "true",
           checked, checked * size, size, now_ns() - start);
    fflush(stdout);
    return rc;
}
static int selftest(void)
{
    unsigned sizes[] = {1, 64, 1460, 1472};
    for (int udp = 0; udp <= 1; udp++) for (unsigned k = 0; k < 4; k++) {
        int f[2];
        if (socketpair(AF_UNIX, (udp ? SOCK_DGRAM : SOCK_STREAM) | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, f))
            return error("offline socketpair") != 0;
        deadline = now_ns() + UINT64_C(2000000000);
        fflush(NULL);
        pid_t pid = fork();
        if (pid < 0) return error("fork") != 0;
        if (!pid) { close(f[0]); int rc = exchange(f[1], udp, 1, 16, sizes[k], 0); close(f[1]); _exit(rc); }
        close(f[1]);
        int rc = exchange(f[0], udp, 0, 16, sizes[k], 0);
        close(f[0]);
        int status;
        if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) || rc) return 1;
    }
    /* Ensure deterministic corruption is rejected on both kinds of socket. */
    for (int udp = 0; udp <= 1; udp++) {
        int f[2], status;
        if (socketpair(AF_UNIX, (udp ? SOCK_DGRAM : SOCK_STREAM) | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, f))
            return 1;
        deadline = now_ns() + UINT64_C(200000000);
        fflush(NULL);
        pid_t pid = fork();
        if (pid < 0) return 1;
        if (!pid) { close(f[0]); int rc = exchange(f[1], udp, 1, 1, 64, 0); close(f[1]); _exit(rc); }
        close(f[1]);
        int rc = exchange(f[0], udp, 0, 1, 64, 1); close(f[0]);
        if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 1 || rc != 1) return 1;
    }
    {
        int f[2], status;
        if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, f)) return 1;
        deadline = now_ns() + UINT64_C(2000000000);
        fflush(NULL);
        pid_t pid = fork();
        if (pid < 0) return 1;
        if (!pid) { close(f[0]); int rc = exchange(f[1], 1, 1, 1, 64, 0); close(f[1]); _exit(rc); }
        close(f[1]);
        unsigned char data[65];
        pattern(data, sizeof(data), 0);
        int rc = transfer(f[0], data, sizeof(data), 1, 1);
        close(f[0]);
        if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 1 || rc) return 1;
    }
    puts("{\"selftest\":\"AF_UNIX only; 8 positive pairs, 2 corruption pairs, 1 oversized datagram rejection\",\"ok\":true}");
    return 0;
}
static unsigned number(const char *s, unsigned max)
{
    char *end;
    if (!*s || strspn(s, "0123456789") != strlen(s)) return 0;
    errno = 0;
    unsigned long n = strtoul(s, &end, 10);
    return errno || *end || !n || n > max ? 0 : (unsigned)n;
}
int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN); signal(SIGTERM, stop); signal(SIGINT, stop);
    if (argc == 2 && !strcmp(argv[1], "--selftest")) return selftest();
    if (argc == 2 && !strcmp(argv[1], "--help")) {
        puts("mxp-iptest udp|tcp server|client LOCAL_IP COUNT SIZE\n"
             "LOCAL_IP only 192.0.2.1 or 192.0.2.2, peer is the other; mxp0 REQUIRED.\n"
             "COUNT1..64, UDP SIZE1..1472, TCP SIZE1..1460; UDP40001/TCP40002.\n"
             "Explicit bind/SO_BINDTODEVICE mxp0, numeric IPv4, no DNS/wildcard.\n"
             "Refuses PID1/root network namespace before opening an IPv4 socket.\n"
             "UDP connected stop-and-wait with DF; TCP finite echo stream + EOF.\n"
             "60s overall LOCAL-monotonic deadline, guest only after calibration.\n"
             "--selftest: AF_UNIX socketpairs only, no namespace/device/network setup.");
        return 0;
    }
    if (argc != 6 || (strcmp(argv[1], "udp") && strcmp(argv[1], "tcp")) ||
        (strcmp(argv[2], "server") && strcmp(argv[2], "client")) ||
        (strcmp(argv[3], "192.0.2.1") && strcmp(argv[3], "192.0.2.2"))) return 2;
    int udp = !strcmp(argv[1], "udp"), server = !strcmp(argv[2], "server");
    unsigned count = number(argv[4], 64), size = number(argv[5], udp ? 1472 : 1460);
    if (!count || !size) return 2;
    struct stat self, init;
    if (stat("/proc/self/ns/net", &self) || stat("/proc/1/ns/net", &init))
        return error("proc namespace check") != 0;
    if (self.st_dev == init.st_dev && self.st_ino == init.st_ino) {
        fputs("REFUSED: PID1/root network namespace; no IPv4 socket opened\n", stderr);
        return 1;
    }
    deadline = now_ns() + UINT64_C(60000000000);
    int fd = socket(AF_INET, (udp ? SOCK_DGRAM : SOCK_STREAM) | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return error("explicit IPv4 socket") != 0;
    int rc = 1, one = 1, df = IP_PMTUDISC_DO, accepted = -1;
    const char dev[] = "mxp0";
    struct sockaddr_in local = { .sin_family = AF_INET }, peer = { .sin_family = AF_INET };
    inet_pton(AF_INET, argv[3], &local.sin_addr);
    inet_pton(AF_INET, !strcmp(argv[3], "192.0.2.1") ? "192.0.2.2" : "192.0.2.1", &peer.sin_addr);
    peer.sin_port = htons((uint16_t)(udp ? 40001 : 40002));
    local.sin_port = udp || server ? peer.sin_port : 0;
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, dev, sizeof(dev)) ||
        setsockopt(fd, IPPROTO_IP, IP_MTU_DISCOVER, &df, sizeof(df)) ||
        (!udp && setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)))) {
        error("bind device/DF/reuse"); goto out;
    }
    if (!udp) {
        int mss = 1460;
        if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)) ||
            setsockopt(fd, IPPROTO_TCP, TCP_MAXSEG, &mss, sizeof(mss))) {
            error("TCP NODELAY/MAXSEG"); goto out;
        }
    }
    if (bind(fd, (struct sockaddr *)&local, sizeof(local))) { error("explicit local bind"); goto out; }
    if (!udp && server) {
        if (listen(fd, 1)) { error("listen"); goto out; }
        fprintf(stderr, "{\"event\":\"ready\",\"protocol\":\"tcp\",\"local\":\"%s\",\"port\":40002}\n", argv[3]);
        if (ready(fd, POLLIN)) goto out;
        struct sockaddr_in from; socklen_t len = sizeof(from);
        accepted = accept4(fd, (struct sockaddr *)&from, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (accepted < 0) { error("accept"); goto out; }
        if (len != sizeof(from) || from.sin_family != AF_INET || from.sin_addr.s_addr != peer.sin_addr.s_addr) {
            fputs("unexpected TCP peer\n", stderr); goto out;
        }
        rc = exchange(accepted, 0, 1, count, size, 0);
    } else {
        if (connect(fd, (struct sockaddr *)&peer, sizeof(peer))) {
            if (udp || errno != EINPROGRESS) { error("connect"); goto out; }
            if (ready(fd, POLLOUT)) goto out;
            int e; socklen_t len = sizeof(e);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &len)) { error("connect SO_ERROR"); goto out; }
            if (e) { errno = e; error("connect completion"); goto out; }
        }
        if (server) fprintf(stderr, "{\"event\":\"ready\",\"protocol\":\"udp\",\"local\":\"%s\",\"port\":40001}\n", argv[3]);
        rc = exchange(fd, udp, server, count, size, 0);
    }
out:
    if (accepted >= 0) close(accepted);
    close(fd);
    return rc;
}
