/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause) */
#define _GNU_SOURCE
#include "packet_io.h"
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define QUEUE 8u
#define ACTIVE_WINDOW_NS 20000000u
struct slot { size_t len; unsigned char bytes[MXP_MAX_PAYLOAD]; };
struct queue { struct slot item[QUEUE]; unsigned head, count, high; };
static volatile sig_atomic_t stopping;
static void stop(int sig) { (void)sig; stopping = 1; }
static void help(void) {
    puts("mxp-tun (--device PATH | --unix PATH | --packet-fd N)\n"
         "        (--tun NAME | --tun-fd N) [--mtu N] [--duration-ms N]\n"
         "        [--active-poll-us N]\n"
         "Explicit TUN IP-packet bridge: IFF_TUN|IFF_NO_PI, no VNET_HDR/offloads.\n"
         "MTU1..1500, default1500; preconfigure interface MTU manually.\n"
         "8 packets per direction; nonblocking poll services RX while TX full.\n"
         "Default active-poll-us0: legacy10ms poll,1ms sleep after ALL positive polls.\n"
         "Opt-in50..10000us: high-resolution polls for20ms after useful progress;\n"
         "idle10ms; requested RX skips sleep; OUT-only sleeps N us active,1ms idle.\n"
         "Default duration10000ms on LOCAL CLOCK_MONOTONIC; guest timing provisional.\n"
         "SIGINT/TERM stops; neither exit nor fd close automatically quiesces.\n"
         "No addresses, routes, NAT, default-route or host-interface configuration.\n"
         "--tun-fd accepts an existing TUN fd or SOCK_SEQPACKET offline mock.\n"
         "No /dev/net/tun access unless --tun is explicitly supplied.");
}
static int tun_open(const char *name, unsigned mtu) {
    struct ifreq req; int fd, s;
    if (!*name || strlen(name) >= IFNAMSIZ) { errno = EINVAL; return fail("TUN name"); }
    fd = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return fail("open explicitly requested /dev/net/tun");
    memset(&req, 0, sizeof(req)); strcpy(req.ifr_name, name); req.ifr_flags = IFF_TUN | IFF_NO_PI;
    if (ioctl(fd, TUNSETIFF, &req) || ioctl(fd, TUNSETOFFLOAD, 0)) { fail("TUN attach/no offloads"); close(fd); return -1; }
    s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0 || ioctl(s, SIOCGIFMTU, &req) || req.ifr_mtu <= 0 || (unsigned)req.ifr_mtu > mtu) {
        if (s >= 0) close(s);
        close(fd); errno = EINVAL; return fail("TUN MTU must already be <= --mtu (no automatic configuration)");
    }
    close(s); return fd;
}
static int flush(struct queue *q, struct endpoint *dest) {
    if (!q->count) return 0;
    struct slot *s = &q->item[q->head]; int r = packet_write(dest, s->bytes, s->len);
    if (r > 0) { q->head = (q->head + 1) % QUEUE; q->count--; }
    return r;
}
static int fill(struct queue *q, struct endpoint *source, unsigned mtu) {
    unsigned char buf[MXP_MAX_PAYLOAD + 1]; size_t len;
    if (q->count == QUEUE) return 0;
    /* One extra byte detects over-MTU TUN reads instead of silent truncation. */
    int r = packet_read(source, buf, sizeof(buf), &len); if (r <= 0) return r;
    if (len > mtu) { errno = EMSGSIZE; return fail("bridge packet exceeds MTU (no truncation)"); }
    struct slot *s = &q->item[(q->head + q->count) % QUEUE];
    memcpy(s->bytes, buf, len); s->len = len; q->count++;
    if (q->high < q->count) q->high = q->count;
    return 1;
}
static int validate_tun_fd(struct endpoint *e, unsigned mtu) {
    struct ifreq req;
    if (e->socket) return 0; /* Explicit offline packet-fd fixture. */
    memset(&req, 0, sizeof(req));
    if (ioctl(e->fd, TUNGETIFF, &req)) return fail("--tun-fd is not a TUN fd");
    if ((req.ifr_flags & (IFF_TUN | IFF_TAP | IFF_NO_PI | IFF_VNET_HDR)) != (IFF_TUN | IFF_NO_PI)) {
        errno = EINVAL; return fail("existing TUN must use TUN|NO_PI and no VNET_HDR");
    }
    if (ioctl(e->fd, TUNSETOFFLOAD, 0)) return fail("existing TUN disable offloads");
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return fail("MTU query socket");
    int r = ioctl(s, SIOCGIFMTU, &req); close(s);
    if (r || req.ifr_mtu <= 0 || (unsigned)req.ifr_mtu > mtu) { errno = EINVAL; return fail("existing TUN MTU"); }
    return 0;
}
static struct timespec ns_timespec(uint64_t ns) {
    struct timespec t = { .tv_sec = (time_t)(ns / 1000000000u),
                          .tv_nsec = (long)(ns % 1000000000u) };
    return t;
}
/* Enabled mode only: preserve a finite yielding pause even across EINTR,
 * without sleeping beyond the local duration. Legacy keeps its old syscall
 * behavior (including its deliberately unchecked, non-restarted sleep). */
