/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause) */
#define _GNU_SOURCE
#include "packet_io.h"
#include "bootstrap.h"
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void help(void) {
    puts("mxpctl COMMAND (--device PATH | --fd N | --unix PATH) [options]\n"
         "  status          GET_INFO JSON; usable before session UP\n"
         "  quiesce         explicit one-way QUIESCE, then GET_INFO receipt on SAME fd\n"
         "  raw-time        GET_INFO raw CSR_TIME + valid flag JSON\n"
         "  bootstrap       LIVE pristine HOST OFFER GET_INFO -> private DTS (--device only)\n"
         "                  --output NEWFILE required; fresh secret32-byte rng-seed\n"
         "  echo            whole-packet echo server (bounded one-packet pending)\n"
         "  sweep           deterministic binary echo integrity, lengths1..1500\n"
         "  burst           pipelined binary echo integrity/backpressure test\n"
         "  send            send raw input chunks, no framing/automatic EOF packet\n"
         "  recv            receive raw packets to output, exact --bytes required\n"
         "  file-echo       input chunks echoed/verified; optional output copy\n"
         "  timer           optional diagnostic RTT/raw-tick samples (echo --timer)\n"
         "Options: --timeout-ms N (total local CLOCK_MONOTONIC deadline, default10000)\n"
         "  --count N (echo/burst/timer default1; sweep passes default1)\n"
         "  --length N (send/file-echo/burst max1500, default1500)\n"
         "  --window N (burst in-flight bound1..64, default32)\n"
         "  --stall-ms N (burst initially defers RX; default0)\n"
         "  --require-backpressure (burst requires a TX EAGAIN)\n"
         "  --input FILE (- stdin), --output FILE (- stdout), --bytes N\n"
         "  --timer (echo: recognize explicit MXPTIME1 diagnostic request)\n"
         "  --interval-ms N (timer: host spacing between samples; default0)\n"
         "No implicit device, attach/reset, hardware/network configuration or frequency guess.\n"
         "Binary output goes to FILE/stdout; transfer summary goes to stderr.\n"
         "--fd expects exclusive whole-packet fd (or AF_UNIX SOCK_SEQPACKET mock).\n"
         "Help and local builds/tests never open hardware or /dev/net/tun.");
}
static int check_deadline(uint64_t end) {
    if (monotonic_ns() < end) return 0;
    errno = ETIMEDOUT; return fail("local CLOCK_MONOTONIC deadline");
}
static int send_wait(struct endpoint *e, const void *p, size_t n, uint64_t end) {
    for (;;) {
        int r;
        if (check_deadline(end)) return -1;
        r = packet_write(e, p, n);
        if (r) return r < 0 ? -1 : 0;
        if (packet_wait(e, POLLOUT, end, 1)) return -1;
    }
}
static int recv_wait(struct endpoint *e, void *p, size_t *n, uint64_t end) {
    for (;;) {
        int r;
        if (check_deadline(end)) return -1;
        r = packet_read(e, p, MXP_MAX_PAYLOAD, n);
        if (r) return r < 0 ? -1 : 0;
        if (packet_wait(e, POLLIN, end, 1)) return -1;
    }
}
/* No printable-only special cases: includes NUL, high-bit bytes, odd lengths.
 * Length1..7 cannot encode an identity, but full byte-for-byte comparison still
 * detects corruption. No protocol header is stolen from the length1 payload. */
