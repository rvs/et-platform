// SPDX-License-Identifier: GPL-2.0
/* Optional PC-MX packet endpoint. This is not a replacement PCI owner. */
#include <linux/capability.h>
#include <linux/compat.h>
#include <linux/crc32.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/kref.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/poll.h>
#include <linux/random.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/workqueue.h>
/* Upstream moved asm/unaligned.h to linux/unaligned.h in v6.12. */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 12, 0)
#include <linux/unaligned.h>
#else
#include <asm/unaligned.h>
#endif

#include "et_pci_dev.h"
#include "et_packet_discovery.h"
#include "transports/mxpacket/core.h"
#include "transports/mxpacket/netdev.h"
#include "transports/mxpacket/uapi.h"

#define ET_PACKET_RX_SLOTS 8
#define ET_PACKET_POLL_MS 2

static bool mx_packet;
module_param(mx_packet, bool, 0400);
MODULE_PARM_DESC(mx_packet, "Enable experimental PC-MX packet endpoint (default off; safe firmware capability required)");

static char *mx_packet_bdf = "";
module_param(mx_packet_bdf, charp, 0400);
MODULE_PARM_DESC(mx_packet_bdf, "Restrict packet startup to this exact PCI BDF (empty: all eligible devices)");

static bool mx_packet_netdev;
module_param(mx_packet_netdev, bool, 0400);
MODULE_PARM_DESC(mx_packet_netdev, "Use experimental native IP netdev instead of raw packet I/O (requires mx_packet=1)");
static unsigned int mx_packet_poll_us = MXP_NET_POLL_US_DEFAULT;
module_param(mx_packet_poll_us, uint, 0400);
MODULE_PARM_DESC(mx_packet_poll_us, "Native packet polling interval in microseconds (50..10000, default 250)");

struct et_packet_frame {
	u32 len;
	u8 bytes[MXP_MAX_PAYLOAD];
};

struct et_packet {
	struct kref ref;
	struct pci_dev *pdev;
	struct miscdevice misc;
	char name[32];
	struct mutex lock; /* sole serialization point for core/MMIO */
	struct mutex stop_lock;
	struct mutex read_lock;
	struct mutex write_lock;
	wait_queue_head_t wait;
	struct delayed_work work;
	void __iomem *io;
	struct mxp core;
	struct mxp_net *net;
	bool net_mode; /* fixed before publishing the control misc device */
	bool registered;
	bool opened;
	bool stopped;
	bool up;
	int error;
	u32 tx_free;
	u32 rx_head;
	u32 rx_count;
	struct et_packet_frame rx[ET_PACKET_RX_SLOTS];
	u8 read_buf[MXP_MAX_PAYLOAD];
	u8 write_buf[MXP_MAX_PAYLOAD];
};

static mxp_u32 et_packet_read32(void *cookie, mxp_u32 offset)
{
	struct et_packet *p = cookie;

	if (WARN_ON_ONCE((offset & 3) || offset > MXP_PAGE_BYTES - 4))
		return ~0U;
	return ioread32(p->io + offset);
}

static void et_packet_write32(void *cookie, mxp_u32 offset, mxp_u32 value)
{
	struct et_packet *p = cookie;

	if (WARN_ON_ONCE((offset & 3) || offset > MXP_PAGE_BYTES - 4))
		return;
	iowrite32(value, p->io + offset);
}

static void et_packet_order(void *cookie)
{
	/* Full local-memory + I/O ordering; no CPU acquire/release substitute. */
	mb();
}

static void et_packet_drain(void *cookie)
{
	struct et_packet *p = cookie;

	mb(); /* Order all earlier local/MMIO writes before completion read. */
	/* Immutable initialized word on the SAME SRAM target. PCI completion is
	 * conservative; actual NoC source/drain ordering still needs silicon proof.
	 */
	ioread32(p->io + MXP_M_MAGIC);
	mb(); /* Order completion before subsequent I/O/local operations. */
}

static const struct mxp_ops et_packet_io_ops = {
	.read32 = et_packet_read32,
	.write32 = et_packet_write32,
	.order = et_packet_order,
	.drain = et_packet_drain,
};

