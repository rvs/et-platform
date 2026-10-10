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
    IO_FAULT, IDLE, POLL_INTERRUPT, POLL_FAILURE, SLEEP_INTERRUPT, STOP, WINDOW, RENEW, SLEEP_RETRY, SLEEP_FAILURE,
    SLEEP_DEADLINE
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
static unsigned active_us = 1000, duration_ms = 5;
static int legacy, explicit_zero, expect_renew, window_kind, retry_done;
static uint64_t window_until, deadline, pause_until;
static unsigned active_polls, idle_polls, renewals, idle_sleeps, active_sleeps;
static uint64_t renew_at;
static int trace_enabled;
static void trace(const char *op, uint64_t value) {
    if (trace_enabled) fprintf(stderr, "TRACE %s %"PRIu64" at %"PRIu64"\n", op, value, now_ns);
}
static uint64_t model_wait(uint64_t normal) {
    uint64_t wait = normal;
    if (now_ns < window_until && wait > window_until - now_ns) wait = window_until - now_ns;
    if (wait > deadline - now_ns) wait = deadline - now_ns;
    return wait;
}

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
    trace("clock", now_ns);
    if (!legacy && expect_renew) {
        window_until = now_ns + 20000000u;
        expect_renew = 0; renewals++;
    }
    t->tv_sec = (time_t)(now_ns / 1000000000);
    t->tv_nsec = (long)(now_ns % 1000000000);
    return 0;
}
ssize_t __wrap_recv(int fd, void *buf, size_t cap, int flags);
ssize_t __wrap_recv(int fd, void *buf, size_t cap, int flags) {
    unsigned source = index_fd(fd);
    trace("recv-attempt", source);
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
    if (!available[source]) {
        errno = scenario == WINDOW && window_kind == 3 ? ENOTCONN :
                scenario == WINDOW && window_kind == 4 ? EINTR : EAGAIN;
        return -1;
    }
    bytes(buf, source, received[source]);
    available[source]--;
    received[source]++; expect_renew = 1; trace("recv", source);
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
    trace("send-attempt", dest);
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
        errno = (scenario == OUT && io_errno) ? io_errno :
                scenario == WINDOW && window_kind == 3 ? ENOTCONN :
                scenario == WINDOW && window_kind == 4 ? EINTR : EAGAIN;
        return -1;
    }
    if (scenario == FULL) {
        CHECK(dest == send_order % 2u); /* one flush per direction per turn */
        send_order++;
    }
    sent[dest]++; expect_renew = 1; trace("send", dest);
    maybe_finish();
    return (ssize_t)len;
}
static void ready(struct pollfd *p, unsigned k, short bits) {
    p[k].revents = bits;
    if ((p[k].events & bits & POLLIN) && available[k]) armed_rx |= 1u << k;
}
static int scripted_poll(struct pollfd *p, nfds_t n, uint64_t timeout) {
    CHECK(n == 2);
    CHECK(!armed_rx); /* Prior requested RX was attempted before polling again. */
    for (unsigned k = 0; k < 2; ++k) {
        CHECK(p[k].fd == fds[k] && !p[k].revents);
        short expected = 0;
        if (pending(k) < QUEUE) expected |= POLLIN;
        if (pending(1u - k)) expected |= POLLOUT;
        CHECK(p[k].events == expected);
    }
    polls++;
    CHECK(polls < 2000); /* deterministic runaway guard, not a timing benchmark */
    now_ns += 1000;
    last_poll_ns = now_ns;
    trace("poll", timeout);
    if (scenario == IDLE) { now_ns += timeout; return 0; }
    if (scenario == WINDOW || scenario == RENEW) {
        if (window_kind == 6) { now_ns += timeout; errno = EINTR; return -1; }
        if (scenario == RENEW && now_ns >= renew_at && !retry_done) {
            retry_done = 1;
            if (window_kind == 5) writable[0] = 1; /* flush-only progress */
            else { available[side] = 1; ready(p, (unsigned)side, POLLIN); return 1; }
        }
        if (window_kind == 2 || window_kind == 4) {
            /* Misleading requested RX and no data must not renew. */
            ready(p, (unsigned)side, POLLIN); return 1;
        }
        if (window_kind == 1 || window_kind == 3 || window_kind == 5) {
            ready(p, 0, POLLOUT); poll_out_only++; return 1;
        }
        now_ns += timeout; return 0;
    }
    if (scenario == POLL_FAILURE) { errno = io_errno ? io_errno : EIO; return -1; }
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
    if (scenario == OUT || scenario == FULL || scenario == SLEEP_INTERRUPT || scenario == SLEEP_RETRY ||
        scenario == SLEEP_FAILURE || scenario == SLEEP_DEADLINE) {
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
int __wrap_poll(struct pollfd *p, nfds_t n, int timeout);
int __wrap_poll(struct pollfd *p, nfds_t n, int timeout) {
    CHECK(legacy && timeout == 10);
    return scripted_poll(p, n, (uint64_t)timeout * 1000000u);
}
int __wrap_ppoll(struct pollfd *p, nfds_t n, const struct timespec *timeout, const sigset_t *mask);
int __wrap_ppoll(struct pollfd *p, nfds_t n, const struct timespec *timeout, const sigset_t *mask) {
    CHECK(!legacy && timeout && !mask && now_ns < deadline);
    CHECK(timeout->tv_sec == 0 && timeout->tv_nsec > 0);
    uint64_t want = model_wait(now_ns < window_until ? (uint64_t)active_us * 1000u : 10000000u);
    CHECK((uint64_t)timeout->tv_nsec == want); /* exact sub-ms and deadline/window clamps */
    if (now_ns < window_until) active_polls++; else idle_polls++;
    int r = scripted_poll(p, n, want);
    if (scenario == SLEEP_DEADLINE) now_ns = deadline - 40000u;
    return r;
}
int __wrap___ppoll_chk(struct pollfd *p, nfds_t n, const struct timespec *timeout,
                      const sigset_t *mask, size_t buflen);
int __wrap___ppoll_chk(struct pollfd *p, nfds_t n, const struct timespec *timeout,
                      const sigset_t *mask, size_t buflen) {
    CHECK(n <= buflen / sizeof(*p));
    return __wrap_ppoll(p, n, timeout, mask);
}
int __wrap___poll_chk(struct pollfd *p, nfds_t n, int timeout, size_t buflen);
int __wrap___poll_chk(struct pollfd *p, nfds_t n, int timeout, size_t buflen) {
    CHECK(n <= buflen / sizeof(*p));
    return __wrap_poll(p, n, timeout);
}
int __wrap_nanosleep(const struct timespec *req, struct timespec *rem);
int __wrap_nanosleep(const struct timespec *req, struct timespec *rem) {
    CHECK(req->tv_sec == 0 && req->tv_nsec > 0 && !rem);
    if (legacy) {
        CHECK(req->tv_nsec == 1000000 && now_ns == last_poll_ns);
    } else {
        CHECK(!armed_rx); /* opt-in RX has no intervening sleep */
        CHECK(now_ns < deadline);
        if (!pause_until) {
            /* Independently derive the permitted absolute pause endpoint. */
            uint64_t selected_at = now_ns;
            uint64_t wait = selected_at < window_until ? (uint64_t)active_us * 1000u : 1000000u;
            if (selected_at < window_until && wait > window_until - selected_at)
                wait = window_until - selected_at;
            if (wait > deadline - now_ns) wait = deadline - now_ns;
            pause_until = now_ns + wait;
            if (selected_at < window_until) active_sleeps++; else idle_sleeps++;
        }
        CHECK((uint64_t)req->tv_nsec == pause_until - now_ns);
    }
    sleeps++; trace("sleep", (uint64_t)req->tv_nsec);
    if (scenario == SLEEP_INTERRUPT) {
        stop(SIGTERM); errno = EINTR; return -1;
    }
    if (scenario == SLEEP_FAILURE) { errno = io_errno ? io_errno : EIO; return -1; }
    if (scenario == SLEEP_DEADLINE && window_kind == 1) {
        now_ns += (uint64_t)req->tv_nsec; errno = EINTR; return -1;
    }
    if (scenario == SLEEP_RETRY && !retry_done) {
        retry_done = 1; now_ns += (uint64_t)req->tv_nsec / 2u;
        errno = EINTR; return -1;
    }
    now_ns += (uint64_t)req->tv_nsec;
    last_sleep_end = now_ns; pause_until = 0;
    if (scenario == SLEEP_RETRY) stopping = 1;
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
    else if (!strcmp(name, "poll-eio") || !strcmp(name, "poll-enosys")) {
        scenario = POLL_FAILURE;
        if (!strcmp(name, "poll-enosys")) io_errno = ENOSYS;
    }
    else if (!strcmp(name, "stop-signal")) scenario = STOP;
    else if (!strcmp(name, "sleep-eintr")) {
        scenario = SLEEP_INTERRUPT; available[1] = 1; writable[0] = 0;
    } else if (!strcmp(name, "sleep-retry") || !strcmp(name, "sleep-fault") ||
               !strcmp(name, "sleep-deadline") || !strcmp(name, "sleep-enosys") ||
               !strcmp(name, "sleep-interrupted-deadline")) {
        scenario = !strcmp(name, "sleep-retry") ? SLEEP_RETRY :
                   (!strcmp(name, "sleep-fault") || !strcmp(name, "sleep-enosys")) ? SLEEP_FAILURE : SLEEP_DEADLINE;
        if (!strcmp(name, "sleep-enosys")) io_errno = ENOSYS;
        if (!strcmp(name, "sleep-interrupted-deadline")) window_kind = 1;
        available[1] = 1; writable[0] = 0;
    } else if (!strncmp(name, "window-", 7) || !strncmp(name, "renew-", 6)) {
        scenario = name[0] == 'w' ? WINDOW : RENEW; duration_ms = 65;
        available[1] = 1;
        if (strstr(name, "ppoll")) window_kind = 6;
        else if (strstr(name, "out")) window_kind = 1;
        else if (strstr(name, "race")) window_kind = 2;
        else if (strstr(name, "enotconn")) window_kind = 3;
        else if (strstr(name, "eintr")) window_kind = 4;
        else if (strstr(name, "flush")) window_kind = 5;
        if (window_kind == 1 || window_kind == 3 || window_kind == 5) writable[0] = 0;
        renew_at = now_ns + (strstr(name, "idle") ? 35000000u : 15000000u);
        if (strstr(name, "tun")) side = 1;
    } else CHECK(0);
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    const char *name = argv[1];
    if (!strncmp(name, "default-", 8)) { legacy = 1; name += 8; }
    if (!strncmp(name, "zero-", 5)) { legacy = explicit_zero = 1; name += 5; }
    if (!strncmp(name, "n50-", 4)) { active_us = 50; name += 4; }
    if (!strncmp(name, "n100-", 5)) { active_us = 100; name += 5; }
    if (!strncmp(name, "n250-", 5)) { active_us = 250; name += 5; }
    if (!strncmp(name, "n10000-", 7)) { active_us = 10000; name += 7; }
    trace_enabled = legacy;
    configure(name);
    int pairs[2][2];
    for (unsigned k = 0; k < 2; ++k) {
        CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pairs[k]));
        fds[k] = pairs[k][0];
    }
    char packet_arg[24], tun_arg[24];
    CHECK(snprintf(packet_arg, sizeof(packet_arg), "%d", fds[0]) > 0);
    CHECK(snprintf(tun_arg, sizeof(tun_arg), "%d", fds[1]) > 0);
    char duration_arg[24], active_arg[24];
    CHECK(snprintf(duration_arg, sizeof(duration_arg), "%u", duration_ms) > 0);
    CHECK(snprintf(active_arg, sizeof(active_arg), "%u", explicit_zero ? 0 : active_us) > 0);
    char *args[] = {"TEST_ONLY-mxp-tun", "--packet-fd", packet_arg,
                    "--tun-fd", tun_arg, "--duration-ms", duration_arg,
                    "--active-poll-us", active_arg, NULL};
    if (legacy && !explicit_zero) args[7] = NULL;
    start_ns = now_ns; deadline = start_ns + 1000u + (uint64_t)duration_ms * 1000000u;
    int rc = bridge_main(legacy && !explicit_zero ? 7 : 9, args);
    CHECK(!armed_rx);
    if (scenario == POLL_FAULT || scenario == IO_FAULT || scenario == HUP_DATA ||
        scenario == POLL_FAILURE || scenario == SLEEP_FAILURE) {
        CHECK(rc == 1);
        CHECK(sleeps == (unsigned)(scenario == SLEEP_FAILURE || (legacy && scenario == HUP_DATA)));
        if (scenario == POLL_FAULT) CHECK(!received[0] && !received[1] && polls == 1);
        if (scenario == HUP_DATA) CHECK(received[side] == 1);
    } else {
        CHECK(rc == 0);
        if (scenario == OUT) {
            CHECK(polls == sleeps && polls == poll_out_only && polls > 0);
            if (active_us == 1000 || legacy) CHECK(polls == 5);
            CHECK(pending(1) == 1 && !sent[0] && !sent[1]);
            CHECK(now_ns - start_ns < 6000000);
        } else if (scenario == FULL) {
            CHECK(polls == 3 && sleeps == 3 && high[0] == QUEUE && high[1] == QUEUE);
            CHECK(sent[0] == 12 && sent[1] == 12 && !pending(0) && !pending(1));
        } else if (scenario == PRESSURE) {
            CHECK(sleeps == (unsigned)legacy && polls == 1 && high[1u - (unsigned)side] == QUEUE);
            CHECK(received[1u - (unsigned)side] == QUEUE && received[side] == 3);
            CHECK(!sent[side] && sent[1u - (unsigned)side] == 3);
        } else if (scenario == IDLE) {
            CHECK(polls == 1 && !sleeps && now_ns - start_ns < 11000000);
        } else if (scenario == WINDOW || scenario == RENEW) {
            CHECK(active_polls > 0 && idle_polls > 0);
            CHECK(renewals == (unsigned)(window_kind == 5 ? 2 :
                  scenario == RENEW ? 4 : window_kind == 1 || window_kind == 3 ? 1 : 2));
            CHECK(now_ns >= deadline && now_ns - deadline < 5000u);
            if (window_kind == 1 || window_kind == 3 || window_kind == 5)
                CHECK(active_sleeps > 0 && idle_sleeps > 0 && sleeps == poll_out_only);
            else if (window_kind == 2 || window_kind == 4)
                CHECK(sleeps > 0 && active_sleeps > 0 && idle_sleeps > 0);
            else CHECK(!sleeps);
        } else if (scenario == SLEEP_RETRY) {
            CHECK(polls == 1 && sleeps == 2 && stopping && retry_done);
        } else if (scenario == SLEEP_DEADLINE) {
            CHECK(polls == 1 && sleeps == 1 && now_ns >= deadline);
        } else if (scenario == SLEEP_INTERRUPT) {
            CHECK(polls == 1 && sleeps == 1 && stopping);
        } else if (scenario == STOP) {
            CHECK(polls == 1 && !sleeps && stopping);
        } else {
            CHECK(sent[0] == target[0] && sent[1] == target[1]);
            CHECK(sleeps == (unsigned)(!strcmp(name, "readiness-race")) *
                  (unsigned)(legacy ? 1 : 2) + (unsigned)legacy);
            CHECK(polls == (unsigned)(!strcmp(name, "readiness-race") ||
                                      !strcmp(name, "poll-eintr") ? 2 : 1));
        }
    }
    if (!legacy) CHECK(now_ns <= deadline + 5000u);
    for (unsigned k = 0; k < 2; ++k) CHECK(!close(pairs[k][1]));
    fprintf(stderr, "PASS TEST_ONLY %s polls=%u sleeps=%u reads=%u/%u writes=%u/%u "
            "high=%u/%u virtual_ns=%"PRIu64"\n", name, polls, sleeps,
            received[0], received[1], sent[0], sent[1], high[0], high[1], now_ns - start_ns);
    return 0;
}
