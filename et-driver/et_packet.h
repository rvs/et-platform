/* SPDX-License-Identifier: GPL-2.0 */
#ifndef ET_PACKET_H
#define ET_PACKET_H
#include <linux/types.h>

struct et_pci_dev;
struct et_packet;
struct et_bar_mapping;

/* Optional endpoint errors never unwind normal PCI/MSI/mgmt initialization. */
void et_packet_start(struct et_pci_dev *et_dev);
/* Terminal stop; no restart until cold firmware initialization and re-probe. */
void et_packet_stop(struct et_pci_dev *et_dev);
/* Only when MMIO is known accessible, before a planned management reset. */
void et_packet_quiesce(struct et_pci_dev *et_dev);
void et_packet_remove(struct et_pci_dev *et_dev);
/* Protect the firmware page from later management/ops rediscovery aliases. */
bool et_packet_region_conflicts(struct et_pci_dev *et_dev,
				const struct et_bar_mapping *mapping);

#endif