/* Called under lock. No MMIO on terminal local stop/AER/remove. */
static void et_packet_fail(struct et_packet *p, int error)
{
	if (!p->error)
		p->error = error;
	p->up = false;
	p->tx_free = 0;
	p->rx_count = 0; /* discard old-session local packets */
	wake_up_interruptible(&p->wait);
}

static int et_packet_result(enum mxp_result result)
{
	switch (result) {
	case MXP_OK:
		return 0;
	case MXP_AGAIN:
		return -EAGAIN;
	case MXP_NOT_UP:
		return -ENOTCONN;
	case MXP_SHORT:
		return -EMSGSIZE;
	case MXP_INVALID:
		return -EINVAL;
	default:
		return -EIO;
	}
}

static void et_packet_refresh(struct et_packet *p)
{
	struct mxp_status status;

	mxp_get_status(&p->core, &status);
	p->up = status.local_state == MXP_STATE_UP &&
		status.peer_state == MXP_STATE_UP;
	p->tx_free = p->up ? status.tx_free : 0;
	if (status.local_state == MXP_STATE_FAULT || status.peer_state == MXP_STATE_FAULT)
		et_packet_fail(p, -EIO);
	else if (status.local_state == MXP_STATE_QUIESCING ||
		 status.peer_state == MXP_STATE_QUIESCING)
		et_packet_fail(p, -EPIPE);
}

/* Fresh validation before frontend delivery/readiness, under lock. */
static int et_packet_check_live(struct et_packet *p)
{
	int result;

	if (p->error || p->stopped)
		return MXP_FAULTED;
	result = mxp_service(&p->core);
	et_packet_refresh(p);
	if (result == MXP_FAULTED || result == MXP_INVALID)
		et_packet_fail(p, -EIO);
	if (result == MXP_AGAIN)
		p->tx_free = 0; /* no optimistic credits from an unstable snapshot */
	return result;
}

/* Shared native pump calls both hooks holding lock. It is the only packet
 * producer/consumer in this mode; these hooks never run the raw worker.
 */
static int et_packet_net_service(void *cookie)
{
	struct et_packet *p = cookie;
	int result = et_packet_check_live(p);

	if (p->error || p->stopped)
		return p->error ? p->error : -ENODEV;
	if (result == MXP_OK && p->up)
		return 0;
	if (result == MXP_AGAIN || result == MXP_NOT_UP || result == MXP_OK)
		return -EAGAIN;
	et_packet_fail(p, -EIO);
	return p->error;
}

static void et_packet_net_result(void *cookie, int result)
{
	struct et_packet *p = cookie;

	et_packet_refresh(p);
	if (result != MXP_OK && result != MXP_AGAIN && result != MXP_NOT_UP)
		et_packet_fail(p, -EIO);
	if (result == MXP_AGAIN)
		p->tx_free = 0;
}

static const struct mxp_net_ops et_packet_net_ops = {
	.service = et_packet_net_service,
	.result = et_packet_net_result,
};

/* Native file descriptors are control-only. Check cached terminal flags before
 * EBUSY, even for zero/oversize I/O. No MMIO, copy or demand-prefetch here;
 * the native pump diagnoses new faults and wakes the control waiters.
 */
static int et_packet_native_io(struct et_packet *p)
{
	int ret;

	mutex_lock(&p->lock);
	ret = p->error ? p->error : p->stopped ? -ENODEV : -EBUSY;
	mutex_unlock(&p->lock);
	return ret;
}

/* Under lock, after fresh service. The RX hint is not validation: recv repeats
 * the core's generation/header/CRC checks and copy-before-credit publication.
 * Demand does at most one record, only into an empty FIFO; no drain loop or
 * scheduling change, so idle/full-TX progress remains the periodic worker's.
 */
