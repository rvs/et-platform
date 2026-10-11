/* TEST_ONLY: socket/ioctls modeled; no network/device syscalls are forwarded. */
#ifndef TEST_ONLY
#error compile with -DTEST_ONLY
#endif
#define main checked_main
#include "mxp-net-features.c"
#undef main
#undef close
#undef ioctl
#undef socket
#include <stdarg.h>
static const char *scenario;
static unsigned socket_count, model_feature_calls, model_identity_calls;
static int owned;
static int is(const char *s) { return !strcmp(scenario, s); }
static void require(int c) { if (!c) abort(); }
static int model_socket(int family, int type, int protocol)
{
    require(family == AF_INET && type == (SOCK_DGRAM | SOCK_CLOEXEC) && protocol == 0 && !owned);
    ++socket_count;
    if (is("socket_error")) { errno = EACCES; return -1; }
    owned = 1; return 20;
}
static int model_close(int f)
{
    require(f == 20 && owned); owned = 0;
    if (is("close_error")) { errno = EINTR; return -1; }
    return 0;
}
static int model_ioctl(int f, unsigned long command, ...)
{
    va_list ap;
    struct ifreq *ifr;
    require(f == 20 && owned);
    va_start(ap, command); ifr = va_arg(ap, struct ifreq *); va_end(ap);
    require(!strcmp(ifr->ifr_name, "mxp0"));
    if (command != SIOCETHTOOL) {
        ++model_identity_calls;
        if (command == SIOCGIFINDEX) {
            if (is("no_interface")) { errno = ENODEV; return -1; }
            ifr->ifr_ifindex = is("zero_index") ? 0 : 3;
        } else if (command == SIOCGIFHWADDR) {
            if (is("hw_error")) { errno = EIO; return -1; }
            ifr->ifr_hwaddr.sa_family = is("ethernet") ? ARPHRD_ETHER : ARPHRD_NONE;
        } else if (command == SIOCGIFFLAGS) {
            if (is("flags_error")) { errno = EIO; return -1; }
            ifr->ifr_flags = IFF_POINTOPOINT | IFF_NOARP | (is("up") ? IFF_UP : 0);
        } else if (command == SIOCGIFMTU) {
            if (is("mtu_error")) { errno = EIO; return -1; }
            ifr->ifr_mtu = is("small_mtu") ? 67 : is("large_mtu") ? 1501 : is("min_mtu") ? 68 : 1500;
        } else abort(); /* No setter permitted. */
        return 0;
    }
    ++model_feature_calls;
    uint32_t cmd;
    memcpy(&cmd, ifr->ifr_data, sizeof(cmd));
    if (cmd == ETHTOOL_GFEATURES) {
        __typeof__(features) *g = (void *)ifr->ifr_data;
        require(g->header.size == MAX_BLOCKS && model_feature_calls == 1);
        if (is("features_unavailable")) { errno = EOPNOTSUPP; return -1; }
        if (is("features_error")) { errno = EPERM; return -1; }
        g->header.size = is("too_many_blocks") ? MAX_BLOCKS + 1u : is("zero_blocks") ? 0u : 2u;
        if (is("wrong_cmd")) g->header.cmd = ETHTOOL_GSTRINGS;
        g->blocks[0].active = 3; g->blocks[0].available = 1;
        g->blocks[0].requested = 1; g->blocks[0].never_changed = 2;
        g->blocks[1].active = UINT32_C(1) << 31;
        g->blocks[1].available = UINT32_C(1) << 31;
    } else if (cmd == ETHTOOL_GSSET_INFO) {
        __typeof__(name_info) *s = (void *)ifr->ifr_data;
        require(model_feature_calls == 2 && s->header.reserved == 0 &&
                s->header.sset_mask == (UINT64_C(1) << ETH_SS_FEATURES));
        if (is("sset_unavailable")) { errno = EOPNOTSUPP; return -1; }
        if (is("sset_error")) { errno = EIO; return -1; }
        s->count = is("too_many_names") ? MAX_FEATURES + 1u :
                   is("names_over_blocks") ? 65u : is("zero_names") ? 0u :
                   is("few_names") ? 2u : 64u;
        if (is("sset_cmd")) ++s->header.cmd;
        if (is("sset_reserved")) s->header.reserved = 1;
        if (is("sset_missing")) s->header.sset_mask = 0;
        if (is("sset_mask")) s->header.sset_mask |= UINT64_C(1) << 1;
    } else if (cmd == ETHTOOL_GSTRINGS) {
        __typeof__(names) *s = (void *)ifr->ifr_data;
        require(model_feature_calls == 3 && s->header.len == name_info.count &&
                s->header.len <= MAX_FEATURES && s->header.string_set == ETH_SS_FEATURES);
        if (is("strings_unavailable")) { errno = EOPNOTSUPP; return -1; }
        if (is("strings_error")) { errno = EIO; return -1; }
        for (uint32_t i = 0; i < s->header.len; ++i)
            (void)snprintf((char *)s->bytes + i * ETH_GSTRING_LEN, ETH_GSTRING_LEN, "fixture-feature-%" PRIu32, i);
        if (is("nonterminated_name")) memset(s->bytes, 'a', ETH_GSTRING_LEN);
        if (is("strings_cmd")) ++s->header.cmd;
        if (is("strings_set")) ++s->header.string_set;
        if (is("strings_len")) ++s->header.len;
    } else abort(); /* Never permits an ethtool setter or any other command. */
    return 0;
}
static void audit(void)
{
    require(!owned && socket_count <= 1 && model_feature_calls <= 3 &&
            model_feature_calls == feature_ioctl_calls && model_identity_calls == identity_ioctl_calls);
}
int main(int argc, char **argv)
{
    scenario = getenv("MXP_SCENARIO_TEST_ONLY");
    if (!scenario) scenario = "pass";
    if (atexit(audit)) abort();
    return checked_main(argc, argv);
}
