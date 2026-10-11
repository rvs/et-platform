/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Parent-operated native-mode CONTROL fd checker. No packets, QUIESCE, reset,
 * MMIO, network setup, retries or implicit endpoint. Run with no other traffic.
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
#ifdef TEST_ONLY
#include "test-hooks.h"
#endif

_Static_assert(sizeof(struct mxp_info) == MXP_INFO_BYTES && MXP_INFO_BYTES == 192,
               "established shared v1 GET_INFO");
_Static_assert(offsetof(struct mxp_info, raw_time) == 96, "raw time slot");
_Static_assert(offsetof(struct mxp_info, tx_packets) == 104, "counter slot");
_Static_assert(offsetof(struct mxp_info, reserved) == 168, "reserved slot");

enum { HEALTHY = 1, EXCLUSIVE = 2, RAW_DENIED = 4, NO_READY = 8,
       RETAINED = 16, RELEASED = 32, ALL = 63 };
static int fd = -1, extra_fd = -1;
static void *bad = MAP_FAILED;
static const char *device = "", *stage = "arguments";
static uint32_t role;
static int role_selected;
static uint64_t start_ns, deadline_ns;
static unsigned gates, open_calls, close_calls, info_calls, poll_calls;
static unsigned read_calls, write_calls, raw_nonnegative_results;
static int second_result = -2, second_errno, cleanup_errno;
static int second_attempted;
static struct stat original;
static int have_original;
static struct mxp_info snapshots[3];
static unsigned snapshot_count;
static const char *const names[] = { "before", "after_controls", "reopened" };
static struct raw_result {
    const char *operation, *pointer;
    size_t length;
    ssize_t result;
    int error;
} raw_results[16];
static unsigned raw_count, poll_count;
static struct { int result, error; short revents; } polls[3];

static void json_string(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    putchar('"');
    for (; *p; ++p) {
        if (*p == '"' || *p == '\\') { putchar('\\'); putchar(*p); }
        else if (*p < 32 || *p >= 127) printf("\\u%04x", (unsigned)*p);
        else putchar(*p);
    }
    putchar('"');
}