static int et_packet_demand_rx(struct et_packet *p, int result)
{
	struct mxp_status status;
	struct et_packet_frame *frame;

	if (result != MXP_OK || p->stopped || p->error || !p->up || p->rx_count)
		return result;
	mxp_get_status(&p->core, &status);
	if (!status.rx_used)
		return result;
	frame = &p->rx[p->rx_head];
	result = mxp_recv(&p->core, frame->bytes, sizeof(frame->bytes), &frame->len);
	if (result == MXP_OK)
		p->rx_count++;
	else if (result != MXP_AGAIN && result != MXP_NOT_UP)
		et_packet_fail(p, -EIO);
	et_packet_refresh(p);
	if (result == MXP_AGAIN)
		p->tx_free = 0; /* recv's fresh service may have an unstable snapshot */
	/* poll_wait has already registered the caller. An unsuccessful transient
	 * must not self-wake it into immediate repoll; the periodic worker retries.
	 * Terminal refresh/fail paths already wake, including peer NOT_UP/stop.
	 */
	if (result == MXP_OK)
		wake_up_interruptible(&p->wait);
	return result;
}

static void et_packet_progress(struct work_struct *work)
{
	struct et_packet *p = container_of(to_delayed_work(work), struct et_packet, work);
	unsigned int budget = ET_PACKET_RX_SLOTS;
	int result;

	mutex_lock(&p->lock);
	if (p->net_mode || p->stopped || p->error)
		goto out;
	result = et_packet_check_live(p);
	/* RX and credit service are independent of TX fullness and file opens. */
	while (!p->error && p->up && p->rx_count < ET_PACKET_RX_SLOTS && budget--) {
		struct et_packet_frame *frame = &p->rx[(p->rx_head + p->rx_count) % ET_PACKET_RX_SLOTS];

		result = mxp_recv(&p->core, frame->bytes, sizeof(frame->bytes), &frame->len);
		if (result == MXP_AGAIN || result == MXP_NOT_UP)
			break;
		if (result != MXP_OK) {
			et_packet_fail(p, -EIO);
			break;
		}
		p->rx_count++;
	}
	if (!p->error)
		et_packet_refresh(p);
	wake_up_interruptible(&p->wait);
	if (!p->error && !p->stopped)
		schedule_delayed_work(&p->work, msecs_to_jiffies(ET_PACKET_POLL_MS));
out:
	mutex_unlock(&p->lock);
}

static void et_packet_free(struct kref *ref)
{
	struct et_packet *p = container_of(ref, struct et_packet, ref);

	pci_dev_put(p->pdev);
	kfree(p);
}

static int et_packet_open(struct inode *inode, struct file *file)
{
	struct et_packet *p = container_of(file->private_data, struct et_packet, misc);
	int ret = 0;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	mutex_lock(&p->lock);
	if (p->error || p->stopped)
		ret = p->error ? p->error : -ENODEV;
	else if (p->opened)
		ret = -EBUSY;
	else {
		p->opened = true;
		kref_get(&p->ref);
		file->private_data = p;
	}
	mutex_unlock(&p->lock);
	if (ret)
		return ret;
	return nonseekable_open(inode, file);
}

static int et_packet_release(struct inode *inode, struct file *file)
{
	struct et_packet *p = file->private_data;

	mutex_lock(&p->lock);
	p->opened = false;
	/* Session, ring indices, sequence and RX FIFO persist across opens. */
	mutex_unlock(&p->lock);
	kref_put(&p->ref, et_packet_free);
	return 0;
}

static ssize_t et_packet_read(struct file *file, char __user *buf, size_t count,
			     loff_t *pos)
{
	struct et_packet *p = file->private_data;
	u32 len;
	int ret;

	if (p->net_mode)
		return et_packet_native_io(p);
	if (!count)
		return -EINVAL;
	ret = mutex_lock_interruptible(&p->read_lock);
	if (ret)
		return ret;
	for (;;) {
		mutex_lock(&p->lock);
		ret = et_packet_check_live(p);
		ret = et_packet_demand_rx(p, ret);
		if (p->error) {
			ret = p->error;
			goto unlock;
		}
		if (ret == MXP_AGAIN) {
			ret = -EAGAIN;
			goto unlock;
		}
		if (!p->up) {
			ret = -ENOTCONN;
			goto unlock;
		}
		if (p->rx_count)
			break;
		mutex_unlock(&p->lock);
		if (file->f_flags & O_NONBLOCK) {
			ret = -EAGAIN;
			goto out;
		}
		ret = wait_event_interruptible(p->wait,
			READ_ONCE(p->error) || READ_ONCE(p->rx_count) || !READ_ONCE(p->up));
		if (ret)
			goto out;
	}
	len = p->rx[p->rx_head].len;
	if (count < len) {
		ret = -EMSGSIZE;
		goto unlock;
	}
	memcpy(p->read_buf, p->rx[p->rx_head].bytes, len);
	mutex_unlock(&p->lock);
	/* User faults must not hold the MMIO/removal mutex. The FIFO front stays
	 * reserved by read_lock until the whole packet has been copied.
	 */
	if (copy_to_user(buf, p->read_buf, len)) {
		ret = -EFAULT;
		goto out;
	}
	mutex_lock(&p->lock);
	ret = et_packet_check_live(p);
	if (p->error) {
		ret = p->error;
		goto unlock;
	}
	if (ret == MXP_AGAIN) {
		ret = -EAGAIN;
		goto unlock;
	}
	p->rx_head = (p->rx_head + 1) % ET_PACKET_RX_SLOTS;
	p->rx_count--;
	ret = len;
	if (!p->stopped)
		mod_delayed_work(system_wq, &p->work, 0);
unlock:
	mutex_unlock(&p->lock);
out:
	mutex_unlock(&p->read_lock);
	return ret;
}

