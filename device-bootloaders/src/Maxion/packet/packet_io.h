/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause) */
#ifndef MXP_PACKET_IO_H
#define MXP_PACKET_IO_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <transports/mxpacket/abi.h>
#include <transports/mxpacket/api.h>
#include <transports/mxpacket/uapi.h>
struct endpoint { int fd, socket; uint64_t tx, rx, tx_bytes, rx_bytes, again, not_up; };
uint64_t monotonic_ns(void);
uint64_t deadline_ms(unsigned ms);
int endpoint_open(struct endpoint *e, const char *device, const char *unix_path, int fd);
int endpoint_fd(struct endpoint *e, int fd);
int packet_read(struct endpoint *e, void *buf, size_t cap, size_t *len);
int packet_write(struct endpoint *e, const void *buf, size_t len);
int packet_wait(struct endpoint *e, short events, uint64_t deadline, int throttle);
int info_read(struct endpoint *e, struct mxp_info *info);
void info_json(const struct mxp_info *info);
void info_json_quiesce(const struct mxp_info *info);
void result_json(FILE *out, const char *command, const struct endpoint *e, uint64_t start, int ok, uint64_t checked);
int fail(const char *message);
uint64_t parse_number(const char *s, uint64_t min, uint64_t max);
void put64(unsigned char *p, uint64_t n);
uint64_t get64(const unsigned char *p);
#endif