static void receipt(int ok, const char *reason, int error)
{
    unsigned i, j;
    printf("{\"command\":\"native-control-fd\",\"ok\":%s,\"device\":", ok ? "true" : "false");
    json_string(device);
    printf(",\"role\":");
    if (role_selected) printf("%" PRIu32, role);
    else printf("null");
    printf(",\"stage\":"); json_string(stage);
    printf(",\"reason\":"); json_string(reason);
    printf(",\"errno\":%d,\"cleanup_errno\":%d,\"gate_mask\":%u,"
           "\"clock\":\"local CLOCK_MONOTONIC\",\"start_ns\":%" PRIu64
           ",\"deadline_ns\":%" PRIu64 ",\"quiesce_calls\":0,\"reset_calls\":0,"
           "\"network_setup_calls\":0,\"explicit_core_service_calls\":0,"
           "\"get_info_semantics\":", error, cleanup_errno, gates, start_ns, deadline_ns);
    json_string(!role_selected ? "role not selected" :
                role == MXP_HOST ? "host GET_INFO diagnostic refresh; pump independent" :
                "guest GET_INFO cached status plus CSR_TIME; pump independent");
#ifdef TEST_ONLY
    printf(",\"test_only\":true");
#else
    printf(",\"test_only\":false");
#endif
    printf(",\"calls\":{\"open\":%u,\"close\":%u,\"get_info\":%u,\"poll\":%u,"
           "\"read\":%u,\"write\":%u},\"raw_nonnegative_results\":%u,"
           "\"second_open\":{\"attempted\":%s,\"result\":%d,\"errno\":%d},\"expected_raw_errno\":%d,"
           "\"raw_results\":[", open_calls, close_calls, info_calls, poll_calls,
           read_calls, write_calls, raw_nonnegative_results,
           second_attempted ? "true" : "false", second_result, second_errno, EBUSY);
    for (i = 0; i < raw_count; ++i) {
        const struct raw_result *r = &raw_results[i];
        printf("%s{\"operation\":", i ? "," : ""); json_string(r->operation);
        printf(",\"pointer\":"); json_string(r->pointer);
        printf(",\"length\":%zu,\"result\":%zd,\"errno\":%d}", r->length, r->result, r->error);
    }
    printf("],\"poll_results\":[");
    for (i = 0; i < poll_count; ++i)
        printf("%s{\"result\":%d,\"errno\":%d,\"revents\":%d}", i ? "," : "",
               polls[i].result, polls[i].error, (int)polls[i].revents);
    printf("],\"snapshots\":{");
    for (i = 0; i < snapshot_count; ++i) {
        const struct mxp_info *s = &snapshots[i];
        if (i) putchar(',');
        json_string(names[i]);
        printf(":{\"version\":%" PRIu32 ",\"size\":%" PRIu32 ",\"role\":%" PRIu32
               ",\"local_state\":%" PRIu32 ",\"peer_state\":%" PRIu32
               ",\"fault_reason\":%" PRIu32 ",\"ready\":%" PRIu32 ",\"flags\":%" PRIu32
               ",\"raw_time\":%" PRIu64 ",\"tx_free\":%" PRIu32 ",\"rx_used\":%" PRIu32
               ",\"tx_sequence\":%" PRIu32 ",\"rx_sequence\":%" PRIu32,
               s->version, s->size, s->role, s->local_state, s->peer_state,
               s->fault_reason, s->ready, s->flags, (uint64_t)s->raw_time,
               s->tx_free, s->rx_used, s->tx_sequence, s->rx_sequence);
#define PRINT_COUNTER(n) printf(",\"" #n "\":%" PRIu64, (uint64_t)s->n)
        PRINT_COUNTER(tx_packets); PRINT_COUNTER(rx_packets);
        PRINT_COUNTER(tx_bytes); PRINT_COUNTER(rx_bytes); PRINT_COUNTER(tx_full);
        PRINT_COUNTER(rx_empty); PRINT_COUNTER(rx_short); PRINT_COUNTER(faults);
#undef PRINT_COUNTER
        printf(",\"firmware_id\":[");
        for (j = 0; j < 4; ++j) printf("%s%" PRIu32, j ? "," : "", s->firmware_id[j]);
        printf("],\"host_nonce\":[");
        for (j = 0; j < 4; ++j) printf("%s%" PRIu32, j ? "," : "", s->host_nonce[j]);
        printf("],\"guest_boot_id\":[");
        for (j = 0; j < 4; ++j) printf("%s%" PRIu32, j ? "," : "", s->guest_boot_id[j]);
        printf("],\"reserved\":[");
        for (j = 0; j < 6; ++j) printf("%s%" PRIu32, j ? "," : "", s->reserved[j]);
        printf("]}");
    }
    printf("}}\n");
}

static int release(int *slot)
{
    int old = *slot;
    *slot = -1; /* close must never be retried, even after EINTR */
    ++close_calls;
    return close(old);
}

static void cleanup(void)
{
    if (extra_fd >= 0 && release(&extra_fd) && !cleanup_errno) cleanup_errno = errno;
    if (fd >= 0 && release(&fd) && !cleanup_errno) cleanup_errno = errno;
    if (bad != MAP_FAILED) {
        if (munmap(bad, MXP_MAX_PAYLOAD + 1u) && !cleanup_errno) cleanup_errno = errno;
        bad = MAP_FAILED;
    }
}

static void fail(const char *reason, int error)
{
    cleanup();
    receipt(0, reason, error);
    exit(1);
}

static uint64_t now_ns(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) fail("clock_gettime", errno);
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}

static void checkpoint(void)
{
    if (now_ns() >= deadline_ns) fail("fixed five-second local deadline expired", ETIMEDOUT);
}

static int same_node(const struct stat *a, const struct stat *b)
{
    return S_ISCHR(a->st_mode) && S_ISCHR(b->st_mode) &&
        a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_rdev == b->st_rdev;
}