static ssize_t et_packet_write(struct file *file, const char __user *buf,
			      size_t count, loff_t *pos)
{
	struct et_packet *p = file->private_data;
	int ret;

	if (p->net_mode)
		return et_packet_native_io(p);
	if (!count)
		return -EINVAL;
	if (count > MXP_MAX_PAYLOAD)
		return -EMSGSIZE;
	ret = mutex_lock_interruptible(&p->write_lock);
	if (ret)
		return ret;
	if (copy_from_user(p->write_buf, buf, count)) {
		ret = -EFAULT;
		goto out;
	}
	for (;;) {
		mutex_lock(&p->lock);
		if (p->error)
			ret = p->error;
		else {
			ret = et_packet_result(mxp_send(&p->core, p->write_buf, count));
			et_packet_refresh(p);
			if (p->error)
				ret = p->error;
			if (ret == -EIO)
				et_packet_fail(p, -EIO);
			else if (ret == -EAGAIN)
				p->tx_free = 0;
			if (!ret)
				ret = count; /* enqueue, not guaranteed delivery across reset */
		}
		mutex_unlock(&p->lock);
		if (ret != -EAGAIN || (file->f_flags & O_NONBLOCK))
			break;
		ret = wait_event_interruptible(p->wait,
			READ_ONCE(p->error) ||
			!READ_ONCE(p->up) ||
			(READ_ONCE(p->up) && READ_ONCE(p->tx_free) >=
			 MXP_HEADER_BYTES + ALIGN(count, 4)));
		if (ret)
			break;
	}
out:
	mutex_unlock(&p->write_lock);
	return ret;
}

static __poll_t et_packet_poll(struct file *file, poll_table *wait)
{
	struct et_packet *p = file->private_data;
	__poll_t mask = 0;
	int result;

	poll_wait(file, &p->wait, wait);
	mutex_lock(&p->lock);
	if (p->net_mode) {
		/* Cached terminal notification only. The native pump supplies
		 * fresh validation and fault wakeups; polling never touches MMIO.
		 */
		mask = (p->error || p->stopped) ? EPOLLERR | EPOLLHUP : 0;
		mutex_unlock(&p->lock);
		return mask;
	}
	result = et_packet_check_live(p);
	result = et_packet_demand_rx(p, result);
	if (p->error || p->stopped)
		mask = EPOLLERR | EPOLLHUP;
	else if (result != MXP_AGAIN) {
		if (p->rx_count)
			mask |= EPOLLIN | EPOLLRDNORM;
		/* Generic readiness: a minimum packet fits; MTU writes may block. */
		if (p->up && p->tx_free >= MXP_HEADER_BYTES + 4)
			mask |= EPOLLOUT | EPOLLWRNORM;
	}
	mutex_unlock(&p->lock);
	return mask;
}

static void et_packet_stop_object(struct et_packet *p, bool quiesce);