static void pattern(unsigned char *p, size_t n, uint64_t seq) {
    uint64_t x = seq ^ ((uint64_t)n << 32) ^ UINT64_C(0xd1b54a32d192ed03);
    for (size_t i = 0; i < n; ++i) {
        x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
        p[i] = (unsigned char)((x * UINT64_C(2685821657736338717)) >> 56);
    }
    /* Long packets explicitly include LE identity and all byte values. */
    if (n >= 8) put64(p, seq);
    for (size_t i = 8; i < n && i < 264; ++i) p[i] = (unsigned char)(i - 8);
}
static int compare(const void *want, size_t wn, const void *got, size_t gn, uint64_t seq) {
    if (wn == gn && !memcmp(want, got, wn)) return 0;
    fprintf(stderr, "integrity mismatch seq=%"PRIu64" expected_len=%zu got_len=%zu\n", seq, wn, gn);
    errno = EILSEQ; return -1;
}
static int sweep(struct endpoint *e, uint64_t passes, uint64_t end) {
    unsigned char a[MXP_MAX_PAYLOAD], b[MXP_MAX_PAYLOAD]; size_t n; uint64_t seq = 0;
    for (uint64_t pass = 0; pass < passes; ++pass) for (size_t len = 1; len <= MXP_MAX_PAYLOAD; ++len) {
        pattern(a, len, seq);
        if (send_wait(e, a, len, end) || recv_wait(e, b, &n, end) || compare(a, len, b, n, seq)) return -1;
        ++seq;
    }
    return 0;
}
static int burst(struct endpoint *e, uint64_t count, size_t len, unsigned window,
                 unsigned stall_ms, int require_full, uint64_t end) {
    unsigned char a[MXP_MAX_PAYLOAD], b[MXP_MAX_PAYLOAD];
    uint64_t sent = 0, received = 0, full = 0, rx_after = monotonic_ns() + (uint64_t)stall_ms * 1000000;
    while (received < count) {
        int progress = 0, r; size_t n;
        if (check_deadline(end)) return -1;
        /* Drain RX even while TX full (except explicit finite stall test). */
        if (monotonic_ns() >= rx_after) while (received < sent) {
            r = packet_read(e, b, sizeof(b), &n); if (r < 0) return -1; if (!r) break;
            pattern(a, len, received);
            if (compare(a, len, b, n, received)) return -1;
            received++; progress = 1;
        }
        if (sent < count && sent - received < window) {
            pattern(a, len, sent); r = packet_write(e, a, len);
            if (r < 0) return -1;
            if (r) { sent++; progress = 1; } else if (errno == EAGAIN || errno == EWOULDBLOCK) full++;
        }
        if (!progress) {
            short events = monotonic_ns() >= rx_after ? POLLIN : 0;
            if (sent < count && sent - received < window) events |= POLLOUT;
            if (packet_wait(e, events, end, 1)) return -1;
        }
    }
    if (require_full && !full) { errno = ENOBUFS; return fail("no TX backpressure observed (increase stall/window)"); }
    fprintf(stderr, "burst tx_eagain=%"PRIu64"\n", full);
    return 0;
}
static const unsigned char timer_magic[8] = { 'M','X','P','T','I','M','E','1' };
static int echo(struct endpoint *e, uint64_t count, int timer, uint64_t end) {
    unsigned char buf[MXP_MAX_PAYLOAD]; size_t n;
    for (uint64_t k = 0; k < count; ++k) {
        if (recv_wait(e, buf, &n, end)) return -1;
        if (timer && n == 16 && !memcmp(buf, timer_magic, 8)) {
            struct mxp_info info;
            /* First operation after receiving request: sample driver CSR_TIME.
             * Do not replace an unsupported sample with a guessed clock. */
            if (info_read(e, &info)) return -1;
            put64(buf + 16, info.flags & MXP_INFO_RAW_TIME_VALID);
            put64(buf + 24, info.raw_time); n = 32;
        }
        if (send_wait(e, buf, n, end)) return -1;
    }
    return 0;
}
static int timer_test(struct endpoint *e, uint64_t count, unsigned interval_ms, uint64_t end) {
    unsigned char req[16], reply[MXP_MAX_PAYLOAD]; size_t n;
    memcpy(req, timer_magic, 8);
    for (uint64_t k = 0; k < count; ++k) {
        uint64_t before, after, valid, ticks;
        put64(req + 8, k); before = monotonic_ns();
        if (send_wait(e, req, sizeof(req), end) || recv_wait(e, reply, &n, end)) return -1;
        after = monotonic_ns();
        if (n != 32 || memcmp(req, reply, sizeof(req))) { errno = EPROTO; return fail("timer reply (server must use echo --timer)"); }
        valid = get64(reply + 16); ticks = get64(reply + 24);
        if (valid > 1) { errno = EPROTO; return fail("timer valid flag"); }
        printf("{\"sample\":%"PRIu64",\"host_send_ns\":%"PRIu64",\"host_recv_ns\":%"PRIu64",\"rtt_ns\":%"PRIu64",\"raw_time_valid\":%s,\"raw_time\":%"PRIu64"}\n",
            k, before, after, after - before, valid ? "true" : "false", ticks);
        if (!valid) { errno = ENODATA; return fail("guest raw timer unavailable"); }
        if (k + 1 < count) {
            uint64_t next = monotonic_ns() + (uint64_t)interval_ms * 1000000;
            for (;;) {
                uint64_t now = monotonic_ns();
                if (now >= next) break;
                if (now >= end) { errno = ETIMEDOUT; return fail("local timer interval deadline"); }
                uint64_t remaining = (next < end ? next : end) - now;
                int ms = (int)((remaining + 999999) / 1000000);
                if (ms > 10) ms = 10;
                if (poll(NULL, 0, ms) < 0 && errno != EINTR) return fail("timer interval");
            }
        }
    }
    return 0;
}
/* Input/output file readiness uses the clock of the machine running this tool.
 * Guest deadlines remain provisional until guest DT timebase calibration. stdin and
 * stdout are explicitly requested: O_NONBLOCK is applied to inherited streams. */