static int open_verified(int *slot)
{
    struct stat path, opened;
    int result, error;
    checkpoint();
    if (lstat(device, &path)) fail("lstat explicit path", errno);
    if (S_ISLNK(path.st_mode)) fail("final symlink denied", ELOOP);
    if (!S_ISCHR(path.st_mode)) fail("explicit path is not a character device", ENOTTY);
    if (have_original && !same_node(&original, &path)) fail("device path changed", ESTALE);
    ++open_calls;
    if (slot == &extra_fd) second_attempted = 1;
    errno = 0;
    result = open(device, O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    error = errno;
    if (slot == &extra_fd) { second_result = result; second_errno = error; }
    if (result >= 0) {
        *slot = result; /* owned before any failure */
        if (fstat(result, &opened)) fail("fstat explicit descriptor", errno);
        if (!same_node(&path, &opened) || (have_original && !same_node(&original, &opened)))
            fail("opened node differs from checked character device", ESTALE);
        if (!have_original) { original = opened; have_original = 1; }
    }
    checkpoint();
    errno = error;
    return result;
}

static int nonzero(const __u32 a[4]) { return (a[0] | a[1] | a[2] | a[3]) != 0; }

static void get_info(void)
{
    struct mxp_info *s;
    unsigned i;
    int result, error;
    if (snapshot_count >= 3) fail("internal snapshot bound", EOVERFLOW);
    s = &snapshots[snapshot_count];
    checkpoint();
    memset(s, 0, sizeof(*s)); /* output-only established ioctl */
    ++info_calls;
    errno = 0;
    result = ioctl(fd, MXP_IOC_GET_INFO, s); /* sole production ioctl */
    error = errno;
    if (result) fail("GET_INFO", error);
    ++snapshot_count;
    checkpoint();
    if (s->version != MXP_INFO_VERSION || s->size != MXP_INFO_BYTES || s->role != role ||
        s->local_state != MXP_STATE_UP || s->peer_state != MXP_STATE_UP ||
        s->fault_reason || s->faults || s->ready ||
        s->flags != (role == MXP_GUEST ? MXP_INFO_RAW_TIME_VALID : 0u) ||
        (role == MXP_HOST && s->raw_time) ||
        !nonzero(s->firmware_id) || !nonzero(s->host_nonce) || !nonzero(s->guest_boot_id) ||
        s->tx_free > MXP_MAX_USED || s->rx_used > MXP_MAX_USED ||
        (s->tx_free & 3u) || (s->rx_used & 3u))
        fail("not healthy native shared-v1 UP/UP ready=0", EPROTO);
    for (i = 0; i < 6; ++i)
        if (s->reserved[i]) fail("nonzero GET_INFO reserved slot", EPROTO);
    if (snapshot_count > 1) {
        const struct mxp_info *b = &snapshots[0], *prev = &snapshots[snapshot_count - 2u];
        if (memcmp(b->firmware_id, s->firmware_id, sizeof(s->firmware_id)) ||
            memcmp(b->host_nonce, s->host_nonce, sizeof(s->host_nonce)) ||
            memcmp(b->guest_boot_id, s->guest_boot_id, sizeof(s->guest_boot_id)))
            fail("session identity changed", ESTALE);
        if (b->tx_sequence != s->tx_sequence || b->rx_sequence != s->rx_sequence ||
            b->tx_packets != s->tx_packets || b->rx_packets != s->rx_packets ||
            b->tx_bytes != s->tx_bytes || b->rx_bytes != s->rx_bytes ||
            b->tx_full != s->tx_full || b->rx_short != s->rx_short ||
            b->faults != s->faults || s->rx_empty < prev->rx_empty)
            fail("sequence/counter changed (only rx_empty growth permitted; require idle network)", ESTALE);
    }
}

static void poll_empty(void)
{
    struct pollfd p = { .fd = fd, .events = POLLIN | POLLOUT, .revents = 0 };
    int result, error;
    checkpoint();
    ++poll_calls;
    errno = 0;
    result = poll(&p, 1, 0); error = errno;
    polls[poll_count].result = result;
    polls[poll_count].error = error;
    polls[poll_count++].revents = p.revents;
    checkpoint();
    if (result != 0 || p.revents) fail("healthy control poll must have no IN/OUT/terminal events", error ? error : EPROTO);
}

static void raw_probe(int writing, void *pointer, size_t length, int inaccessible)
{
    struct raw_result *r;
    checkpoint();
    r = &raw_results[raw_count++];
    r->operation = writing ? "write" : "read";
    r->pointer = inaccessible ? "PROT_NONE" : "valid";
    r->length = length;
    errno = 0;
    if (writing) { ++write_calls; r->result = write(fd, pointer, length); }
    else { ++read_calls; r->result = read(fd, pointer, length); }
    r->error = errno;
    if (r->result >= 0) ++raw_nonnegative_results;
    checkpoint();
    if (r->result != -1 || r->error != EBUSY)
        fail("native raw I/O must reject before length/user-copy validation with EBUSY", r->error);
}

int main(int argc, char **argv)
{
    unsigned char buffer[MXP_MAX_PAYLOAD + 1u];
    const size_t lengths[] = { 0, 1, MXP_MAX_PAYLOAD, MXP_MAX_PAYLOAD + 1u };
    unsigned i, inaccessible, writing;
    int error;
    if (argc != 5 || strcmp(argv[1], "--device") || strcmp(argv[3], "--role")) {
        fprintf(stderr, "usage: %s --device /absolute/character/device --role host|guest\n", argv[0]);
        fail("invalid exact arguments", EINVAL);
    }
    device = argv[2];
    if (device[0] != '/') fail("absolute explicit device path required", EINVAL);
    if (!strcmp(argv[4], "host")) role = MXP_HOST;
    else if (!strcmp(argv[4], "guest")) role = MXP_GUEST;
    else fail("explicit host/guest role required", EINVAL);
    role_selected = 1;
    start_ns = now_ns();
    deadline_ns = start_ns + UINT64_C(5000000000);
    stage = "open";
    if (open_verified(&fd) < 0) fail("open explicit device", errno);
    stage = "before";
    get_info(); gates |= HEALTHY;
    poll_empty();
    stage = "exclusive";
    second_result = open_verified(&extra_fd); second_errno = errno;
    if (second_result != -1 || second_errno != EBUSY)
        fail("second open must fail EBUSY", second_errno);
    gates |= EXCLUSIVE;
    stage = "raw-denials";
    bad = mmap(NULL, sizeof(buffer), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (bad == MAP_FAILED) fail("local PROT_NONE mmap", errno);
    memset(buffer, 0xa5, sizeof(buffer));
    for (inaccessible = 0; inaccessible < 2; ++inaccessible)
        for (i = 0; i < 4; ++i)
            for (writing = 0; writing < 2; ++writing) {
                raw_probe((int)writing, inaccessible ? bad : buffer, lengths[i], (int)inaccessible);
                for (unsigned j = 0; j < sizeof(buffer); ++j)
                    if (buffer[j] != 0xa5) fail("denied raw call modified valid buffer", EPROTO);
            }
    gates |= RAW_DENIED;
    stage = "after-controls";
    poll_empty(); get_info();
    stage = "close-reopen";
    checkpoint();
    if (release(&fd)) fail("close before reopen (not retried)", errno);
    if (open_verified(&fd) < 0) fail("reopen explicit device", errno);
    get_info(); gates |= RETAINED;
    poll_empty(); gates |= NO_READY;
    stage = "final-close";
    checkpoint();
    if (release(&fd)) fail("final close (not retried)", errno);
    error = munmap(bad, sizeof(buffer)); bad = MAP_FAILED;
    if (error) fail("local munmap", errno);
    checkpoint(); gates |= RELEASED;
    if (gates != ALL || snapshot_count != 3 || raw_count != 16 || poll_count != 3 ||
        open_calls != 3 || close_calls != 2 || info_calls != 3 ||
        read_calls != 8 || write_calls != 8 || raw_nonnegative_results)
        fail("incomplete finite coverage", EPROTO);
    stage = "complete";
    receipt(1, "native control EBUSY/no-readiness/exclusive/reopen checks PASS", 0);
    return 0;
}