/* Refresh only a healthy mapping; after fault/unbind diagnostics are local. */
static long et_packet_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct et_packet *p = file->private_data;
	struct mxp_status status;
	struct mxp_diag diag;
	struct mxp_info info = { 0 };
	u32 i;

	if (cmd == MXP_IOC_QUIESCE) {
		/* fd owns p independently of PCI/devm lifetime. No worker/user-copy
		 * mutex held here; return only after cancellation and unmapping.
		 */
		et_packet_stop_object(p, true);
		return 0; /* local fence complete, not a peer/delivery guarantee */
	}
	if (cmd != MXP_IOC_GET_INFO)
		return -ENOTTY;
	BUILD_BUG_ON(sizeof(info) != MXP_INFO_BYTES);
	mutex_lock(&p->lock);
	(void)et_packet_check_live(p);
	mxp_get_status(&p->core, &status);
	mxp_get_diag(&p->core, &diag);
	info.version = MXP_INFO_VERSION;
	info.size = sizeof(info);
	info.role = MXP_HOST;
	info.local_state = status.local_state;
	info.peer_state = status.peer_state;
	info.fault_reason = status.fault_reason;
	if (p->error || p->stopped)
		info.ready = MXP_READY_ERROR | MXP_READY_HUP;
	else if (!p->net_mode) {
		if (p->rx_count)
			info.ready |= MXP_READY_READ;
		if (p->up && p->tx_free >= MXP_HEADER_BYTES + 4)
			info.ready |= MXP_READY_WRITE;
	}
	for (i = 0; i < 4; i++) {
		info.firmware_id[i] = status.firmware_id.word[i];
		info.host_nonce[i] = status.host_nonce.word[i];
		info.guest_boot_id[i] = status.guest_boot_id.word[i];
	}
	info.tx_free = p->tx_free;
	info.rx_used = p->stopped ? 0 : status.rx_used;
	info.tx_sequence = status.tx_sequence;
	info.rx_sequence = status.rx_sequence;
	/* Host has no guest CSR_TIME sample: flags/raw_time remain zero. */
	info.tx_packets = diag.tx_packets;
	info.rx_packets = diag.rx_packets;
	info.tx_bytes = diag.tx_bytes;
	info.rx_bytes = diag.rx_bytes;
	info.tx_full = diag.tx_full;
	info.rx_empty = diag.rx_empty;
	info.rx_short = diag.rx_short;
	info.faults = diag.faults;
	mutex_unlock(&p->lock);
	return copy_to_user((void __user *)arg, &info, sizeof(info)) ? -EFAULT : 0;
}

static const struct file_operations et_packet_fops = {
	.owner = THIS_MODULE,
	.open = et_packet_open,
	.release = et_packet_release,
	.read = et_packet_read,
	.write = et_packet_write,
	.poll = et_packet_poll,
	.unlocked_ioctl = et_packet_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = compat_ptr_ioctl,
#endif
	.llseek = NULL, /* nonseekable_open also disables positional I/O */
};

static void et_packet_stop_object(struct et_packet *p, bool quiesce)
{
	mutex_lock(&p->stop_lock);
	mutex_lock(&p->lock);
	if (!p->stopped) {
		/* Prevent all new MMIO operations before releasing their mutex.
		 * QUIESCE is one-way, not a fd close, ring reset or new session.
		 */
		p->stopped = true;
		if (quiesce && !p->error && p->io) {
			int result = mxp_shutdown(&p->core);

			et_packet_refresh(p);
			if (result != MXP_OK)
				et_packet_fail(p, -EIO);
		}
		et_packet_fail(p, quiesce ? -EPIPE : -ENODEV);
	}
	mutex_unlock(&p->lock);
	/* Never cancel while holding the worker's lock or user-copy mutexes.
	 * AER/remove passes false: no potentially dead MMIO. Live QUIESCE has
	 * already drained its final publication, or preserved a terminal fault.
	 */
	mxp_net_stop(p->net);
	cancel_delayed_work_sync(&p->work);
	mutex_lock(&p->lock);
	if (p->io) {
		iounmap(p->io);
		p->io = NULL;
	}
	mutex_unlock(&p->lock);
	mutex_unlock(&p->stop_lock);
}

/* stop_lock, not io_lock, serializes unregister against control-fd QUIESCE.
 * Destroy before dropping the device reference, including when an fd survives.
 */
static void et_packet_destroy_net(struct et_packet *p)
{
	struct mxp_net *net;

	mutex_lock(&p->stop_lock);
	net = p->net;
	p->net = NULL;
	mxp_net_destroy(net);
	mutex_unlock(&p->stop_lock);
}

