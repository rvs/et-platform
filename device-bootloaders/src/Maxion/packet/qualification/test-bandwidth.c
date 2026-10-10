/* TEST ONLY: includes the production state machine. AF_UNIX only. No /dev,
 * TUN, namespace changes, AF_INET, hardware, or live main invocation. */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <transports/mxpacket/uapi.h>
#define SLOTS 4096
struct fixture {
    int server, fault, fired, info_calls, info_fault, post_fault, final_delayed;
    uint64_t final_delay_ns;
    unsigned calls_in, calls_out;
    uint64_t partial_in, partial_out, eagain_in, eagain_out, eintr;
};
static struct fixture fix[SLOTS];
static ssize_t test_input(int fd, void *p, size_t n, int raw);
static ssize_t test_output(int fd, const void *p, size_t n, int raw);
static int test_info(int fd, struct mxp_info *i);
#define BW_TEST_ONLY 1
#define main production_main_not_run
#include "mxp-bandwidth.c"
#undef main

/* faults: 1 corruption, 2 bad offset, 3 wrong role, 4 wrong mode,
 * 5 wrong run id, 6 wrong total, 7 premature DONE, 8 raw oversize,
 * 9 short raw write, 10 bad magic, 11 delayed peer/no RX,
 * 12 READY wrong type, 13 DONE wrong receive count, 14 bad payload len,
 * 15 duplicate DATA offset on second packet, 16 skipped offset,
 * 17 appended trailing byte after FINAL, 18 truncated raw packet. */
