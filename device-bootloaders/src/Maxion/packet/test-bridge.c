/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause) */
/* TEST_ONLY: actual bridge + packet_io.c, scripted syscalls and virtual time.
 * Real AF_UNIX socketpairs are used only for endpoint-fd validation. No peer
 * traffic, device/TUN access, network configuration or wall-clock assertions.
 * Nothing in this translation unit is compiled into production binaries. */
#define _GNU_SOURCE
#ifndef MXP_BRIDGE_SOURCE
#define MXP_BRIDGE_SOURCE "mxp-tun.c"
#endif
#define main bridge_main
#include MXP_BRIDGE_SOURCE
#undef main

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "TEST_ONLY %s:%d: %s\n", __func__, __LINE__, #x); \
    exit(99); \
} } while (0)

enum scenario {
    RX, MIXED, RACE, OUT, FULL, PRESSURE, POLL_FAULT, HUP_DATA,
    IO_FAULT, IDLE, POLL_INTERRUPT, POLL_FAILURE, SLEEP_INTERRUPT, STOP
};
static enum scenario scenario;
static int fds[2], side, io_writing, io_errno, io_special;
static short terminal_bit;
static unsigned available[2], received[2], sent[2], high[2];
static int writable[2] = {1, 1};
static unsigned polls, sleeps, armed_rx, poll_out_only, send_order;
static uint64_t now_ns = 1000000000, start_ns, last_poll_ns, last_sleep_end;
static int duplex, unsolicited, read_race, hup_eof;
static unsigned target[2];

static unsigned pending(unsigned source) { return received[source] - sent[1u - source]; }
static unsigned index_fd(int fd) {
    CHECK(fd == fds[0] || fd == fds[1]);
    return fd == fds[0] ? 0u : 1u;
}
static void bytes(unsigned char *b, unsigned source, unsigned seq) {
    for (unsigned i = 0; i < MXP_MAX_PAYLOAD; ++i)
        b[i] = (unsigned char)((i * 73u + seq * 19u + source * 101u) & 255u);
}
static void maybe_finish(void) {
    if (scenario == RX || scenario == MIXED || scenario == RACE || scenario == FULL) {
        if (sent[0] == target[0] && sent[1] == target[1]) stopping = 1;
    } else if (scenario == PRESSURE && sent[1u - (unsigned)side] == 3) {
        stopping = 1;
    }
}

int __wrap_clock_gettime(clockid_t clock, struct timespec *t);
int __wrap_clock_gettime(clockid_t clock, struct timespec *t) {
    CHECK(clock == CLOCK_MONOTONIC);
    now_ns += 1000; /* Every loop consumes deterministic, nonzero virtual time. */
    t->tv_sec = (time_t)(now_ns / 1000000000);
    t->tv_nsec = (long)(now_ns % 1000000000);
    return 0;
}
ssize_t __wrap_recv(int fd, void *buf, size_t cap, int flags);
ssize_t __wrap_recv(int fd, void *buf, size_t cap, int flags) {
    unsigned source = index_fd(fd);
    CHECK(flags == (MSG_TRUNC | MSG_DONTWAIT));
    CHECK(cap == MXP_MAX_PAYLOAD + 1);
    CHECK(pending(source) < QUEUE); /* A full queue must never consume input. */
    if (scenario == IO_FAULT && !io_writing && source == (unsigned)side) {
        if (io_special == 1) return 0; /* EOF */
        if (io_special == 2) { memset(buf, 0, cap); return (ssize_t)cap; }
        if (io_special == 3) return (ssize_t)(cap + 1); /* MSG_TRUNC oversized */
        errno = io_errno; return -1;
    }
    if (hup_eof && source == (unsigned)side && !available[source]) return 0;
    if (read_race && (armed_rx & (1u << source))) {
        read_race = 0;
        armed_rx &= ~(1u << source);
        available[source] = 0;
        errno = EAGAIN; return -1; /* readiness is a hint, not a data guarantee */
    }
    if (!available[source]) { errno = EAGAIN; return -1; }
    bytes(buf, source, received[source]);
    available[source]--;
    received[source]++;
    armed_rx &= ~(1u << source);
    if (pending(source) > high[source]) high[source] = pending(source);
    CHECK(pending(source) <= QUEUE);
    if (scenario == MIXED) writable[0] = 1;
    return MXP_MAX_PAYLOAD;
}
/* Some toolchains emit fortified aliases at -O1 under ASan. Intercept these
 * too, retaining their bounds checks rather than disabling _FORTIFY_SOURCE. */