void et_packet_stop(struct et_pci_dev *et_dev)
{
	mutex_lock(&et_dev->packet_lock);
	if (et_dev->packet)
		et_packet_stop_object(et_dev->packet, false);
	mutex_unlock(&et_dev->packet_lock);
}

void et_packet_quiesce(struct et_pci_dev *et_dev)
{
	struct et_packet *p;

	mutex_lock(&et_dev->packet_lock);
	p = et_dev->packet;
	if (p)
		et_packet_stop_object(p, true);
	mutex_unlock(&et_dev->packet_lock);
}

void et_packet_remove(struct et_pci_dev *et_dev)
{
	struct et_packet *p;

	mutex_lock(&et_dev->packet_lock);
	p = et_dev->packet;
	if (p) {
		et_packet_stop_object(p, false);
		et_packet_destroy_net(p);
		if (p->registered)
			misc_deregister(&p->misc);
		et_dev->packet = NULL;
		/* fd owns a ref; no et_dev/devm dereference from file operations. */
		kref_put(&p->ref, et_packet_free);
	}
	mutex_unlock(&et_dev->packet_lock);
}

bool et_packet_region_conflicts(struct et_pci_dev *et_dev,
				const struct et_bar_mapping *mapping)
{
	struct et_packet_resource resource;
	u64 start, end;

	if (!smp_load_acquire(&et_dev->packet_reserved)) /* Observe complete local reservation. */
		return false;
	if (mapping->bar >= PCI_STD_NUM_BARS)
		return true;
	resource.start = pci_resource_start(et_dev->pdev, mapping->bar);
	resource.length = pci_resource_len(et_dev->pdev, mapping->bar);
	if (!et_packet_range(&resource, mapping->bar_offset, mapping->size, &start, &end))
		return true;
	return start <= et_dev->packet_end && end >= et_dev->packet_start;
}

/* Read only established DIR windows. Never discover support from packet SRAM. */
static int et_packet_snapshot(void __iomem *dir, u8 *bytes, u32 *size)
{
	u32 word, off, length;

	if (!dir)
		return -ENODEV;
	word = ioread32(dir + 4);
	length = word & 0xffff;
	if (length < 16 || length > 512 || (length & 3))
		return -EINVAL;
	for (off = 0; off < length; off += 4)
		put_unaligned_le32(ioread32(dir + off), bytes + off);
	mb(); /* Separate complete safe-DIR snapshots. */
	for (off = 0; off < length; off += 4) {
		if (ioread32(dir + off) != get_unaligned_le32(bytes + off))
			return -EAGAIN;
	}
	mb(); /* Finish snapshot reads before inspecting/copying metadata. */
	*size = length;
	return 0;
}

/* Startup holds BOTH legacy init mutexes: discovered mappings, coverage and
 * their DIR pointers cannot change between validation and reservation install.
 */
static bool et_packet_existing_alias(struct et_pci_dev *et_dev, u64 start, u64 end,
				     const struct et_packet_resource resources[6])
{
	struct et_bar_region *region;
	struct et_mapped_region *mapped;
	u64 first, last;
	unsigned int i;

	/* Static DIR mappings do not have discovered-region list entries. */
	for (i = 0; i < IOMEM_REGIONS; i++) {
		const struct et_bar_mapping *mapping = &DIR_MAPPINGS[i];

		if (!et_packet_range(&resources[mapping->bar], mapping->bar_offset,
				     mapping->size, &first, &last) ||
		    (first <= end && last >= start))
			return true;
	}
	list_for_each_entry(region, &et_dev->bar_region_list, list) {
		if (region->region_start <= end && region->region_end >= start)
			return true;
	}
	/* Disabled-IO host-managed/DMA coverage has no bar_region_list node. */
	for (i = 0; i < MGMT_MEM_REGION_TYPE_NUM + OPS_MEM_REGION_TYPE_NUM; i++) {
		mapped = i < MGMT_MEM_REGION_TYPE_NUM ? &et_dev->mgmt.regions[i] :
			&et_dev->ops.regions[i - MGMT_MEM_REGION_TYPE_NUM];
		if (!mapped->is_valid || mapped->access.io_access || mapped->access.p2p_access ||
		    !mapped->size)
			continue;
		first = mapped->io.host_phys_addr;
		if (first > ~0ULL - (mapped->size - 1) ||
		    (first <= end && first + mapped->size - 1 >= start))
			return true;
	}
	return false;
}