static int retry_pause(unsigned active_us, uint64_t active_until, uint64_t end) {
    uint64_t now = monotonic_ns();
    if (now >= end || stopping) return 0;
    uint64_t ns = now < active_until ? (uint64_t)active_us * 1000u : 1000000u;
    if (now < active_until && ns > active_until - now) ns = active_until - now;
    uint64_t until = now + (ns < end - now ? ns : end - now);
    while (!stopping && now < until) {
        struct timespec t = ns_timespec(until - now);
        if (!nanosleep(&t, NULL)) return 0;
        if (errno != EINTR) return fail("bridge retry sleep");
        now = monotonic_ns();
    }
    return 0;
}
int main(int argc, char **argv) {
    const char *device = NULL, *unix_path = NULL, *name = NULL;
    int fd = -1, tunfd = -1, ch, rc = 0;
    unsigned mtu = 1500, duration = 10000, active_us = 0;
    struct endpoint packet, tun; struct queue to_packet = {0}, to_tun = {0};
    static const struct option opts[] = {
        {"device",1,0,'d'}, {"unix",1,0,'u'}, {"packet-fd",1,0,'f'},
        {"tun",1,0,'t'}, {"tun-fd",1,0,'n'}, {"mtu",1,0,'m'}, {"duration-ms",1,0,'s'},
        {"active-poll-us",1,0,'a'}, {"help",0,0,'h'}, {0,0,0,0} };
    while ((ch = getopt_long(argc, argv, "", opts, NULL)) != -1) switch (ch) {
        case 'd': device = optarg; break; case 'u': unix_path = optarg; break;
        case 'f': fd = (int)parse_number(optarg, 0, INT_MAX); break;
        case 't': name = optarg; break;
        case 'n': tunfd = (int)parse_number(optarg, 0, INT_MAX); break;
        case 'm': mtu = (unsigned)parse_number(optarg, 1, MXP_MAX_PAYLOAD); break;
        case 's': duration = (unsigned)parse_number(optarg, 1, 3600000); break;
        case 'a':
            active_us = (unsigned)parse_number(optarg, 0, 10000);
            if (active_us && active_us < 50) {
                fprintf(stderr, "--active-poll-us requires 0 or50..10000\n"); return 2;
            }
            break;
        case 'h': help(); return 0; default: return 2;
    }
    if (optind != argc || (!!name + (tunfd >= 0)) != 1 || (fd >= 0 && fd == tunfd)) { help(); return 2; }
    signal(SIGPIPE, SIG_IGN); signal(SIGINT, stop); signal(SIGTERM, stop);
    if (endpoint_open(&packet, device, unix_path, fd)) return 1;
    if (name) tunfd = tun_open(name, mtu);
    if (tunfd < 0 || endpoint_fd(&tun, tunfd) || validate_tun_fd(&tun, mtu)) { close(packet.fd); return 1; }
    uint64_t start = monotonic_ns(), end = start + (uint64_t)duration * 1000000;
    uint64_t active_until = 0;
    int retry_readable = 0;
    while (!stopping && monotonic_ns() < end) {
        int progress = 0, r;
        r = flush(&to_packet, &packet); if (r < 0) { rc = 1; break; } progress |= r;
        r = flush(&to_tun, &tun); if (r < 0) { rc = 1; break; } progress |= r;
        r = fill(&to_packet, &tun, mtu); if (r < 0) { rc = 1; break; } progress |= r;
        r = fill(&to_tun, &packet, mtu); if (r < 0) { rc = 1; break; } progress |= r;
        /* Only whole-packet queue admission or successful forwarding renews
         * the window. Readiness, EAGAIN/ENOTCONN/EINTR and timeouts do not. */
        if (active_us && progress) {
            active_until = monotonic_ns() + ACTIVE_WINDOW_NS;
            retry_readable = 0;
        }
        if (!progress) {
            /* Service requested RX first, without sleep. If that hint yielded
             * no packet/progress, yield before repolling a possibly sticky
             * readable event. Neither false RX nor false OUT can busy-spin. */
            if (active_us && retry_readable) {
                retry_readable = 0;
                if (retry_pause(active_us, active_until, end)) { rc = 1; break; }
            }
            struct pollfd p[2] = { { .fd = packet.fd }, { .fd = tun.fd } };
            if (to_tun.count < QUEUE) p[0].events |= POLLIN;
            if (to_packet.count) p[0].events |= POLLOUT;
            if (to_packet.count < QUEUE) p[1].events |= POLLIN;
            if (to_tun.count) p[1].events |= POLLOUT;
            if (active_us) {
                uint64_t now = monotonic_ns();
                if (now >= end || stopping) break;
                uint64_t wait = now < active_until ? (uint64_t)active_us * 1000u : 10000000u;
                if (now < active_until && wait > active_until - now) wait = active_until - now;
                if (wait > end - now) wait = end - now;
                struct timespec timeout = ns_timespec(wait);
                r = ppoll(p, 2, &timeout, NULL);
            } else r = poll(p, 2, 10);
            if (r < 0 && errno != EINTR) { fail("bridge poll"); rc = 1; break; }
            if (r > 0) {
                int readable = 0;
                for (unsigned k = 0; k < 2; ++k) if ((p[k].revents & (POLLERR | POLLNVAL)) ||
                    ((p[k].revents & POLLHUP) && !(p[k].revents & POLLIN))) {
                    errno = ENODEV; fail("bridge endpoint fault/hangup"); rc = 1;
                }
                if (rc) break;
                for (unsigned k = 0; k < 2; ++k)
                    readable |= p[k].events & p[k].revents & POLLIN;
                /* Default is exactly the original positive-poll backoff,
                 * including RX. Only opt-in mode services RX without sleep. */
                if (!active_us) {
                    struct timespec pause = { .tv_nsec = 1000000 }; nanosleep(&pause, NULL);
                } else if (!readable) {
                    if (retry_pause(active_us, active_until, end)) { rc = 1; break; }
                } else retry_readable = 1;
            }
        }
    }
    printf("{\"command\":\"tun-bridge\",\"ok\":%s,\"packet_tx\":%"PRIu64",\"packet_rx\":%"PRIu64",\"tun_tx\":%"PRIu64",\"tun_rx\":%"PRIu64",\"tx_eagain\":%"PRIu64",\"to_packet_pending\":%u,\"to_tun_pending\":%u,\"to_packet_high\":%u,\"to_tun_high\":%u,\"elapsed_ns\":%"PRIu64"}\n",
        rc ? "false" : "true", packet.tx, packet.rx, tun.tx, tun.rx, packet.again,
        to_packet.count, to_tun.count, to_packet.high, to_tun.high, monotonic_ns() - start);
    /* Explicit finite shutdown: pending bounded userspace packets are counted
     * and discarded. No transport/session reset or delivery claim. */
    close(packet.fd); close(tun.fd); return rc;
}
