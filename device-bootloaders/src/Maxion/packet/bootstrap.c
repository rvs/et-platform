/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Trusted-lab host boot producer, not an attestation or recovery mechanism.
 * Production has no JSON/fixture/seed-input bypass: GET_INFO + getrandom only.
 */
#define _GNU_SOURCE
#include "bootstrap.h"
#include <transports/mxpacket/discovery.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>

_Static_assert(MXP_INFO_VERSION == 1 && MXP_INFO_BYTES == 192 &&
               sizeof(struct mxp_info) == 192 && offsetof(struct mxp_info, raw_time) == 96,
               "bootstrap requires fixed v1 shared Linux UAPI");
_Static_assert(MXP_ABI_VERSION == 1 && MXP_PAGE_BYTES == 4096 && MXP_META_BYTES == 512 &&
               MXP_RING_BYTES == 1792 && MXP_HEADER_BYTES == 32 && MXP_MAX_PAYLOAD == 1500 &&
               MXP_H2G_BASE == 512 && MXP_G2H_BASE == 2304 && MXP_GAP_BYTES == 4 &&
               MXP_V1_FEATURES == 1 && MXP_FEATURE_CRC32C == 1,
               "bootstrap requires the approved mailbox layout, not guessed ioctl fields");
_Static_assert(ET_PACKET_CAP_DEVICE_BASE == 0x30001000ULL && ET_PACKET_CAP_PAGE_BYTES == MXP_PAGE_BYTES &&
               ET_PACKET_CAP_BAR == 0 && ET_PACKET_CAP_BAR_OFFSET == 0x7fffff000ULL && ET_PACKET_CAP_IATU == 4,
               "canonical packet DTS/discovery layout requires coordinated review if changed");
