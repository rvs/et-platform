/* TEST ONLY. Include the production source unchanged behind syscall wrappers.
 * No real device is opened. Short/ownership/status/reopen behavior is modeled,
 * NOT verified against a driver. EFAULT uses a REAL read from an ordinary pipe
 * into the production helper's REAL anonymous PROT_NONE mapping.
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
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <transports/mxpacket/api.h>
#include <transports/mxpacket/uapi.h>
static int fake_open(const char *, int, ...);
static int fake_close(int);
static int fake_fstat(int, struct stat *);
static int fake_ioctl(int, unsigned long, ...);
static int fake_poll(struct pollfd *, nfds_t, int);
static ssize_t fake_read(int, void *, size_t);
static ssize_t fake_write(int, const void *, size_t);
#define open fake_open
#define close fake_close
#define fstat fake_fstat
#define ioctl fake_ioctl
#define poll fake_poll
#define read fake_read
#define write fake_write
#define main helper_main
#include "../mxp-api-check.c"
#undef open
#undef close
#undef fstat
#undef ioctl
#undef poll
#undef read
#undef write
#undef main
#include <stdarg.h>
static const char *scenario;
static int owner, queued, opened_count, write_attempts, pipe_fds[2];
static unsigned int enqueued;
static int is(const char *name) { return !strcmp(scenario, name); }
static int fake_open(const char *path, int flags, ...)
{
    if (strcmp(path, "/TEST_ONLY/not-a-device") || !(flags & O_NONBLOCK)) abort();
    if (owner) {
        if (is("exclusive_success")) return 99;
        errno = EBUSY; return -1;
    }
    owner = 1; ++opened_count;
    if (opened_count == 2 && is("reopen_consumes")) queued = 0;
    return 123;
}
static int fake_close(int f)
{
    if (f == 123) owner = 0;
    else if (f != 99) abort();
    return 0;
}
static int fake_fstat(int f, struct stat *s)
{
    if (f != 123) abort();
    memset(s, 0, sizeof(*s));
    s->st_mode = S_IFCHR | 0600; s->st_dev = 1; s->st_rdev = 2; s->st_ino = 3;
    if (opened_count == 2 && is("nodechange")) s->st_ino = 4;
    return 0;
}
static int fake_ioctl(int f, unsigned long request, ...)
{
    struct mxp_info *s;
    va_list ap;
    if (f != 123 || request != MXP_IOC_GET_INFO) abort();
    va_start(ap, request); s = va_arg(ap, struct mxp_info *); va_end(ap);
    memset(s, 0, sizeof(*s));
    s->version = MXP_INFO_VERSION; s->size = sizeof(*s); s->role = role;
    s->local_state = s->peer_state = MXP_STATE_UP;
    s->flags = role == MXP_GUEST ? MXP_INFO_RAW_TIME_VALID : 0;
    s->raw_time = role == MXP_GUEST ? 12345 : 0;
    s->firmware_id[0] = 1; s->host_nonce[1] = 2; s->guest_boot_id[3] = 3;
    s->ready = MXP_READY_WRITE | (queued ? MXP_READY_READ : 0u);
    s->tx_free = MXP_MAX_USED;
    s->tx_packets = 10 + enqueued; s->rx_packets = 20 + enqueued;
    s->tx_bytes = 15000 + enqueued * MXP_MAX_PAYLOAD;
    s->rx_bytes = 30000 + enqueued * MXP_MAX_PAYLOAD;
    s->tx_sequence = (uint32_t)(UINT32_MAX + enqueued); s->rx_sequence = 7 + enqueued;
    s->rx_short = 5; /* deliberately nonzero baseline: not userspace-short count */
    if (is("baseline_pending")) s->ready |= MXP_READY_READ;
    if (is("wrong_role")) s->role ^= 1;
    if (is("zeroidentity")) s->firmware_id[0] = 0;
    if (is("wrongflag")) s->flags ^= MXP_INFO_RAW_TIME_VALID;
    if (is("reserved")) s->reserved[5] = 1;
    if (is("wrongversion")) s->version = 2;
    if (is("wrongstates")) s->peer_state = MXP_STATE_ACCEPT;
    if (is("unknownready")) s->ready |= 16;
    if (is("identitychange") && enqueued) s->guest_boot_id[3] = 4;
    if (is("extrarx") && enqueued) ++s->rx_packets;
    if (is("short_counter") && snapshot_count >= 3) ++s->rx_short;
    return 0;
}
static int fake_poll(struct pollfd *p, nfds_t count, int timeout)
{
    if (count != 1 || p->fd != 123) abort();
    (void)timeout;
    if (is("deadline")) {
        struct timespec pause = { .tv_sec = 0, .tv_nsec = 5000000 };
        if (nanosleep(&pause, NULL)) abort();
    }
    p->revents = (short)(p->events & (POLLOUT | (queued ? POLLIN : 0)));
    if (is("terminalpoll")) p->revents |= POLLHUP;
    return p->revents != 0;
}
static ssize_t fake_write(int f, const void *p, size_t n)
{
    if (f != 123) abort();
    if (!n) {
        if (is("zero_accept")) return 0;
        errno = EINVAL; return -1;
    }
    if (n > MXP_MAX_PAYLOAD) {
        if (is("oversize_accept")) return (ssize_t)n;
        errno = EMSGSIZE; return -1;
    }
    if (++write_attempts == 1 && is("tx_eagain")) { errno = EAGAIN; return -1; }
    if (is("partialtx")) return (ssize_t)n - 1;
    if (enqueued) abort(); /* no second valid successful send is permitted */
    if (syscall(SYS_write, pipe_fds[1], p, n) != (long)n) abort();
    enqueued = 1; queued = 1;
    return (ssize_t)n;
}
static ssize_t fake_read(int f, void *p, size_t n)
{
    ssize_t result;
    if (f != 123) abort();
    if (!queued) { errno = EAGAIN; return -1; }
    if (n < MXP_MAX_PAYLOAD) {
        if (is("short_consumes")) queued = 0;
        errno = EMSGSIZE; return -1;
    }
    result = (ssize_t)syscall(SYS_read, pipe_fds[0], p, n);
    if (p == bad) {
        if (result != -1 || errno != EFAULT) abort(); /* actual PROT_NONE result */
        if (is("efault_consumes")) queued = 0;
    } else {
        if (result != MXP_MAX_PAYLOAD) abort(); /* pipe retained real EFAULT data */
        if (is("corrupt")) ((unsigned char *)p)[749] ^= 1;
        queued = 0;
    }
    return result;
}
int main(int argc, char **argv)
{
    char *args[] = { "TEST_ONLY", "--device", "/TEST_ONLY/not-a-device", "--role",
                     "host", "--timeout-ms", "1000", NULL };
    if (argc != 3) return 2;
    scenario = argv[1]; args[4] = argv[2];
    if (is("deadline")) args[6] = "1";
    if (pipe2(pipe_fds, O_NONBLOCK | O_CLOEXEC)) abort();
    return helper_main(7, args);
}