ssize_t __wrap___recv_chk(int fd, void *buf, size_t cap, size_t buflen, int flags);
ssize_t __wrap___recv_chk(int fd, void *buf, size_t cap, size_t buflen, int flags) {
    CHECK(cap <= buflen);
    return __wrap_recv(fd, buf, cap, flags);
}
ssize_t __wrap_send(int fd, const void *buf, size_t len, int flags);
ssize_t __wrap_send(int fd, const void *buf, size_t len, int flags) {
    unsigned dest = index_fd(fd), source = 1u - dest;
    unsigned char expected[MXP_MAX_PAYLOAD];
    CHECK(flags == (MSG_NOSIGNAL | MSG_DONTWAIT));
    CHECK(len == MXP_MAX_PAYLOAD && pending(source) > 0);
    bytes(expected, source, sent[dest]);
    CHECK(!memcmp(expected, buf, len)); /* exact ordered, whole-packet delivery */
    if (scenario == IO_FAULT && io_writing && dest == (unsigned)side) {
        if (io_special == 1) return 0;
        if (io_special == 2) return (ssize_t)(len - 1);
        errno = io_errno; return -1;
    }
    if (!writable[dest]) {
        errno = scenario == OUT && io_errno ? io_errno : EAGAIN;
        return -1;
    }
    if (scenario == FULL) {
        CHECK(dest == send_order % 2u); /* one flush per direction per turn */
        send_order++;
    }
    sent[dest]++;
    maybe_finish();
    return (ssize_t)len;
}
static void ready(struct pollfd *p, unsigned k, short bits) {
    p[k].revents = bits;
    if ((p[k].events & bits & POLLIN) && available[k]) armed_rx |= 1u << k;
}
int __wrap_poll(struct pollfd *p, nfds_t n, int timeout);
int __wrap_poll(struct pollfd *p, nfds_t n, int timeout) {
    CHECK(n == 2 && timeout == 10);
    CHECK(!armed_rx); /* Prior requested RX was attempted before polling again. */
    for (unsigned k = 0; k < 2; ++k) {
        CHECK(p[k].fd == fds[k] && !p[k].revents);
        short expected = 0;
        if (pending(k) < QUEUE) expected |= POLLIN;
        if (pending(1u - k)) expected |= POLLOUT;
        CHECK(p[k].events == expected);
    }
    polls++;
    CHECK(polls < 100); /* deterministic runaway guard, not a timing benchmark */
    now_ns += 1000;
    last_poll_ns = now_ns;
    if (scenario == IDLE) { now_ns += (uint64_t)timeout * 1000000; return 0; }
    if (scenario == POLL_FAILURE) { errno = EIO; return -1; }
    if (scenario == POLL_INTERRUPT) {
        if (polls == 1) { errno = EINTR; return -1; }
        available[0] = 1; target[1] = 1; scenario = RX;
        ready(p, 0, POLLIN); return 1;
    }
    if (scenario == STOP) { stop(SIGTERM); return 0; }
    if (scenario == POLL_FAULT) {
        if (terminal_bit & POLLIN) available[side] = 1;
        ready(p, (unsigned)side, terminal_bit);
        armed_rx = 0; /* Terminal ERR/NVAL must win even over usable input. */
        return 1;
    }
    if (scenario == HUP_DATA) {
        available[side] = 1; hup_eof = 1;
        ready(p, (unsigned)side, POLLIN | POLLHUP); return 1;
    }
    if (scenario == RX || scenario == RACE) {
        CHECK(polls == 1 || scenario == RACE);
        if (scenario == RACE && polls == 2) {
            available[0] = 1; scenario = MIXED;
            ready(p, 0, POLLOUT);
            poll_out_only++;
            return 1;
        }
        available[side] = 1;
        ready(p, (unsigned)side, POLLIN);
        if (duplex) { available[1u - (unsigned)side] = 1; ready(p, 1u - (unsigned)side, POLLIN); }
        return duplex ? 2 : 1;
    }
    if (scenario == MIXED) {
        CHECK(polls == 1);
        available[0] = 1;
        ready(p, 0, POLLIN | POLLOUT); return 1;
    }
    if (scenario == PRESSURE) {
        CHECK(polls == 1 && pending(1u - (unsigned)side) == QUEUE);
        available[side] = 3;
        ready(p, (unsigned)side, POLLIN | POLLOUT); return 1;
    }
    if (scenario == OUT || scenario == FULL || scenario == SLEEP_INTERRUPT) {
        CHECK(!armed_rx);
        if (polls > 1 && scenario != SLEEP_INTERRUPT)
            CHECK(now_ns >= last_sleep_end);
        ready(p, 0, POLLOUT);
        if (scenario == FULL) {
            CHECK(pending(0) == QUEUE && pending(1) == QUEUE);
            ready(p, 1, POLLOUT);
            if (unsolicited) { p[0].revents |= POLLIN; p[1].revents |= POLLIN; }
        }
        poll_out_only++;
        return scenario == FULL ? 2 : 1;
    }
    CHECK(0);
    return -1;
}
int __wrap___poll_chk(struct pollfd *p, nfds_t n, int timeout, size_t buflen);
int __wrap___poll_chk(struct pollfd *p, nfds_t n, int timeout, size_t buflen) {
    CHECK(n <= buflen / sizeof(*p));
    return __wrap_poll(p, n, timeout);
}
int __wrap_nanosleep(const struct timespec *req, struct timespec *rem);
int __wrap_nanosleep(const struct timespec *req, struct timespec *rem) {
    CHECK(req->tv_sec == 0 && req->tv_nsec == 1000000 && !rem);
    CHECK(!armed_rx); /* Primary regression: no sleep before usable requested RX. */
    CHECK(now_ns == last_poll_ns);
    sleeps++;
    if (scenario == SLEEP_INTERRUPT) {
        stop(SIGTERM); errno = EINTR; return -1;
    }
    now_ns += 1000000;
    last_sleep_end = now_ns;
    if (scenario == FULL && sleeps == 3) writable[0] = writable[1] = 1;
    return 0;
}

