/* SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause) */
#ifndef MXP_BOOTSTRAP_H
#define MXP_BOOTSTRAP_H
#include "packet_io.h"
int bootstrap_produce(struct endpoint *e, const char *output, uint64_t deadline);
#endif
