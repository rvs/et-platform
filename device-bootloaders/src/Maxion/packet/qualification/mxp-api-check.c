/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Parent-operated, one-packet API test. No QUIESCE/reset/MMIO/network backend.
 * Requires the opposite endpoint's ordinary mxpctl echo --count 1 and no
 * unrelated traffic. Failure may leave a packet queued: never auto-retry.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <transports/mxpacket/api.h>
#include <transports/mxpacket/uapi.h>

_Static_assert(sizeof(struct mxp_info) == 192, "shared GET_INFO size");
_Static_assert(offsetof(struct mxp_info, raw_time) == 96, "raw time slot");
_Static_assert(offsetof(struct mxp_info, tx_packets) == 104, "TX packet slot");
_Static_assert(offsetof(struct mxp_info, rx_packets) == 112, "RX packet slot");
_Static_assert(offsetof(struct mxp_info, rx_short) == 152, "core short slot");
_Static_assert(offsetof(struct mxp_info, reserved) == 168, "reserved slots");

static int fd = -1;
static void *bad = MAP_FAILED;
static const char *device = "", *stage = "arguments";
static uint32_t role;
static uint64_t start_ns, deadline_ns;
static unsigned int sent, checked, gates;
/* Each bit is set only after the corresponding retention/accounting checks. */
enum { EXCLUSIVE = 1, BOUNDS = 2, SHORT = 4, USERFAULT = 8, REOPEN = 16 };
static struct mxp_info snapshots[7];
static unsigned int snapshot_count;
static const char *const snapshot_names[] = {
    "before", "bounds", "queued", "short", "efault", "reopened", "after"
};

static void json_string(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    putchar('"');
    for (; *p; ++p) {
        if (*p == '"' || *p == '\\') { putchar('\\'); putchar(*p); }
        else if (*p < 32 || *p >= 127) printf("\\u%04x", (unsigned int)*p);
        else putchar(*p);
    }
    putchar('"');
}

static void receipt(int ok, const char *reason, int error)
{
    unsigned int i, j;
    printf("{\"command\":\"packet-api-gates\",\"ok\":%s,\"device\":", ok ? "true" : "false");
    json_string(device);
    printf(",\"role\":%" PRIu32 ",\"stage\":", role);
    json_string(stage);
    printf(",\"reason\":"); json_string(reason);
    printf(",\"errno\":%d,\"clock\":\"local CLOCK_MONOTONIC\","
           "\"start_ns\":%" PRIu64 ",\"deadline_ns\":%" PRIu64 ","
           "\"successful_valid_writes\":%u,\"checked\":%u,\"gate_mask\":%u,"
           "\"expected_errno\":{\"zero_tx\":%d,\"oversize_tx\":%d,"
           "\"second_open\":%d,\"short_rx\":%d,\"efault_rx\":%d},\"snapshots\":{",
           error, start_ns, deadline_ns, sent, checked, gates,
           EINVAL, EMSGSIZE, EBUSY, EMSGSIZE, EFAULT);
    for (i = 0; i < snapshot_count; ++i) {
        const struct mxp_info *s = &snapshots[i];
        if (i) putchar(',');
        json_string(snapshot_names[i]);
        printf(":{\"ready\":%" PRIu32 ",\"rx_used\":%" PRIu32 ","
               "\"tx_sequence\":%" PRIu32 ",\"rx_sequence\":%" PRIu32 ","
               "\"tx_packets\":%" PRIu64 ",\"rx_packets\":%" PRIu64 ","
               "\"tx_bytes\":%" PRIu64 ",\"rx_bytes\":%" PRIu64 ","
               "\"rx_short\":%" PRIu64 ",\"faults\":%" PRIu64,
               s->ready, s->rx_used, s->tx_sequence, s->rx_sequence,
               (uint64_t)s->tx_packets, (uint64_t)s->rx_packets,
               (uint64_t)s->tx_bytes, (uint64_t)s->rx_bytes,
               (uint64_t)s->rx_short, (uint64_t)s->faults);
        printf(",\"identities\":[");
        for (j = 0; j < 4; ++j) printf("%s%" PRIu32, j ? "," : "", s->firmware_id[j]);
        for (j = 0; j < 4; ++j) printf(",%" PRIu32, s->host_nonce[j]);
        for (j = 0; j < 4; ++j) printf(",%" PRIu32, s->guest_boot_id[j]);
        printf("]}");
    }
    printf("}}\n");
}

static void fail(const char *reason, int error)
{
    if (fd >= 0) { (void)close(fd); fd = -1; }
    if (bad != MAP_FAILED) { (void)munmap(bad, MXP_MAX_PAYLOAD); bad = MAP_FAILED; }
    receipt(0, reason, error);
    exit(1);
}

static uint64_t now_ns(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) fail("clock_gettime", errno);
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}

static void deadline(void)
{
    if (now_ns() >= deadline_ns) fail("local monotonic deadline expired", ETIMEDOUT);
}

