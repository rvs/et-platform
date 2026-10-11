/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Host/guest READ-ONLY native feature receipt. NO ethtool setters, link/
 * address/route writes, packet-device access, raw/TUN offload matching or reset.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <linux/ethtool.h>
#include <linux/if.h>
#include <linux/if_arp.h>
#include <linux/sockios.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#ifdef TEST_ONLY
#include "net-features-test-hooks.h"
#elif !defined(__x86_64__) && (!defined(__riscv) || __riscv_xlen != 64)
#error mxp-net-features production requires x86_64 or RV64
#endif
#include "net-read-common.h"

enum { MAX_BLOCKS = 8, MAX_FEATURES = MAX_BLOCKS * 32 };
static struct {
    struct ethtool_gfeatures header;
    struct ethtool_get_features_block blocks[MAX_BLOCKS];
} features;
static struct {
    struct ethtool_sset_info header;
    uint32_t count;
} name_info;
static struct {
    struct ethtool_gstrings header;
    unsigned char bytes[MAX_FEATURES * ETH_GSTRING_LEN];
} names;
_Static_assert(offsetof(__typeof__(features), blocks) == sizeof(struct ethtool_gfeatures),
               "GFEATURES trailing blocks");
_Static_assert(offsetof(__typeof__(name_info), count) == sizeof(struct ethtool_sset_info),
               "GSSET_INFO trailing count");
_Static_assert(offsetof(__typeof__(names), bytes) == sizeof(struct ethtool_gstrings),
               "GSTRINGS trailing strings");
static unsigned feature_ioctl_calls;
static int features_valid, names_valid, names_errno;
static uint32_t blocks_returned, names_returned;

static void receipt(int ok, const char *reason, int error)
{
    printf("{\"command\":\"mxp-net-features\",\"ok\":%s,\"interface\":", ok ? "true" : "false");
    json_string(interface); printf(",\"stage\":"); json_string(stage);
    printf(",\"reason\":"); json_string(reason);
    printf(",\"errno\":%d,\"cleanup_errno\":%d,\"ifindex\":%d,\"arphrd\":%u,"
           "\"if_flags\":%u,\"mtu\":%d,\"features_valid\":%s,\"names_valid\":%s,"
           "\"names_errno\":%d,\"block_count\":%" PRIu32 ",\"name_count\":%" PRIu32
           ",\"identity_ioctl_calls\":%u,\"feature_ioctl_calls\":%u,"
           "\"feature_write_calls\":0,\"network_setup_calls\":0,\"reset_calls\":0,"
           "\"policy\":\"read-only observation; no raw/TUN offload matching\","
           "\"blocks\":[", error, cleanup_errno, identity.index, (unsigned)identity.type,
           (unsigned)identity.flags, identity.mtu, features_valid ? "true" : "false",
           names_valid ? "true" : "false", names_errno, blocks_returned, names_returned,
           identity_ioctl_calls, feature_ioctl_calls);
    if (features_valid)
        for (uint32_t i = 0; i < blocks_returned; ++i) {
            const struct ethtool_get_features_block *b = &features.blocks[i];
            printf("%s{\"index\":%" PRIu32 ",\"available\":%" PRIu32
                   ",\"requested\":%" PRIu32 ",\"active\":%" PRIu32
                   ",\"never_changed\":%" PRIu32 "}", i ? "," : "", i,
                   b->available, b->requested, b->active, b->never_changed);
        }
    printf("],\"features\":[");
    if (features_valid)
        for (uint32_t i = 0; i < blocks_returned * 32u; ++i) {
            const struct ethtool_get_features_block *b = &features.blocks[i / 32u];
            uint32_t mask = UINT32_C(1) << (i % 32u);
            printf("%s{\"index\":%" PRIu32 ",\"name\":", i ? "," : "", i);
            if (names_valid && i < names_returned) {
                char name[ETH_GSTRING_LEN + 1u];
                memcpy(name, names.bytes + i * ETH_GSTRING_LEN, ETH_GSTRING_LEN);
                name[ETH_GSTRING_LEN] = '\0'; json_string(name);
            } else printf("null");
            printf(",\"active\":%s,\"available\":%s,\"requested\":%s,\"never_changed\":%s,"
                   "\"immutable\":%s}", (b->active & mask) ? "true" : "false",
                   (b->available & mask) ? "true" : "false",
                   (b->requested & mask) ? "true" : "false",
                   (b->never_changed & mask) ? "true" : "false",
                   (!(b->available & mask) || (b->never_changed & mask)) ? "true" : "false");
        }
    printf("],\"test_only\":");
#ifdef TEST_ONLY
    puts("true}");
#else
    puts("false}");
#endif
}

