/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * Shared userland read-only identity/JSON helpers. Caller provides fail().
 */
struct net_identity { int index, mtu; unsigned short type, flags; };
static const char *interface = "", *stage = "arguments";
static int control_fd = -1, cleanup_errno;
static unsigned identity_ioctl_calls;
static struct net_identity identity;
static void fail(const char *, int);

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

static void close_slot(int *slot)
{
    if (*slot >= 0) {
        int old = *slot;
        *slot = -1;
        if (close(old) && !cleanup_errno) cleanup_errno = errno;
    }
}

static void make_ifreq(struct ifreq *ifr)
{
    memset(ifr, 0, sizeof(*ifr));
    memcpy(ifr->ifr_name, "mxp0", sizeof("mxp0"));
}

static void query_identity(int need_mtu, struct net_identity *out)
{
    struct ifreq ifr;
    memset(out, 0, sizeof(*out));
    make_ifreq(&ifr); ++identity_ioctl_calls;
    if (ioctl(control_fd, SIOCGIFINDEX, &ifr)) fail("SIOCGIFINDEX mxp0", errno);
    out->index = ifr.ifr_ifindex;
    if (out->index <= 0) fail("invalid mxp0 interface index", EPROTO);
    make_ifreq(&ifr); ++identity_ioctl_calls;
    if (ioctl(control_fd, SIOCGIFHWADDR, &ifr)) fail("SIOCGIFHWADDR mxp0", errno);
    out->type = ifr.ifr_hwaddr.sa_family;
    if (out->type != ARPHRD_NONE) fail("mxp0 must be native ARPHRD_NONE", EPROTOTYPE);
    make_ifreq(&ifr); ++identity_ioctl_calls;
    if (ioctl(control_fd, SIOCGIFFLAGS, &ifr)) fail("SIOCGIFFLAGS mxp0", errno);
    out->flags = (unsigned short)ifr.ifr_flags;
    if (need_mtu) {
        make_ifreq(&ifr); ++identity_ioctl_calls;
        if (ioctl(control_fd, SIOCGIFMTU, &ifr)) fail("SIOCGIFMTU mxp0", errno);
        out->mtu = ifr.ifr_mtu;
        if (out->mtu < 68 || out->mtu > 1500) fail("native MTU must be 68..1500", EPROTO);
    }
}