static short poll_once(int timeout_ms)
{
    struct pollfd p = { .fd = fd, .events = POLLIN | POLLOUT, .revents = 0 };
    deadline();
    if (poll(&p, 1, timeout_ms) < 0) fail("poll", errno);
    if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) fail("terminal poll", EIO);
    return p.revents;
}

static void wait_for(short events)
{
    /* Poll only the desired event; POLLOUT must not busy-spin an RX wait. */
    for (;;) {
        struct pollfd p = { .fd = fd, .events = events, .revents = 0 };
        deadline();
        if (poll(&p, 1, 10) < 0) fail("poll wait", errno);
        if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) fail("terminal poll wait", EIO);
        if (p.revents & events) return;
    }
}

static int nonzero(const __u32 id[4])
{
    return (id[0] | id[1] | id[2] | id[3]) != 0;
}

static struct mxp_info *info(void)
{
    struct mxp_info *s = &snapshots[snapshot_count];
    unsigned int i;
    deadline();
    memset(s, 0, sizeof(*s)); /* GET_INFO is output-only: no private header. */
    if (ioctl(fd, MXP_IOC_GET_INFO, s)) fail("GET_INFO", errno);
    ++snapshot_count;
    if (s->version != MXP_INFO_VERSION || s->size != sizeof(*s) || s->role != role ||
        s->local_state != MXP_STATE_UP || s->peer_state != MXP_STATE_UP ||
        s->fault_reason || s->faults || (s->ready & ~(MXP_READY_READ | MXP_READY_WRITE)) ||
        s->flags != (role == MXP_GUEST ? MXP_INFO_RAW_TIME_VALID : 0u) ||
        (role == MXP_HOST && s->raw_time) ||
        !nonzero(s->firmware_id) || !nonzero(s->host_nonce) || !nonzero(s->guest_boot_id) ||
        s->tx_free > MXP_MAX_USED || s->rx_used > MXP_MAX_USED ||
        (s->tx_free & 3u) || (s->rx_used & 3u))
        fail("not a healthy shared-v1 UP/UP snapshot", EPROTO);
    for (i = 0; i < 6; ++i)
        if (s->reserved[i]) fail("nonzero GET_INFO reserved slot", EPROTO);
    if (snapshot_count > 1) {
        const struct mxp_info *b = &snapshots[0];
        if (memcmp(b->firmware_id, s->firmware_id, sizeof(s->firmware_id)) ||
            memcmp(b->host_nonce, s->host_nonce, sizeof(s->host_nonce)) ||
            memcmp(b->guest_boot_id, s->guest_boot_id, sizeof(s->guest_boot_id)))
            fail("session identity changed", ESTALE);
    }
    return s;
}

static void accounting(const struct mxp_info *s, unsigned int packets)
{
    const struct mxp_info *b = &snapshots[0];
    if (s->tx_packets - b->tx_packets != packets || s->rx_packets - b->rx_packets != packets ||
        s->tx_bytes - b->tx_bytes != packets * MXP_MAX_PAYLOAD ||
        s->rx_bytes - b->rx_bytes != packets * MXP_MAX_PAYLOAD ||
        s->tx_sequence != (uint32_t)(b->tx_sequence + packets) ||
        s->rx_sequence != (uint32_t)(b->rx_sequence + packets) || s->rx_short != b->rx_short)
        fail("unexpected core accounting/sequence change", EPROTO);
    /* rx_short is CORE short-capacity calls, NOT frontend short reads. Both
     * current drivers drain into full-sized kernel buffers; do not expect +1.
     * rx_empty/tx_full can change as the kernel workers/retries progress. */
}

static void empty(const struct mxp_info *s)
{
    if ((s->ready & MXP_READY_READ) || s->rx_used || (poll_once(0) & POLLIN))
        fail("pending/unexpected input (not consumed)", EBUSY);
}

static void retained(const struct mxp_info *s)
{
    accounting(s, 1);
    if (!(s->ready & MXP_READY_READ)) fail("buffered RX readiness lost", EPROTO);
    wait_for(POLLIN);
}

static void expect_result(ssize_t result, int expected, const char *reason)
{
    int error = errno;
    if (result != -1 || error != expected) fail(reason, error);
}