static void fail(const char *reason, int error)
{
    close_slot(&control_fd); receipt(0, reason, error); exit(1);
}

static int ethtool_query(void *data)
{
    struct ifreq ifr;
    make_ifreq(&ifr);
    ifr.ifr_data = data;
    ++feature_ioctl_calls;
    return ioctl(control_fd, SIOCETHTOOL, &ifr);
}

static void get_names(void)
{
    /* Optional. Kernel GFEATURES is authoritative even if names unavailable.
     * Bound both flexible arrays and refuse malformed/changing string counts.
     */
    name_info.header.cmd = ETHTOOL_GSSET_INFO;
    name_info.header.sset_mask = UINT64_C(1) << ETH_SS_FEATURES;
    if (ethtool_query(&name_info)) { names_errno = errno; return; }
    if (name_info.header.cmd != ETHTOOL_GSSET_INFO || name_info.header.reserved) {
        names_errno = EPROTO; return;
    }
    if (!name_info.header.sset_mask) { names_errno = EOPNOTSUPP; return; }
    if (name_info.header.sset_mask != (UINT64_C(1) << ETH_SS_FEATURES)) {
        names_errno = EPROTO; return;
    }
    if (!name_info.count || name_info.count > MAX_FEATURES ||
        name_info.count > blocks_returned * 32u) { names_errno = EOVERFLOW; return; }
    names.header.cmd = ETHTOOL_GSTRINGS;
    names.header.string_set = ETH_SS_FEATURES;
    names.header.len = name_info.count;
    if (ethtool_query(&names)) { names_errno = errno; return; }
    if (names.header.cmd != ETHTOOL_GSTRINGS || names.header.string_set != ETH_SS_FEATURES ||
        names.header.len != name_info.count) { names_errno = EPROTO; return; }
    names_returned = name_info.count; names_valid = 1;
}

int main(int argc, char **argv)
{
    if (argc != 3 || strcmp(argv[1], "--interface")) {
        fprintf(stderr, "usage: %s --interface mxp0\n", argv[0]);
        fail("invalid exact arguments", EINVAL);
    }
    interface = argv[2];
    if (strcmp(interface, "mxp0")) fail("only explicit mxp0 is permitted", EINVAL);
    stage = "interface";
    control_fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (control_fd < 0) fail("read-only interface ioctl socket", errno);
    query_identity(1, &identity);
    stage = "features";
    features.header.cmd = ETHTOOL_GFEATURES; features.header.size = MAX_BLOCKS;
    if (ethtool_query(&features)) fail("generic ETHTOOL_GFEATURES unavailable", errno);
    blocks_returned = features.header.size;
    if (features.header.cmd != ETHTOOL_GFEATURES || !blocks_returned)
        fail("malformed GFEATURES command/size", EPROTO);
    if (blocks_returned > MAX_BLOCKS) fail("GFEATURES exceeds fixed 256-bit bound (not truncated)", EOVERFLOW);
    features_valid = 1;
    stage = "names"; get_names();
    stage = "close"; close_slot(&control_fd);
    if (cleanup_errno) { receipt(0, "close after feature query", cleanup_errno); return 1; }
    stage = "complete";
    receipt(1, names_valid ? "read-only native feature masks and names" :
            "read-only native feature masks; optional names unavailable", 0);
    return 0;
}
