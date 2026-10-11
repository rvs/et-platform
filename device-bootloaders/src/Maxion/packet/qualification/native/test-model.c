/* TEST_ONLY control-flow model: NEVER forwards device operations.
 * Production checker bytes are included unchanged. mmap/munmap are real local
 * mappings; the PROT_NONE tests would fault if the checker dereferenced them.
 */
#ifndef TEST_ONLY
#error compile this file with -DTEST_ONLY
#endif
#define main checker_main
#include "mxp-native-check.c"
#undef main
#undef open
#undef close
#undef lstat
#undef fstat
#undef ioctl
#undef poll
#undef read
#undef write
#undef clock_gettime
#include <stdarg.h>

static const char *scenario;
static unsigned model_opens, model_stats, model_infos, model_polls, model_raw;
static unsigned model_closes;
static int owner, extra_owner;
static uint64_t ticks = UINT64_C(1000000000);
static int is(const char *name) { return !strcmp(scenario, name); }
static void require(int condition) { if (!condition) abort(); }
static void node(struct stat *s)
{
    memset(s, 0, sizeof(*s));
    s->st_mode = S_IFCHR | 0600;
    s->st_dev = 7; s->st_ino = 11; s->st_rdev = 13;
}
static int model_lstat(const char *path, struct stat *s)
{
    require(!strcmp(path, "/TEST_ONLY/no-device"));
    ++model_stats;
    if (is("lstat_error")) { errno = ENOENT; return -1; }
    node(s);
    if (is("symlink") || (is("second_symlink") && model_stats == 2) ||
        (is("reopen_symlink") && model_stats == 3)) s->st_mode = S_IFLNK | 0777;
    if (is("regular")) s->st_mode = S_IFREG | 0600;
    if (is("second_node") && model_stats == 2) ++s->st_ino;
    if (is("reopen_node") && model_stats == 3) ++s->st_rdev;
    return 0;
}
static int model_open(const char *path, int flags, ...)
{
    require(!strcmp(path, "/TEST_ONLY/no-device"));
    require(flags == (O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW));
    ++model_opens;
    if (is("open_error")) { errno = EACCES; return -1; }
    if (is("slow_open")) ticks += UINT64_C(6000000000);
    if (is("slow_reopen") && model_opens == 3) ticks += UINT64_C(6000000000);
    if (owner) {
        if (is("second_success") || is("second_fstat_error")) { extra_owner = 1; return 124; }
        errno = is("second_errno") ? EPERM : EBUSY;
        return -1;
    }
    if (model_opens == 3 && is("reopen_error")) { errno = EPIPE; return -1; }
    owner = 1;
    return 123;
}
static int model_fstat(int f, struct stat *s)
{
    require((f == 123 && owner) || (f == 124 && extra_owner));
    if (is("second_fstat_error") && f == 124) { errno = EBADF; return -1; }
    if (is("fstat_error")) { errno = EBADF; return -1; }
    node(s);
    if (is("fstat_regular")) s->st_mode = S_IFREG | 0600;
    if (is("fstat_race")) ++s->st_ino;
    if (is("reopen_fstat_race") && model_opens == 3) ++s->st_dev;
    return 0;
}
static int model_close(int f)
{
    ++model_closes;
    if (f == 124) { require(extra_owner); extra_owner = 0; return 0; }
    require(f == 123 && owner);
    owner = 0;
    if ((is("close_error") && model_closes == 1) ||
        (is("final_close_error") && model_closes == 2)) { errno = EINTR; return -1; }
    return 0;
}
static int model_clock(clockid_t id, struct timespec *t)
{
    require(id == CLOCK_MONOTONIC);
    if (is("clock_error")) { errno = EIO; return -1; }
    if (is("pre_raw_timeout") && !strcmp(stage, "raw-denials") && !raw_count)
        ticks += UINT64_C(6000000000);
    ticks += UINT64_C(1000000);
    t->tv_sec = (time_t)(ticks / UINT64_C(1000000000));
    t->tv_nsec = (long)(ticks % UINT64_C(1000000000));
    return 0;
}
static void mutate(struct mxp_info *s, const char *field)
{
#define CHANGE(n) if (!strcmp(field, #n)) { ++s->n; return; }
    CHANGE(version) CHANGE(role) CHANGE(fault_reason) CHANGE(ready)
    CHANGE(tx_sequence) CHANGE(rx_sequence) CHANGE(tx_packets) CHANGE(rx_packets)
    CHANGE(tx_bytes) CHANGE(rx_bytes) CHANGE(tx_full) CHANGE(rx_short) CHANGE(faults)
#undef CHANGE
    if (!strcmp(field, "size")) { --s->size; return; }
    if (!strcmp(field, "local_state")) { s->local_state = MXP_STATE_OFFER; return; }
    if (!strcmp(field, "peer_state")) { s->peer_state = MXP_STATE_DOWN; return; }
    if (!strcmp(field, "flags")) { s->flags ^= MXP_INFO_RAW_TIME_VALID; return; }
    if (!strcmp(field, "host_time")) { if (role == MXP_HOST) s->raw_time = 12; return; }
    if (!strcmp(field, "reserved")) { s->reserved[5] = 1; return; }
    if (!strcmp(field, "zero_firmware")) { memset(s->firmware_id, 0, sizeof(s->firmware_id)); return; }
    if (!strcmp(field, "zero_nonce")) { memset(s->host_nonce, 0, sizeof(s->host_nonce)); return; }
    if (!strcmp(field, "zero_boot")) { memset(s->guest_boot_id, 0, sizeof(s->guest_boot_id)); return; }
    if (!strcmp(field, "firmware")) { ++s->firmware_id[3]; return; }
    if (!strcmp(field, "nonce")) { ++s->host_nonce[2]; return; }
    if (!strcmp(field, "boot")) { ++s->guest_boot_id[0]; return; }
    if (!strcmp(field, "rx_empty")) { s->rx_empty = 99; return; }
    if (!strcmp(field, "tx_free")) { --s->tx_free; return; }
    if (!strcmp(field, "rx_used")) { s->rx_used = 1; return; }
    if (!strcmp(field, "excess_credit")) { s->tx_free = MXP_MAX_USED + 4u; return; }
    if (!strcmp(field, "excess_used")) { s->rx_used = MXP_MAX_USED + 4u; return; }
    abort();
}
static int model_ioctl(int f, unsigned long request, ...)
{
    va_list ap;
    struct mxp_info *s;
    require(f == 123 && owner && request == MXP_IOC_GET_INFO);
    ++model_infos;
    if (is("ioctl_error")) { errno = ENOTTY; return -1; }
    va_start(ap, request); s = va_arg(ap, struct mxp_info *); va_end(ap);
    for (size_t i = 0; i < sizeof(*s); ++i) require(((unsigned char *)s)[i] == 0);
    memset(s, 0, sizeof(*s));
    s->version = MXP_INFO_VERSION; s->size = MXP_INFO_BYTES; s->role = role;
    s->local_state = s->peer_state = MXP_STATE_UP;
    s->flags = role == MXP_GUEST ? MXP_INFO_RAW_TIME_VALID : 0u;
    s->raw_time = role == MXP_GUEST ? 42u + model_infos : 0u;
    s->firmware_id[0] = 1; s->host_nonce[1] = 2; s->guest_boot_id[2] = 3;
    s->tx_free = MXP_MAX_USED;
    s->tx_sequence = UINT32_MAX; s->rx_sequence = UINT32_MAX - 1u;
    s->tx_packets = UINT64_C(9007199254740997); s->rx_packets = 10;
    s->tx_bytes = UINT64_C(9007199254740999); s->rx_bytes = 100;
    s->tx_full = 3; s->rx_short = 5;
    s->rx_empty = 100u + model_infos;
    if (is("pass_flat")) s->rx_empty = 100;
    if (is("pass_pending")) s->rx_used = 4;
    if (is("pass_zero_time")) s->raw_time = 0;
    if (is("slow_info")) ticks += UINT64_C(6000000000);
    if (!strncmp(scenario, "initial_", 8)) mutate(s, scenario + 8);
    if (!strncmp(scenario, "post_", 5) && model_infos == 2) mutate(s, scenario + 5);
    if (!strncmp(scenario, "reopen_", 7) && model_infos == 3 &&
        !is("reopen_error") && !is("reopen_node") && !is("reopen_fstat_race") && !is("reopen_symlink"))
        mutate(s, scenario + 7);
    return 0;
}
static int model_poll(struct pollfd *p, nfds_t count, int timeout)
{
    require(owner && count == 1 && p->fd == 123 && timeout == 0 &&
            p->events == (POLLIN | POLLOUT) && p->revents == 0);
    ++model_polls;
    if (is("slow_poll")) ticks += UINT64_C(6000000000);
    if (is("poll_error")) { errno = EINTR; return -1; }
    if (is("poll_in")) p->revents = POLLIN;
    if (is("poll_out")) p->revents = POLLOUT;
    if (is("poll_err")) p->revents = POLLERR;
    if (is("poll_hup")) p->revents = POLLHUP;
    if (is("poll_nval")) p->revents = POLLNVAL;
    if (is("poll_after") && model_polls == 2) p->revents = POLLIN;
    if (is("poll_reopen") && model_polls == 3) p->revents = POLLOUT;
    return p->revents ? 1 : 0;
}
static ssize_t model_raw_call(int f, void *pointer, size_t length, int writing)
{
    const size_t lengths[] = { 0, 1, MXP_MAX_PAYLOAD, MXP_MAX_PAYLOAD + 1u };
    require(f == 123 && owner);
    require(writing == (int)(model_raw % 2u));
    require(length == lengths[(model_raw / 2u) % 4u]);
    require(model_raw < 8 ? pointer != bad : pointer == bad);
    if (model_raw < 8)
        for (size_t i = 0; i < MXP_MAX_PAYLOAD + 1u; ++i)
            require(((unsigned char *)pointer)[i] == 0xa5);
    ++model_raw;
    if (is("slow_raw")) ticks += UINT64_C(6000000000);
    if (is("raw_copy") && !writing && pointer != bad) ((unsigned char *)pointer)[0] = 0;
    if (is("raw_success")) return 0;
    if (!strncmp(scenario, "raw_errno_", 10)) {
        unsigned index = (unsigned)strtoul(scenario + 10, NULL, 10);
        if (model_raw == index + 1u) {
            errno = pointer == bad ? EFAULT : length == 0 ? EINVAL : EMSGSIZE;
            return -1;
        }
    }
    errno = EBUSY;
    return -1;
}
static ssize_t model_read(int f, void *p, size_t n) { return model_raw_call(f, p, n, 0); }
static ssize_t model_write(int f, const void *p, size_t n) { return model_raw_call(f, (void *)p, n, 1); }
static void audit(void)
{
    require(!owner && !extra_owner);
    require(model_opens == open_calls && model_closes == close_calls &&
            model_infos == info_calls && model_polls == poll_calls &&
            model_raw == read_calls + write_calls);
    if (gates == ALL) {
        require(model_opens == 3 && model_stats == 3 && model_closes == 2 &&
                model_infos == 3 && model_polls == 3 && model_raw == 16);
    }
}
int main(int argc, char **argv)
{
    scenario = getenv("MXP_SCENARIO_TEST_ONLY");
    if (!scenario) scenario = "pass";
    if (atexit(audit)) abort();
    return checker_main(argc, argv);
}