static int open_device(struct stat *st)
{
    int opened;
    deadline();
    opened = open(device, O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (opened < 0) fail("open explicit device", errno);
    fd = opened; /* failure cleanup owns this fd before fstat */
    if (fstat(fd, st)) fail("fstat explicit device", errno);
    if (!S_ISCHR(st->st_mode)) fail("explicit path is not a character device", ENOTTY);
    return opened;
}

int main(int argc, char **argv)
{
    unsigned char payload[MXP_MAX_PAYLOAD + 1], reply[MXP_MAX_PAYLOAD];
    struct stat original, reopened;
    struct mxp_info *s;
    unsigned int i;
    unsigned long timeout_ms;
    char *end;
    ssize_t n;
    int second, old_fd;
    if (argc != 7 || strcmp(argv[1], "--device") || strcmp(argv[3], "--role") ||
        strcmp(argv[5], "--timeout-ms")) {
        fprintf(stderr, "usage: %s --device /explicit/path --role host|guest --timeout-ms 1..600000\n", argv[0]);
        fail("invalid arguments", EINVAL);
    }
    device = argv[2];
    if (device[0] != '/') fail("absolute explicit device path required", EINVAL);
    if (!strcmp(argv[4], "host")) role = MXP_HOST;
    else if (!strcmp(argv[4], "guest")) role = MXP_GUEST;
    else fail("explicit host/guest role required", EINVAL);
    errno = 0;
    timeout_ms = strtoul(argv[6], &end, 10);
    if (errno || !*argv[6] || *end || timeout_ms < 1 || timeout_ms > 600000 ||
        strspn(argv[6], "0123456789") != strlen(argv[6])) fail("invalid finite timeout", EINVAL);
    start_ns = now_ns();
    deadline_ns = start_ns + (uint64_t)timeout_ms * UINT64_C(1000000);
    for (i = 0; i < MXP_MAX_PAYLOAD; ++i) payload[i] = (unsigned char)((i * 73u + 19u) & 255u);
    payload[MXP_MAX_PAYLOAD] = 0xa5;
    stage = "mapping";
    /* Anonymous PROT_NONE is a valid userspace range with no writable pages.
     * Only the kernel read syscall touches it. No signals/user dereference. */
    bad = mmap(NULL, MXP_MAX_PAYLOAD, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (bad == MAP_FAILED) fail("anonymous PROT_NONE mmap", errno);
    stage = "preflight";
    (void)open_device(&original);
    s = info(); empty(s);
    stage = "exclusive";
    deadline(); errno = 0;
    second = open(device, O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (second >= 0) { (void)close(second); fail("second open unexpectedly succeeded", EPROTO); }
    if (errno != EBUSY) fail("second open must return EBUSY", errno);
    gates |= EXCLUSIVE;
    stage = "tx-bounds";
    deadline(); errno = 0; n = write(fd, payload, 0);
    expect_result(n, EINVAL, "zero TX must return EINVAL");
    deadline(); errno = 0; n = write(fd, payload, sizeof(payload));
    expect_result(n, EMSGSIZE, "1501-byte TX must return EMSGSIZE");
    s = info(); accounting(s, 0); empty(s); gates |= BOUNDS;
    stage = "send-one";
    for (;;) {
        deadline(); errno = 0; n = write(fd, payload, MXP_MAX_PAYLOAD);
        if (n == MXP_MAX_PAYLOAD) { sent = 1; break; }
        if (n != -1 || errno != EAGAIN) fail("1500-byte write failed/partial", errno);
        wait_for(POLLOUT);
        /* POLLOUT guarantees only minimum-packet space: throttle MTU retries. */
        { struct timespec pause = { .tv_sec = 0, .tv_nsec = 1000000 };
          if (nanosleep(&pause, NULL)) fail("retry throttle", errno); }
    }
    stage = "wait-echo";
    wait_for(POLLIN); s = info(); retained(s);
    stage = "short-rx";
    deadline(); errno = 0; n = read(fd, reply, MXP_MAX_PAYLOAD - 1);
    expect_result(n, EMSGSIZE, "1499-byte read must return EMSGSIZE");
    s = info(); retained(s); gates |= SHORT;
    stage = "efault-rx";
    deadline(); errno = 0; n = read(fd, bad, MXP_MAX_PAYLOAD);
    expect_result(n, EFAULT, "PROT_NONE read must return EFAULT");
    s = info(); retained(s); gates |= USERFAULT;
    stage = "close-reopen";
    deadline(); old_fd = fd; fd = -1;
    if (close(old_fd)) fail("ordinary close", errno); /* Never retry close. */
    (void)open_device(&reopened);
    if (reopened.st_dev != original.st_dev || reopened.st_ino != original.st_ino ||
        reopened.st_rdev != original.st_rdev) fail("device node changed over reopen", ESTALE);
    s = info(); retained(s); gates |= REOPEN;
    stage = "full-rx";
    deadline(); errno = 0; n = read(fd, reply, sizeof(reply));
    if (n != MXP_MAX_PAYLOAD || memcmp(reply, payload, sizeof(reply)))
        fail("full packet length/content mismatch", errno);
    checked = 1;
    s = info(); accounting(s, 1); empty(s);
    stage = "cleanup";
    deadline(); old_fd = fd; fd = -1;
    if (close(old_fd)) fail("final ordinary close", errno);
    if (munmap(bad, MXP_MAX_PAYLOAD)) fail("munmap", errno);
    bad = MAP_FAILED;
    deadline();
    if (gates != 31 || sent != 1 || checked != 1 || snapshot_count != 7)
        fail("incomplete checks", EPROTO);
    stage = "complete"; receipt(1, "all checks passed", 0);
    if (fflush(stdout) || ferror(stdout)) return 1;
    return 0;
}