static ssize_t test_input(int fd, void *p, size_t n, int raw)
{
    struct fixture *f = &fix[fd];
    f->calls_in++;
    if (f->fault == 11) { errno = EAGAIN; f->eagain_in++; return -1; }
    if (f->calls_in % 79u == 0) { errno = EINTR; f->eintr++; return -1; }
    if (f->calls_in % 31u == 0) { errno = EAGAIN; f->eagain_in++; return -1; }
    size_t cap = n <= HDR ? 7u : 509u;
    size_t limited = raw ? n : (n < cap ? n : cap);
    ssize_t r = recv(fd, p, limited, raw ? MSG_TRUNC : 0);
    if (r > 0 && (size_t)r < n && !raw) f->partial_in++;
    if (r < 0 && errno == EAGAIN) f->eagain_in++;
    return r;
}
static ssize_t test_output(int fd, const void *p, size_t n, int raw)
{
    struct fixture *f = &fix[fd];
    f->calls_out++;
    if (f->calls_out % 97u == 0) { errno = EINTR; f->eintr++; return -1; }
    if (f->calls_out % 37u == 0) { errno = EAGAIN; f->eagain_out++; return -1; }
    unsigned char copy[FRAME_MAX + 1];
    int mutated = 0;
    if (n >= HDR && !memcmp(p, "MXPBW001", 8) && !f->fired) {
        unsigned type = get32((const unsigned char *)p + 8);
        if (type == FINAL && f->final_delay_ns && !f->final_delayed) {
            struct timespec delay = { .tv_nsec = (long)f->final_delay_ns };
            if (nanosleep(&delay, NULL)) return -1;
            f->final_delayed = 1;
        }
        int fire = (type == DATA && f->fault >= 1 && f->fault <= 10) ||
                   (type == READY && f->fault == 12) || (type == DONE && f->fault == 13) ||
                   (type == DATA && f->fault >= 14 && f->fault <= 16) ||
                   (type == FINAL && f->fault == 17) || (type == DATA && f->fault == 18);
        if (f->fault == 15 && !get64((const unsigned char *)p + 24)) fire = 0;
        if (fire) {
            memcpy(copy, p, n); p = copy; f->fired = 1; mutated = 1;
            switch (f->fault) {
            case 1: copy[HDR] ^= 1; break;
            case 2: put64(copy + 24, UINT64_MAX); break;
            case 3: put32(copy + 36, (unsigned)!f->server); break;
            case 4: put32(copy + 12, 99); break;
            case 5: put64(copy + 40, 123); break;
            case 6: put64(copy + 16, 1); break;
            case 7: put32(copy + 8, DONE); put32(copy + 32, 0); n = HDR; break;
            case 8: copy[n++] = 0; break;
            case 9: return (ssize_t)n - 1;
            case 10: copy[0] ^= 1; break;
            case 12: put32(copy + 8, GO); break;
            case 13: put64(copy + 24, UINT64_MAX); break;
            case 14: put32(copy + 32, STREAM_CHUNK + 1); break;
            case 15: put64(copy + 24, 0); break;
            case 16: put64(copy + 24, RAW_MAX - HDR); break;
            case 17: copy[n++] = 0; break;
            case 18: n--; break;
            default: break;
            }
        }
    }
    size_t cap = mutated ? n : (n <= HDR ? 11u : 997u);
    size_t limited = raw ? n : (n < cap ? n : cap);
    ssize_t r = send(fd, p, limited, MSG_NOSIGNAL);
    if (r < 0 && mutated) f->fired = 0;
    if (r > 0 && (size_t)r < n && !raw) f->partial_out++;
    if (r < 0 && errno == EAGAIN) f->eagain_out++;
    return r;
}
static int test_info(int fd, struct mxp_info *i)
{
    struct fixture *f = &fix[fd];
    f->info_calls++;
    *i = (struct mxp_info){ .version = MXP_INFO_VERSION, .size = MXP_INFO_BYTES,
        .role = (unsigned)f->server, .local_state = MXP_STATE_UP, .peer_state = MXP_STATE_UP,
        .ready = MXP_READY_WRITE, .tx_free = MXP_MAX_USED,
        .flags = f->server ? MXP_INFO_RAW_TIME_VALID : 0,
        .firmware_id = {1,2,3,4}, .host_nonce = {5,6,7,8}, .guest_boot_id = {9,10,11,12} };
    int fault = f->post_fault && f->info_calls == 1 ? 0 : f->info_fault;
    switch (fault) {
    case 1: i->version++; break;
    case 2: i->size--; break;
    case 3: i->role = (unsigned)!f->server; break;
    case 4: i->local_state = MXP_STATE_QUIESCING; break;
    case 5: i->peer_state = MXP_STATE_FAULT; break;
    case 6: i->fault_reason = 1; break;
    case 7: i->ready |= MXP_READY_ERROR; break;
    case 8: i->ready |= MXP_READY_HUP; break;
    case 9: i->ready |= 16; break;
    case 10: i->flags |= 2; break;
    case 11: i->reserved[5] = 1; break;
    case 12: i->tx_free = MXP_MAX_USED + 4; break;
    case 13: i->rx_used = MXP_MAX_USED + 4; break;
    case 14: i->tx_free--; break;
    case 15: i->rx_used = 1; break;
    case 16: i->faults++; break;
    case 17: memset(i->firmware_id, 0, 16); break;
    case 18: memset(i->host_nonce, 0, 16); break;
    case 19: memset(i->guest_boot_id, 0, 16); break;
    case 20: i->firmware_id[0]++; break;
    case 21: i->host_nonce[0]++; break;
    case 22: i->guest_boot_id[0]++; break;
    case 23: i->raw_time = 1; break;
    case 24: i->flags = MXP_INFO_RAW_TIME_VALID; break;
    case 25: i->rx_used = 4; break;
    case 26: i->ready |= MXP_READY_READ; break;
    case 27: i->flags = 0; break;
    default: break;
    }
    return 0;
}
struct task { struct bench b; int rc, err; };
static void *run(void *p)
{
    struct task *t = p;
    t->rc = info_check(&t->b, 1, t->b.server);
    if (!t->rc) t->rc = exchange(&t->b);
    t->err = t->rc ? errno : 0;
    return NULL;
}
static unsigned positives, negatives;
static uint64_t final_delay_ns;
static int pair_test(int raw, int mode, uint64_t bytes, int fault, int infofault)
{
    int fds[2];
    if (socketpair(AF_UNIX, (raw ? SOCK_SEQPACKET : SOCK_STREAM) | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, fds)) return 1;
    int snd = 4096;
    for (int k = 0; k < 2; k++) {
        if (fds[k] >= SLOTS || setsockopt(fds[k], SOL_SOCKET, SO_SNDBUF, &snd, sizeof(snd))) return 1;
        fix[fds[k]] = (struct fixture){ .server = k };
    }
    fix[fds[1]].final_delay_ns = final_delay_ns;
    int badside = fault == 12 || fault == 17 || mode == G2H ? 1 : 0;
    fix[fds[badside]].fault = fault;
    fix[fds[0]].info_fault = infofault;
    fix[fds[0]].post_fault = 1;
    uint64_t timeout = fault || infofault ? UINT64_C(150000000) : UINT64_C(15000000000);
    struct task t[2] = {0}; pthread_t threads[2];
    for (int k = 0; k < 2; k++) {
        t[k].b = (struct bench){ .fd = fds[k], .raw = raw, .server = k, .mode = mode,
            .bytes = bytes, .run_id = UINT64_C(0x1234567812345678), .deadline = now_ns() + timeout };
        if (pthread_create(&threads[k], NULL, run, &t[k])) return 1;
    }
    for (int k = 0; k < 2; k++) if (pthread_join(threads[k], NULL)) return 1;
    close(fds[0]); close(fds[1]);
    if (!fault && !infofault) {
        for (int k = 0; k < 2; k++) {
            struct bench *b = &t[k].b;
            if (t[k].rc || b->tx != tx_goal(b) || b->rx != rx_goal(b) || b->end <= b->start ||
                b->finish < b->end ||
                (!raw && bytes >= STREAM_CHUNK && ((rx_goal(b) && !fix[fds[k]].partial_in) || (tx_goal(b) && !fix[fds[k]].partial_out)))) {
                fprintf(stderr, "positive failed raw=%d mode=%d bytes=%" PRIu64 " side=%d err=%d\n", raw, mode, bytes, k, t[k].err);
                fprintf(stderr, "pair rc=%d/%d err=%d/%d tx=%" PRIu64 "/%" PRIu64 " rx=%" PRIu64 "/%" PRIu64 " infocalls=%d/%d\n", t[0].rc,t[1].rc,t[0].err,t[1].err,t[0].b.tx,t[1].b.tx,t[0].b.rx,t[1].b.rx,fix[fds[0]].info_calls,fix[fds[1]].info_calls);
                return 1;
            }
        }
        if (final_delay_ns && (t[0].b.finish - t[0].b.end < final_delay_ns ||
                               !fix[fds[1]].final_delayed)) {
            fputs("FINAL delay leaked into timed interval or was not injected\n", stderr);
            return 1;
        }
        if (bytes == 4194304) for (int k = 0; k < 2; k++) result(&t[k].b, 0, 0);
        positives++;
    } else {
        /* A fault after peer FINAL may allow the sender to complete; client
         * rejection alone suffices because BOTH exits are mandatory. */
        if (!t[0].rc && !t[1].rc) {
            fprintf(stderr, "negative accepted raw=%d fault=%d info=%d\n", raw, fault, infofault); return 1;
        }
        if (fault == 17 && (!t[0].rc || t[0].b.end <= t[0].b.start || t[0].b.finish)) {
            fputs("post-data failure not rejected after captured denominator\n", stderr);
            return 1;
        }
        negatives++;
    }
    return 0;
}
static int info_tests(void)
{
    int fd = 3;
    for (int server = 0; server <= 1; server++) {
        struct bench b = { .fd = fd, .raw = 1, .server = server };
        fix[fd] = (struct fixture){ .server = server };
        if (info_check(&b, 1, 1) || info_check(&b, 0, 1)) return 1;
        for (int f = 1; f <= 27; f++) {
            if ((f >= 20 && f <= 22) || (server && (f == 23 || f == 24)) || (!server && f == 27)) continue;
            fix[fd] = (struct fixture){ .server = server, .info_fault = f };
            if (!info_check(&b, 1, 1)) { fprintf(stderr, "info fault accepted %d server=%d\n", f, server); return 1; }
            negatives++;
        }
        for (int f = 20; f <= 22; f++) {
            fix[fd] = (struct fixture){ .server = server };
            if (info_check(&b, 1, 1)) return 1;
            fix[fd].info_fault = f;
            if (!info_check(&b, 0, 0)) return 1;
            negatives++;
        }
    }
    return 0;
}
static int no_peer_test(int raw)
{
    int fds[2];
    if (socketpair(AF_UNIX, (raw ? SOCK_SEQPACKET : SOCK_STREAM) | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, fds)) return 1;
    fix[fds[0]] = (struct fixture){0};
    struct bench b = { .fd = fds[0], .raw = raw, .mode = H2G, .bytes = 4, .run_id = 1,
        .deadline = now_ns() + UINT64_C(20000000) };
    uint64_t start = now_ns();
    int rc = exchange(&b), e = errno;
    close(fds[0]); close(fds[1]);
    if (!rc || e != ETIMEDOUT || now_ns() - start > UINT64_C(250000000)) return 1;
    negatives++; return 0;
}
int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    /* 18 full 4 MiB pairs: 3 trials x 3 modes x both backend semantics. */
    for (int raw = 0; raw <= 1; raw++) for (int mode = H2G; mode <= DUPLEX; mode++)
        for (int trial = 0; trial < 3; trial++) if (pair_test(raw, mode, 4194304, 0, 0)) return 1;
    uint64_t sizes[] = {1,1452,1453,65536,65537};
    for (int raw = 0; raw <= 1; raw++) for (size_t k = 0; k < sizeof(sizes)/sizeof(sizes[0]); k++)
        if (pair_test(raw, DUPLEX, sizes[k], 0, 0)) return 1;
    final_delay_ns = UINT64_C(20000000);
    for (int raw = 0; raw <= 1; raw++)
        if (pair_test(raw, DUPLEX, 65537, 0, 0)) return 1;
    final_delay_ns = 0;
    for (int raw = 0; raw <= 1; raw++) for (int fault = 1; fault <= 18; fault++) {
        if (!raw && (fault == 8 || fault == 9 || fault == 18)) continue;
        if (pair_test(raw, fault == 17 ? G2H : H2G, 65537, fault, 0)) return 1;
    }
    if (pair_test(1, DUPLEX, 65537, 0, 20) || info_tests() || no_peer_test(0) || no_peer_test(1)) return 1;
    /* Pure CLI bound parser only: never call operational main. */
    if (number("67108865", MAX_BYTES) || number("0", MAX_BYTES) || number("-1", MAX_BYTES) ||
        number("180001",180000) || number("18446744073709551616",UINT64_MAX) ||
        number("x",UINT64_MAX) || number("18446744073709551615",UINT64_MAX) != UINT64_MAX) return 1;
    printf("{\"test_only\":true,\"backend\":\"AF_UNIX seqpacket+stream\",\"ok\":true,"
           "\"positive_pairs\":%u,\"negative_cases\":%u,\"full_4MiB_pairs\":18,"
           "\"partial_io\":\"509-byte reads/997-byte writes\",\"buffers\":\"4096 SO_SNDBUF\","
           "\"synthetic_eagain_eintr\":true,\"no_devices_or_ipv4\":true}\n", positives, negatives);
    return 0;
}