static void wipe(void *p, size_t len) {
    volatile unsigned char *v = p;
    while (len--) *v++ = 0;
}
static int timely(uint64_t deadline) {
    if (monotonic_ns() < deadline) return 0;
    errno = ETIMEDOUT; return fail("bootstrap host monotonic deadline");
}
static int zero_id(const __u32 id[4]) { return !(id[0] | id[1] | id[2] | id[3]); }
static int validated_info(struct endpoint *e, struct mxp_info *i, uint64_t deadline) {
    if (timely(deadline) || info_read(e, i) || timely(deadline)) return -1;
    if (i->role != MXP_HOST || i->local_state != MXP_STATE_OFFER || i->peer_state != MXP_STATE_DOWN ||
        i->fault_reason || (i->ready & ~(MXP_READY_READ | MXP_READY_WRITE)) || i->flags || i->raw_time ||
        zero_id(i->firmware_id) || zero_id(i->host_nonce) || !zero_id(i->guest_boot_id) ||
        i->tx_sequence || i->rx_sequence || i->rx_used || i->tx_free > MXP_MAX_USED || i->tx_free % 4 ||
        i->tx_packets || i->rx_packets || i->tx_bytes || i->rx_bytes ||
        i->tx_full || i->rx_empty || i->rx_short || i->faults) {
        errno = EPROTO; return fail("bootstrap requires pristine HOST OFFER / unclaimed guest DOWN");
    }
    return 0;
}
static int same_info(const struct mxp_info *first, const struct mxp_info *next) {
    /* Shared structure has no pointers; info_read zeroes it and validates all
     * reserved bytes. Compare every published diagnostic, not just the FW ID. */
    if (!memcmp(first, next, sizeof(*first))) return 0;
    errno = ESTALE; return fail("bootstrap GET_INFO snapshots changed; discard and coordinate cold recovery");
}
static int fresh_seed(unsigned char seed[32], uint64_t deadline) {
    size_t done = 0;
    while (done < 32) {
        if (timely(deadline)) return -1;
        /* Without GRND_INSECURE: never return uninitialized host CSPRNG bytes.
         * NONBLOCK permits a host deadline while entropy initialization waits. */
        ssize_t n = getrandom(seed + done, 32 - done, GRND_NONBLOCK);
        if (n > 0) { done += (size_t)n; continue; }
        if (!n) { errno = EIO; return fail("getrandom returned no seed"); }
        if (errno == EINTR) continue;
        if (errno != EAGAIN) return fail("getrandom (no seed fallback)");
        if (poll(NULL, 0, 1) < 0 && errno != EINTR) return fail("host entropy wait");
    }
    return timely(deadline);
}
static int private_file(int fd, struct stat *s) {
    if (fstat(fd, s)) return fail("bootstrap output fstat");
    if (!S_ISREG(s->st_mode) || (s->st_mode & 07777) != 0600 || s->st_uid != geteuid() || s->st_nlink != 1) {
        errno = EPERM; return fail("bootstrap output must be private owned regular0600 file");
    }
    return 0;
}
static int same_path(const char *path, const struct stat *created) {
    struct stat s;
    return !lstat(path, &s) && s.st_dev == created->st_dev && s.st_ino == created->st_ino;
}
int bootstrap_produce(struct endpoint *e, const char *output, uint64_t deadline) {
    struct mxp_info first, second, final;
    struct stat device, created;
    unsigned char seed[32] = {0}; char text[2048] = {0};
    int fd = -1, rc = -1, have_inode = 0;
    size_t used;
    if (!output || !*output || !strcmp(output, "-")) { errno = EINVAL; return fail("bootstrap requires a new private --output FILE (never stdout)"); }
    if (fstat(e->fd, &device) || !S_ISCHR(device.st_mode) || e->socket) {
        errno = ENOTTY; return fail("bootstrap requires an explicit character-device GET_INFO endpoint");
    }
    if (validated_info(e, &first, deadline) || fresh_seed(seed, deadline) ||
        validated_info(e, &second, deadline) || same_info(&first, &second)) goto out;
    int n = snprintf(text, sizeof(text),
        "/* PRIVATE single-use generated bootstrap: never log, commit or reuse. */\n"
        "/* Fresh trusted HOST GET_INFO; sole operator must maintain exclusive boot ownership. */\n"
        "#ifndef BOOTARGS\n"
        "#define BOOTARGS \"earlycon=sbi console=ttyS0,115200n8 no4lvl maxcpus=1 random.trust_bootloader=on\"\n"
        "#endif\n"
        "#include \"etsoc1-maxion-packet.dts\"\n"
        "/ {\n\tchosen {\n"
        "\t\tesperanto,mxpacket-page-initialized;\n"
        "\t\tesperanto,mxpacket-abi = <%u>;\n"
        "\t\tesperanto,mxpacket-fw-id = <0x%08x 0x%08x 0x%08x 0x%08x>;\n"
        "\t\trng-seed = [",
        MXP_ABI_VERSION, first.firmware_id[0], first.firmware_id[1], first.firmware_id[2], first.firmware_id[3]);
    if (n < 0 || (size_t)n >= sizeof(text)) { errno = EOVERFLOW; fail("bootstrap format"); goto out; }
    used = (size_t)n;
    for (unsigned k = 0; k < sizeof(seed); ++k) {
        n = snprintf(text + used, sizeof(text) - used, " %02x", (unsigned)seed[k]);
        if (n != 3) { errno = EOVERFLOW; fail("bootstrap seed format"); goto out; }
        used += (size_t)n;
    }
    n = snprintf(text + used, sizeof(text) - used, " ];\n\t};\n};\n");
    if (n < 0 || (size_t)n >= sizeof(text) - used) { errno = EOVERFLOW; fail("bootstrap format end"); goto out; }
    used += (size_t)n;
    if (timely(deadline)) goto out;
    /* Existing files, symlinks and stdout are never overwritten or followed. */
    fd = open(output, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) { fail("create exclusive bootstrap output"); goto out; }
    if (fstat(fd, &created)) { fail("created bootstrap inode"); goto out; }
    have_inode = 1;
    if (fchmod(fd, 0600) || private_file(fd, &created)) { fail("bootstrap output permissions"); goto out; }
    size_t done = 0;
    while (done < used) {
        if (timely(deadline)) goto out;
        ssize_t wrote = write(fd, text + done, used - done);
        if (wrote > 0) done += (size_t)wrote;
        else if (wrote < 0 && errno == EINTR) continue;
        else { if (!wrote) errno = EIO; fail("write private bootstrap artifact"); goto out; }
    }
    if (fsync(fd)) { fail("sync bootstrap artifact"); goto out; }
    /* Third fresh sample after output construction/disk writes. File is not a
     * successful boot input unless this final sample still matches exactly. */
    if (validated_info(e, &final, deadline) || same_info(&first, &final) || private_file(fd, &created)) goto out;
    if (!same_path(output, &created)) { errno = ESTALE; fail("bootstrap output path changed"); goto out; }
    if (close(fd)) { fd = -1; fail("close bootstrap artifact"); goto out; }
    fd = -1;
    /* Public operation receipt for the operator's immediate pre-stage status
     * comparison. Never emit seed/text; receipt is not a producer input. */
    printf("{\"command\":\"bootstrap\",\"ok\":true,\"snapshots\":3,\"seed_bytes\":32,"
           "\"role\":%u,\"local_state\":%u,\"peer_state\":%u,"
           "\"firmware_id\":[%u,%u,%u,%u],\"host_nonce\":[%u,%u,%u,%u]}\n",
           first.role, first.local_state, first.peer_state,
           first.firmware_id[0], first.firmware_id[1], first.firmware_id[2], first.firmware_id[3],
           first.host_nonce[0], first.host_nonce[1], first.host_nonce[2], first.host_nonce[3]);
    rc = 0;
out:
    wipe(seed, sizeof(seed)); wipe(text, sizeof(text));
    if (fd >= 0) close(fd);
    if (rc && have_inode && same_path(output, &created) && unlink(output)) fail("discard failed private bootstrap artifact");
    return rc;
}
