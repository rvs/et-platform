/* Copyright (c) 2026 Ainekko, Co.
 * SPDX-License-Identifier: Apache-2.0 */
#include <stdbool.h>
#include <stdint.h>
int vaultip_drv_trng_configuration(uint32_t identity);
int vaultip_drv_trng_get_random_number(uint32_t identity, void *dst, uint16_t size, bool raw);
