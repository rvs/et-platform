/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * TEST_ONLY offline ioctl/errno fixture. Never linked into a deliverable tool.
 * Forging GET_INFO via LD_PRELOAD is not a production bootstrap bypass. */
#define _GNU_SOURCE
#include <transports/mxpacket/uapi.h>
#include <transports/mxpacket/abi.h>
#include <transports/mxpacket/api.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <stdio.h>
static unsigned info_calls;
static int quiesced_fd = -1;
static unsigned envnum(const char *key, unsigned fallback) {
    const char *s = getenv(key); return s ? (unsigned)strtoul(s, NULL, 0) : fallback;
}
static void audit_ioctl(char op, int fd) {
    const char *path = getenv("MOCK_IOCTL_AUDIT_TEST_ONLY");
    if (!path) return;
    FILE *log = fopen(path, "a");
    if (log) { fprintf(log, "%c %d\n", op, fd); fclose(log); }
}
int ioctl(int fd, unsigned long request, ...) {
    if (request == MXP_IOC_QUIESCE) {
        audit_ioctl('Q', fd);
        unsigned error = envnum("MOCK_QUIESCE_ERRNO_TEST_ONLY", 0);
        if (error) { errno = (int)error; return -1; }
        quiesced_fd = fd; /* Idempotent one-way mock session state, no reset. */
        return 0;
    }
    if (request != MXP_IOC_GET_INFO) { errno = ENOTTY; return -1; }
    audit_ioctl('I', fd);
    unsigned error = envnum("MOCK_GET_INFO_ERRNO_TEST_ONLY", 0);
    if (error) { errno = (int)error; return -1; }
    if (envnum("MOCK_REQUIRE_QUIESCE_TEST_ONLY", 0) && quiesced_fd != fd) { errno = EBADF; return -1; }
    va_list ap; va_start(ap, request); struct mxp_info *i = va_arg(ap, struct mxp_info *); va_end(ap);
    memset(i, 0, sizeof(*i)); i->version = envnum("MOCK_VERSION", MXP_INFO_VERSION); i->size = sizeof(*i);
    i->role = envnum("MOCK_ROLE", MXP_GUEST); i->local_state = MXP_STATE_UP; i->peer_state = MXP_STATE_UP;
    i->flags = envnum("MOCK_FLAGS", i->role == MXP_GUEST ? MXP_INFO_RAW_TIME_VALID : 0);
    i->firmware_id[0] = 0x12345678; i->firmware_id[1] = 0x9abcdef0; i->firmware_id[3] = 1;
    i->host_nonce[0] = 2; i->guest_boot_id[0] = 3; i->tx_free = MXP_MAX_USED; i->ready = MXP_READY_WRITE;
    if (i->flags & MXP_INFO_RAW_TIME_VALID) {
        struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
        /* Synthetic ticks for tests only; deliberately no actual ISA/timebase. */
        i->raw_time = (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
    }
    i->tx_packets = UINT64_C(1152921504606847099); i->reserved[0] = envnum("MOCK_RESERVED", 0);
    ++info_calls;
    if (envnum("MOCK_BOOTSTRAP_TEST_ONLY", 0)) {
        i->version = envnum("MOCK_VERSION", MXP_INFO_VERSION);
        i->size = envnum("MOCK_SIZE", MXP_INFO_BYTES);
        i->role = envnum("MOCK_ROLE", MXP_HOST);
        i->local_state = envnum("MOCK_LOCAL_STATE", MXP_STATE_OFFER);
        i->peer_state = envnum("MOCK_PEER_STATE", MXP_STATE_DOWN);
        i->fault_reason = envnum("MOCK_FAULT_REASON", 0);
        i->ready = envnum("MOCK_READY", 0);
        i->flags = envnum("MOCK_FLAGS", 0);
        i->raw_time = envnum("MOCK_RAW_TIME", 0);
        if (envnum("MOCK_ZERO_FW_ID", 0)) memset(i->firmware_id, 0, sizeof(i->firmware_id));
        if (envnum("MOCK_ZERO_HOST_NONCE", 0)) memset(i->host_nonce, 0, sizeof(i->host_nonce));
        memset(i->guest_boot_id, 0, sizeof(i->guest_boot_id));
        i->guest_boot_id[envnum("MOCK_GUEST_WORD", 0) % 4] = envnum("MOCK_GUEST_CLAIM", 0);
        i->tx_sequence = envnum("MOCK_TX_SEQUENCE", 0);
        i->rx_sequence = envnum("MOCK_RX_SEQUENCE", 0);
        i->tx_free = envnum("MOCK_TX_FREE", MXP_MAX_USED);
        i->rx_used = envnum("MOCK_RX_USED", 0);
        i->tx_packets = envnum("MOCK_TX_PACKETS", 0);
        i->rx_packets = envnum("MOCK_RX_PACKETS", 0);
        i->tx_bytes = envnum("MOCK_TX_BYTES", 0);
        i->rx_bytes = envnum("MOCK_RX_BYTES", 0);
        i->tx_full = envnum("MOCK_TX_FULL", 0);
        i->rx_empty = envnum("MOCK_RX_EMPTY", 0);
        i->rx_short = envnum("MOCK_RX_SHORT", 0);
        i->faults = envnum("MOCK_FAULTS", 0);
        if (info_calls == envnum("MOCK_CHANGE_AT", 0)) {
            const char *what = getenv("MOCK_CHANGE");
            if (what && !strcmp(what, "firmware")) i->firmware_id[3]++;
            else if (what && !strcmp(what, "nonce")) i->host_nonce[3]++;
            else if (what && !strcmp(what, "free")) i->tx_free -= 4;
            else if (what && !strcmp(what, "state")) i->local_state = MXP_STATE_UP;
            else if (what && !strcmp(what, "guest")) i->guest_boot_id[3] = 1;
            else if (what && !strcmp(what, "fault")) i->fault_reason = MXP_FAULT_FIRMWARE;
            else if (what && !strcmp(what, "sequence")) i->tx_sequence = 1;
        }
    }
    if (quiesced_fd >= 0) {
        i->local_state = MXP_STATE_QUIESCING;
        i->ready = MXP_READY_HUP;
        i->tx_free = 0;
    }
    return 0;
}
static int mocked(int fd) { const char *s = getenv("MOCK_PACKET_FD"); return s && fd == atoi(s); }
static unsigned char packet[MXP_MAX_PAYLOAD];
static size_t packet_len;
static unsigned write_calls, read_calls;
ssize_t write(int fd, const void *buf, size_t len) {
    if (!mocked(fd)) {
        ssize_t (*real_write)(int, const void *, size_t) = dlsym(RTLD_NEXT, "write");
        return real_write(fd, buf, len);
    }
    unsigned terminal = envnum("MOCK_ERRNO", 0);
    if (terminal) { errno = (int)terminal; return -1; }
    if (write_calls++ == 0) { errno = ENOTCONN; return -1; }
    if (write_calls == 2) { errno = EAGAIN; return -1; }
    if (len > sizeof(packet)) { errno = EMSGSIZE; return -1; }
    if (packet_len) { errno = EAGAIN; return -1; }
    memcpy(packet, buf, len); packet_len = len;
    if (envnum("MOCK_PARTIAL", 0)) return (ssize_t)len - 1;
    return (ssize_t)len;
}
ssize_t read(int fd, void *buf, size_t len) {
    if (!mocked(fd)) {
        ssize_t (*real_read)(int, void *, size_t) = dlsym(RTLD_NEXT, "read");
        return real_read(fd, buf, len);
    }
    if (read_calls++ == 0) { errno = ENOTCONN; return -1; }
    if (read_calls == 2 || !packet_len) { errno = EAGAIN; return -1; }
    if (len < packet_len) { errno = EMSGSIZE; return -1; }
    memcpy(buf, packet, packet_len); len = packet_len; packet_len = 0; return (ssize_t)len;
}
/* Distro CFLAGS may fortify read() into __read_chk at -O1. Preserve that
 * bounds check while routing the exact same offline fixture syscall. */
ssize_t __read_chk(int fd, void *buf, size_t len, size_t buffer_size) {
    if (len > buffer_size) abort();
    return read(fd, buf, len);
}

/* Entropy failure/partial-call injection is TEST_ONLY, never a deterministic
 * seed generator. Successful bytes are always the real host getrandom. */
#include <sys/random.h>
ssize_t getrandom(void *buf, size_t len, unsigned flags) {
    const char *mode = getenv("MOCK_RANDOM_TEST_ONLY");
    static unsigned calls;
    ++calls;
    if (mode && !strcmp(mode, "unavailable")) { errno = ENOSYS; return -1; }
    if (mode && !strcmp(mode, "not-ready")) { errno = EAGAIN; return -1; }
    if (mode && !strcmp(mode, "interrupt-partial")) {
        if (calls == 1) { errno = EINTR; return -1; }
        if (len > 7) len = 7;
    }
    ssize_t (*real_getrandom)(void *, size_t, unsigned) = dlsym(RTLD_NEXT, "getrandom");
    return real_getrandom(buf, len, flags);
}