static int stream_open(const char *name, int writing) {
    int fd;
    if (!strcmp(name, "-")) fd = writing ? STDOUT_FILENO : STDIN_FILENO;
    else fd = open(name, writing ? O_WRONLY | O_CREAT | O_TRUNC | O_NONBLOCK | O_CLOEXEC : O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0) return fail("open stream");
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK)) return fail("nonblocking stream");
    return fd;
}
static int stream_wait(int fd, short events, uint64_t end) {
    struct pollfd p = { .fd = fd, .events = events };
    if (check_deadline(end)) return -1;
    int r = poll(&p, 1, 10);
    if (r < 0 && errno != EINTR) return fail("poll stream");
    if (r > 0 && (p.revents & (POLLERR | POLLNVAL))) { errno = EIO; return fail("stream poll error"); }
    return 0;
}
static ssize_t stream_read(int fd, void *buf, size_t len, uint64_t end) {
    for (;;) {
        if (check_deadline(end)) return -1;
        ssize_t n = read(fd, buf, len);
        if (n >= 0) return n;
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return fail("read input");
        if (stream_wait(fd, POLLIN, end)) return -1;
    }
}
static int stream_write(int fd, const void *buf, size_t len, uint64_t end) {
    const unsigned char *p = buf;
    while (len) {
        if (check_deadline(end)) return -1;
        ssize_t n = write(fd, p, len);
        if (n > 0) { p += n; len -= (size_t)n; }
        else if (n == 0) { errno = EIO; return fail("zero stream write"); }
        else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) { if (stream_wait(fd, POLLOUT, end)) return -1; }
        else return fail("write output");
    }
    return 0;
}
static int transfer(struct endpoint *e, const char *cmd, const char *input, const char *output,
                    size_t length, uint64_t bytes, uint64_t end) {
    unsigned char a[MXP_MAX_PAYLOAD], b[MXP_MAX_PAYLOAD];
    int in = -1, out = -1, rc = -1; uint64_t done = 0;
    if (strcmp(cmd, "recv")) { in = stream_open(input ? input : "-", 0); if (in < 0) return -1; }
    if (!strcmp(cmd, "recv") || output) { out = stream_open(output ? output : "-", 1); if (out < 0) goto cleanup; }
    for (;;) {
        size_t n;
        if (!strcmp(cmd, "recv")) {
            if (done == bytes) break;
            if (recv_wait(e, a, &n, end)) goto cleanup;
            if (n > bytes - done) { errno = EMSGSIZE; fail("receive exceeds --bytes (whole packet not truncated)"); goto cleanup; }
        } else {
            ssize_t r = stream_read(in, a, length, end); if (r < 0) goto cleanup; if (!r) break; n = (size_t)r;
            if (send_wait(e, a, n, end)) goto cleanup;
            if (!strcmp(cmd, "file-echo")) {
                size_t bn;
                if (recv_wait(e, b, &bn, end) || compare(a, n, b, bn, done)) goto cleanup;
            }
        }
        if (out >= 0 && stream_write(out, a, n, end)) goto cleanup;
        done += n;
    }
    fprintf(stderr, "transfer bytes=%"PRIu64"\n", done); rc = 0;
cleanup:
    if (in > STDERR_FILENO) close(in);
    if (out > STDERR_FILENO) close(out);
    return rc;
}
int main(int argc, char **argv) {
    const char *device = NULL, *unix_path = NULL, *input = NULL, *output = NULL, *cmd;
    int fd = -1, timer = 0, require_full = 0, have_bytes = 0, ch, rc, bootstrap_extra = 0;
    uint64_t count = 1, bytes = 0, start, end; unsigned timeout = 10000, length = 1500, window = 32, stall = 0, interval = 0;
    struct endpoint e; struct mxp_info info;
    static const struct option opts[] = {
        {"device",1,0,'d'}, {"fd",1,0,'f'}, {"unix",1,0,'u'}, {"timeout-ms",1,0,'t'},
        {"count",1,0,'c'}, {"length",1,0,'l'}, {"window",1,0,'w'}, {"stall-ms",1,0,'s'},
        {"require-backpressure",0,0,'b'}, {"input",1,0,'i'}, {"output",1,0,'o'},
        {"bytes",1,0,'n'}, {"timer",0,0,'r'}, {"interval-ms",1,0,'a'}, {"help",0,0,'h'}, {0,0,0,0} };
    if (argc < 2 || !strcmp(argv[1], "--help") || !strcmp(argv[1], "help")) { help(); return 0; }
    cmd = argv[1]; optind = 2;
    while ((ch = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        if (ch != 'd' && ch != 'o' && ch != 't' && ch != 'h') bootstrap_extra = 1;
        switch (ch) {
        case 'd': device = optarg; break;
        case 'u': unix_path = optarg; break;
        case 'f': fd = (int)parse_number(optarg, 0, INT_MAX); break;
        case 't': timeout = (unsigned)parse_number(optarg, 1, 3600000); break;
        case 'c': count = parse_number(optarg, 1, 1000000000); break;
        case 'l': length = (unsigned)parse_number(optarg, 1, MXP_MAX_PAYLOAD); break;
        case 'w': window = (unsigned)parse_number(optarg, 1, 64); break;
        case 's': stall = (unsigned)parse_number(optarg, 0, 3600000); break;
        case 'b': require_full = 1; break;
        case 'i': input = optarg; break;
        case 'o': output = optarg; break;
        case 'n': bytes = parse_number(optarg, 0, UINT64_MAX); have_bytes = 1; break;
        case 'r': timer = 1; break;
        case 'a': interval = (unsigned)parse_number(optarg, 0, 3600000); break;
        case 'h': help(); return 0;
        default: return 2;
        }
    }
    if (optind != argc || (strcmp(cmd,"status") && strcmp(cmd,"raw-time") && strcmp(cmd,"echo") &&
        strcmp(cmd,"sweep") && strcmp(cmd,"burst") && strcmp(cmd,"send") && strcmp(cmd,"recv") &&
        strcmp(cmd,"file-echo") && strcmp(cmd,"timer") && strcmp(cmd,"bootstrap") && strcmp(cmd,"quiesce"))) { help(); return 2; }
    if (!strcmp(cmd, "bootstrap") && (bootstrap_extra || !device || !*device || !output ||
        !*output || !strcmp(output, "-") || fd >= 0 || unix_path || input)) {
        fprintf(stderr, "bootstrap requires only --device PATH --output NEWFILE [--timeout-ms N]; no JSON/fd/socket/test bypass\n");
        return 2;
    }
    if (!strcmp(cmd, "recv") && !have_bytes) { fprintf(stderr, "recv requires --bytes (no implicit EOF protocol)\n"); return 2; }
    if (!strcmp(cmd, "burst") && stall >= timeout) { fprintf(stderr, "stall must be shorter than timeout\n"); return 2; }
    signal(SIGPIPE, SIG_IGN);
    start = monotonic_ns(); end = start + (uint64_t)timeout * 1000000;
    if (endpoint_open(&e, device, unix_path, fd)) return 1;
    if (!strcmp(cmd, "bootstrap")) {
        rc = bootstrap_produce(&e, output, end);
    } else if (!strcmp(cmd, "quiesce")) {
        /* Explicit one-way driver shutdown only. Never reset/reopen/clear and
         * never issue this ioctl implicitly on ordinary command/fd close. */
        rc = ioctl(e.fd, MXP_IOC_QUIESCE);
        if (rc) fail("QUIESCE failed; shutdown may be partial/complete, no automatic retry or recovery");
        else {
            rc = info_read(&e, &info);
            if (!rc) info_json_quiesce(&info);
            else fprintf(stderr, "GET_INFO after QUIESCE failed; local shutdown may already be complete, no rollback\n");
        }
    } else if (!strcmp(cmd, "status") || !strcmp(cmd, "raw-time")) {
        rc = info_read(&e, &info); if (!rc) info_json(&info);
        if (!rc && !strcmp(cmd, "raw-time") && !(info.flags & MXP_INFO_RAW_TIME_VALID)) {
            fprintf(stderr, "raw_time flag invalid: host or unavailable guest sample\n"); rc = -1;
        }
    } else {
        if (!strcmp(cmd, "echo")) rc = echo(&e, count, timer, end);
        else if (!strcmp(cmd, "sweep")) rc = sweep(&e, count, end);
        else if (!strcmp(cmd, "burst")) rc = burst(&e, count, length, window, stall, require_full, end);
        else if (!strcmp(cmd, "timer")) rc = timer_test(&e, count, interval, end);
        else rc = transfer(&e, cmd, input, output, length, bytes, end);
        /* Keep payload/sample stdout uncontaminated; only verified clients
         * report checked packets (echo/recv don't claim integrity checking). */
        FILE *summary = (!strcmp(cmd, "timer") || !strcmp(cmd, "send") || !strcmp(cmd, "recv") ||
                         !strcmp(cmd, "file-echo")) ? stderr : stdout;
        int verifies = !strcmp(cmd, "sweep") || !strcmp(cmd, "burst") ||
                       !strcmp(cmd, "file-echo") || !strcmp(cmd, "timer");
        result_json(summary, cmd, &e, start, !rc, verifies ? e.rx : 0);
    }
    close(e.fd); return rc ? 1 : 0;
}