static void et_packet_start_locked(struct et_pci_dev *et_dev)
{
	struct et_packet_resource resources[6];
	struct mxp_id firmware, nonce;
	struct et_packet *p;
	u8 *snapshots;
	u64 start, end;
	u32 size, word, i, nonzero = 0;
	int ret;

	if (!mx_packet || et_dev->packet)
		return;
	if (mx_packet_netdev &&
	    (mx_packet_poll_us < MXP_NET_POLL_US_MIN ||
	     mx_packet_poll_us > MXP_NET_POLL_US_MAX)) {
		ret = -EINVAL;
		goto warn;
	}
	/* Mapping after ordinary PCI/MSI + management startup avoids the firmware
	 * link-enable dependency. Require ops discovery too, including DMA/P2P
	 * coverage, even if no userspace operations client is open.
	 */
	if (!et_dev->mgmt.is_initialized || !et_dev->ops.is_initialized) {
		dev_warn(&et_dev->pdev->dev, "MX packet disabled: legacy DIR discovery incomplete\n");
		return;
	}
	snapshots = kzalloc(1024, GFP_KERNEL);
	if (!snapshots)
		return;
	for (i = 0; i < 6; i++) {
		resources[i].start = pci_resource_start(et_dev->pdev, i);
		resources[i].length = (pci_resource_flags(et_dev->pdev, i) & IORESOURCE_MEM) ?
			pci_resource_len(et_dev->pdev, i) : 0;
	}
	ret = et_packet_snapshot(et_dev->mgmt.dir, snapshots, &size);
	if (ret)
		goto free_snapshots;
	ret = et_packet_check_dir(snapshots, size, 1, MGMT_BOOT_STATUS_DEV_READY,
				  resources, &firmware);
	if (ret == 0) {
		/* Old/default-off firmware: no packet map or candidate reads. */
		kfree(snapshots);
		dev_info(&et_dev->pdev->dev, "MX packet capability absent; normal management retained\n");
		return;
	}
	if (ret != 1) {
		ret = -EINVAL;
		goto free_snapshots;
	}
	ret = et_packet_snapshot(et_dev->ops.dir, snapshots + 512, &size);
	if (ret)
		goto free_snapshots;
	if (et_packet_check_dir(snapshots + 512, size, 0, OPS_BOOT_STATUS_MM_READY,
				 resources, NULL) != 0) {
		ret = -EINVAL;
		goto free_snapshots;
	}
	if (!resources[ET_PACKET_CAP_BAR].start ||
	    resources[ET_PACKET_CAP_BAR].length != ET_PACKET_CAP_BAR_OFFSET + MXP_PAGE_BYTES ||
	    !et_packet_range(&resources[ET_PACKET_CAP_BAR], ET_PACKET_CAP_BAR_OFFSET,
			     MXP_PAGE_BYTES, &start, &end) ||
	    (start & (PAGE_SIZE - 1)) || MXP_PAGE_BYTES % PAGE_SIZE) {
		ret = -ERANGE;
		goto free_snapshots;
	}
	if (et_packet_existing_alias(et_dev, start, end, resources)) {
		ret = -EBUSY;
		goto free_snapshots;
	}
	kfree(snapshots);
	p = kzalloc(sizeof(*p), GFP_KERNEL);
	if (!p) {
		ret = -ENOMEM;
		goto warn;
	}
	kref_init(&p->ref);
	p->net_mode = mx_packet_netdev;
	p->pdev = pci_dev_get(et_dev->pdev);
	mutex_init(&p->lock);
	mutex_init(&p->stop_lock);
	mutex_init(&p->read_lock);
	mutex_init(&p->write_lock);
	init_waitqueue_head(&p->wait);
	INIT_DELAYED_WORK(&p->work, et_packet_progress);
	if (!rng_is_initialized()) {
		ret = -EAGAIN;
		goto free_packet;
	}
	/* Immutable local reservation also excludes later ops/MM rediscovery
	 * aliases, even after packet failure/stop. This is kernel memory only,
	 * never a peer-visible atomic operation or a ring-index reset.
	 */
	et_dev->packet_start = start;
	et_dev->packet_end = end;
	smp_store_release(&et_dev->packet_reserved, true); /* Publish both physical bounds. */
	/* Strict UC (not ioremap/WC or prefetch-sensitive et_map_bar). x86 PAT
	 * rejects conflicting WC cache-type reservations. Descriptor checks also
	 * exclude all driver-managed aliases, including disabled-IO/P2P windows.
	 */
	p->io = ioremap_uc(start, MXP_PAGE_BYTES);
	if (!p->io) {
		ret = -ENOMEM;
		goto free_packet;
	}
	/* External capability must identify THIS initialized page before attach
	 * publishes nonce/HOST_MAP. Never accept a stale page-generation marker.
	 */
	for (i = 0; i < 4; i++) {
		word = ioread32(p->io + MXP_M_FW_ID + 4 * i);
		if (word != firmware.word[i]) {
			ret = -ESTALE;
			goto unmap;
		}
	}
	mb(); /* Order page-identity verification before attach/publication. */
	get_random_bytes(&nonce, sizeof(nonce));
	for (i = 0; i < 4; i++)
		nonzero |= nonce.word[i];
	if (!nonzero) {
		ret = -EIO;
		goto unmap;
	}
	ret = et_packet_result(mxp_attach(&p->core, &et_packet_io_ops, p, MXP_HOST, &nonce));
	if (ret)
		goto unmap;
	/* Native helper must exist before misc_register can expose QUIESCE. */
	if (p->net_mode) {
		p->net = mxp_net_create(&et_dev->pdev->dev, "etmx%d", &p->lock,
				      &p->core, &et_packet_net_ops, p, mx_packet_poll_us);
		if (IS_ERR(p->net)) {
			ret = PTR_ERR(p->net);
			p->net = NULL;
			goto stop_attached;
		}
	}
	snprintf(p->name, sizeof(p->name), "et%u_mx_packet", et_dev->devnum);
	p->misc.minor = MISC_DYNAMIC_MINOR;
	p->misc.name = p->name;
	p->misc.fops = &et_packet_fops;
	p->misc.mode = 0600;
	p->misc.parent = &et_dev->pdev->dev;
	ret = misc_register(&p->misc);
	if (ret) {
		/* We already own an offer. Stop it, never reset it for another try. */
		goto stop_attached;
	}
	p->registered = true;
	et_dev->packet = p;
	if (!p->net_mode)
		schedule_delayed_work(&p->work, 0);
	dev_info(&et_dev->pdev->dev, "MX packet endpoint %s enabled; cold-reset recovery only\n", p->name);
	return;
stop_attached:
	et_packet_stop_object(p, true);
	et_packet_destroy_net(p);
	goto free_packet;
unmap:
	iounmap(p->io);
free_packet:
	kref_put(&p->ref, et_packet_free);
	goto warn;
free_snapshots:
	kfree(snapshots);
warn:
	dev_warn(&et_dev->pdev->dev, "MX packet disabled (%d); normal management retained\n", ret);
}

void et_packet_start(struct et_pci_dev *et_dev)
{
	if (!mx_packet)
		return;
	/* Exact canonical PCI name only: no partial matches or normalization.
	 * Reject before any packet DIR snapshot, RNG, mapping or publication.
	 */
	if (mx_packet_bdf[0] && strcmp(mx_packet_bdf, pci_name(et_dev->pdev)))
		return;
	mutex_lock(&et_dev->packet_lock);
	/* Legacy map/install and destroy paths hold their respective init mutex.
	 * Taking both makes snapshot + old-coverage checks + reservation atomic
	 * with every existing driver mapping/coverage installation path.
	 */
	mutex_lock(&et_dev->mgmt.init_mutex);
	mutex_lock(&et_dev->ops.init_mutex);
	et_packet_start_locked(et_dev);
	mutex_unlock(&et_dev->ops.init_mutex);
	mutex_unlock(&et_dev->mgmt.init_mutex);
	mutex_unlock(&et_dev->packet_lock);
}