static void configure(const char *name) {
    if (!strcmp(name, "rx-packet") || !strcmp(name, "rx-tun") || !strcmp(name, "rx-duplex")) {
        scenario = RX; side = !strcmp(name, "rx-tun"); duplex = !strcmp(name, "rx-duplex");
        target[1u - (unsigned)side] = 1;
        if (duplex) target[side] = 1;
    } else if (!strcmp(name, "mixed-in-out") || !strcmp(name, "readiness-race")) {
        scenario = !strcmp(name, "readiness-race") ? RACE : MIXED;
        read_race = scenario == RACE;
        available[1] = 1; writable[0] = 0; target[0] = target[1] = 1;
    } else if (!strcmp(name, "out-eagain") || !strcmp(name, "out-enotconn")) {
        scenario = OUT; available[1] = 1; writable[0] = 0;
        if (!strcmp(name, "out-enotconn")) io_errno = ENOTCONN;
    } else if (!strcmp(name, "full-duplex") || !strcmp(name, "full-unsolicited-in")) {
        scenario = FULL; unsolicited = !strcmp(name, "full-unsolicited-in");
        available[0] = available[1] = 12; writable[0] = writable[1] = 0;
        target[0] = target[1] = 12;
    } else if (!strcmp(name, "pressure-packet") || !strcmp(name, "pressure-tun")) {
        scenario = PRESSURE; side = !strcmp(name, "pressure-tun");
        available[1u - (unsigned)side] = 12; writable[side] = 0;
    } else if (!strncmp(name, "poll-", 5) &&
               (strstr(name, "-packet") || strstr(name, "-tun"))) {
        scenario = POLL_FAULT; side = strstr(name, "-tun") != NULL;
        if (strstr(name, "-err")) terminal_bit = POLLERR;
        else if (strstr(name, "-nval")) terminal_bit = POLLNVAL;
        else { CHECK(strstr(name, "-hup")); terminal_bit = POLLHUP; }
        if (strstr(name, "-in-")) { terminal_bit |= POLLIN; available[side] = 0; }
    } else if (!strcmp(name, "hup-data-packet") || !strcmp(name, "hup-data-tun")) {
        scenario = HUP_DATA; side = !strcmp(name, "hup-data-tun");
    } else if (!strncmp(name, "read-", 5) || !strncmp(name, "write-", 6)) {
        scenario = IO_FAULT; io_writing = name[0] == 'w';
        side = strstr(name, "-tun") != NULL;
        if (strstr(name, "-eio-")) io_errno = EIO;
        else if (strstr(name, "-enodev-")) io_errno = ENODEV;
        else if (strstr(name, "-emsgsize-")) io_errno = EMSGSIZE;
        else if (strstr(name, "-zero-")) io_special = 1;
        else if (strstr(name, "-partial-") || strstr(name, "-mtu-")) io_special = 2;
        else { CHECK(strstr(name, "-trunc-")); io_special = 3; }
        if (io_writing) available[1u - (unsigned)side] = 1;
    } else if (!strcmp(name, "idle-deadline")) scenario = IDLE;
    else if (!strcmp(name, "poll-eintr")) scenario = POLL_INTERRUPT;
    else if (!strcmp(name, "poll-eio")) scenario = POLL_FAILURE;
    else if (!strcmp(name, "stop-signal")) scenario = STOP;
    else if (!strcmp(name, "sleep-eintr")) {
        scenario = SLEEP_INTERRUPT; available[1] = 1; writable[0] = 0;
    } else CHECK(0);
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    const char *name = argv[1];
    configure(name);
    int pairs[2][2];
    for (unsigned k = 0; k < 2; ++k) {
        CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pairs[k]));
        fds[k] = pairs[k][0];
    }
    char packet_arg[24], tun_arg[24];
    CHECK(snprintf(packet_arg, sizeof(packet_arg), "%d", fds[0]) > 0);
    CHECK(snprintf(tun_arg, sizeof(tun_arg), "%d", fds[1]) > 0);
    char *args[] = {"TEST_ONLY-mxp-tun", "--packet-fd", packet_arg,
                    "--tun-fd", tun_arg, "--duration-ms", "5", NULL};
    start_ns = now_ns;
    int rc = bridge_main(7, args);
    CHECK(!armed_rx);
    if (scenario == POLL_FAULT || scenario == IO_FAULT || scenario == HUP_DATA ||
        scenario == POLL_FAILURE) {
        CHECK(rc == 1 && !sleeps);
        if (scenario == POLL_FAULT) CHECK(!received[0] && !received[1] && polls == 1);
        if (scenario == HUP_DATA) CHECK(received[side] == 1);
    } else {
        CHECK(rc == 0);
        if (scenario == OUT) {
            CHECK(polls == 5 && sleeps == 5 && poll_out_only == 5);
            CHECK(pending(1) == 1 && !sent[0] && !sent[1]);
            CHECK(now_ns - start_ns < 6000000);
        } else if (scenario == FULL) {
            CHECK(polls == 3 && sleeps == 3 && high[0] == QUEUE && high[1] == QUEUE);
            CHECK(sent[0] == 12 && sent[1] == 12 && !pending(0) && !pending(1));
        } else if (scenario == PRESSURE) {
            CHECK(!sleeps && polls == 1 && high[1u - (unsigned)side] == QUEUE);
            CHECK(received[1u - (unsigned)side] == QUEUE && received[side] == 3);
            CHECK(!sent[side] && sent[1u - (unsigned)side] == 3);
        } else if (scenario == IDLE) {
            CHECK(polls == 1 && !sleeps && now_ns - start_ns < 11000000);
        } else if (scenario == SLEEP_INTERRUPT) {
            CHECK(polls == 1 && sleeps == 1 && stopping);
        } else if (scenario == STOP) {
            CHECK(polls == 1 && !sleeps && stopping);
        } else {
            CHECK(sent[0] == target[0] && sent[1] == target[1]);
            CHECK(sleeps == (unsigned)(!strcmp(name, "readiness-race")));
            CHECK(polls == (unsigned)(!strcmp(name, "readiness-race") ||
                                      !strcmp(name, "poll-eintr") ? 2 : 1));
        }
    }
    for (unsigned k = 0; k < 2; ++k) CHECK(!close(pairs[k][1]));
    fprintf(stderr, "PASS TEST_ONLY %s polls=%u sleeps=%u reads=%u/%u writes=%u/%u "
            "high=%u/%u virtual_ns=%"PRIu64"\n", name, polls, sleeps,
            received[0], received[1], sent[0], sent[1], high[0], high[1], now_ns - start_ns);
    return 0;
}
