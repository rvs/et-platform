/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
 * TEST_ONLY shared ioctl fixture check, never a production/driver test.
 * Python supplies an inherited local seqpacket fd + offline preload shim.
 */
#include <transports/mxpacket/uapi.h>
#include <transports/mxpacket/abi.h>
#include <transports/mxpacket/api.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
static int checked(int fd, struct mxp_info *info) {
    memset(info, 0, sizeof(*info));
    return ioctl(fd, MXP_IOC_GET_INFO, info) || info->version != MXP_INFO_VERSION ||
           info->size != MXP_INFO_BYTES || info->local_state != MXP_STATE_QUIESCING ||
           info->ready != MXP_READY_HUP;
}
int main(int argc, char **argv) {
    struct mxp_info before, once, twice;
    if (argc != 2) return 2;
    int fd = atoi(argv[1]);
    if (ioctl(fd, MXP_IOC_GET_INFO, &before) || ioctl(fd, MXP_IOC_QUIESCE) || checked(fd, &once) ||
        ioctl(fd, MXP_IOC_QUIESCE) || checked(fd, &twice)) return 1;
    if (memcmp(before.firmware_id, once.firmware_id, sizeof(before.firmware_id)) ||
        memcmp(before.host_nonce, once.host_nonce, sizeof(before.host_nonce)) ||
        memcmp(before.guest_boot_id, once.guest_boot_id, sizeof(before.guest_boot_id)) ||
        memcmp(once.firmware_id, twice.firmware_id, sizeof(once.firmware_id)) ||
        memcmp(once.host_nonce, twice.host_nonce, sizeof(once.host_nonce)) ||
        memcmp(once.guest_boot_id, twice.guest_boot_id, sizeof(once.guest_boot_id)) ||
        once.tx_packets != before.tx_packets || twice.tx_packets != once.tx_packets ||
        twice.tx_sequence != before.tx_sequence || twice.rx_sequence != before.rx_sequence) return 1;
    puts("TEST_ONLY repeated QUIESCE + GET_INFO same fd is idempotent and preserves identity/counters");
    return 0;
}
