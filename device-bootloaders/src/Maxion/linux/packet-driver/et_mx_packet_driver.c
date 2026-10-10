// SPDX-License-Identifier: GPL-2.0-only
/* CPU-copy PC-MX packet endpoint. Never probes without external bootstrap proof.
 * Session and MMIO ownership belong to the kernel, not the open file.
 */
#include <linux/capability.h>
#include <linux/compat.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/kref.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/random.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <asm/timex.h>
#include "core.h"
#include "discovery.h"
#include "netdev.h"
#include "uapi.h"

#define MXP_RX_SLOTS 8
#define MXP_POLL_MS 2
#define MXP_PHYS_BASE ET_PACKET_CAP_DEVICE_BASE

static bool netdev;
module_param(netdev, bool, 0444);
MODULE_PARM_DESC(netdev, "Use native IP netdev instead of raw packet data fd");
static unsigned int poll_us = MXP_NET_POLL_US_DEFAULT;
module_param(poll_us, uint, 0444);
MODULE_PARM_DESC(poll_us, "Native transport poll interval in microseconds (50..10000)");

struct mxp_local_packet {
	u32 length;
	u8 data[MXP_MAX_PAYLOAD];
};

struct mxp_device {
	struct miscdevice misc;
	struct kref ref;
	struct mutex io_lock;
	struct mutex stop_lock;
	struct mutex read_lock;
	struct mutex write_lock;
	wait_queue_head_t wait;
	struct delayed_work worker;
	void __iomem *page;
	struct mxp core;
	struct mxp_net *net;
	struct mxp_status status;
	struct mxp_id firmware;
	struct mxp_local_packet rx[MXP_RX_SLOTS];
	u32 rx_head, rx_count, progress;
	bool owner, stopping, fault, up, attached, native;
	int error, stop_error;
};

/* Every SRAM transaction is a single aligned 32-bit device access. readl and
 * writel perform LE conversion; never memcpy/copy_toio/__raw_readl here.
 */
static mxp_u32 mxp_read32(void *cookie, mxp_u32 offset)
{
	struct mxp_device *d = cookie;

	if (WARN_ON_ONCE((offset & 3) || offset > MXP_PAGE_BYTES - 4))
		return ~0U;
	return readl(d->page + offset);
}

static void mxp_write32(void *cookie, mxp_u32 offset, mxp_u32 value)
{
	struct mxp_device *d = cookie;

	if (WARN_ON_ONCE((offset & 3) || offset > MXP_PAGE_BYTES - 4))
		return;
	writel(value, d->page + offset);
}

static void guest_mxp_order(void *cookie)
{
	mb(); /* full RISC-V memory AND I/O ordering, not smp_mb */
}

static void guest_mxp_drain(void *cookie)
{
	struct mxp_device *d = cookie;

	mb();
	/* Immutable, initialized same-page SRAM word: no read-to-clear side effects. */
	(void)readl(d->page + MXP_M_MAGIC);
	mb();
}

static const struct mxp_ops mxp_mmio_ops = {
	.read32 = mxp_read32,
	.write32 = mxp_write32,
	.order = guest_mxp_order,
	.drain = guest_mxp_drain,
};

static void mxp_free(struct kref *ref)
{
	struct mxp_device *d = container_of(ref, struct mxp_device, ref);

	kfree(d);
}

/* Call with io_lock held. Faults are terminal and discard local old-session RX. */
static void mxp_set_fault(struct mxp_device *d, int error)
{
	d->fault = true;
	if (!d->error)
		d->error = error;
	if (!d->attached) {
		d->status.local_state = MXP_STATE_FAULT;
		if (!d->status.fault_reason)
			d->status.fault_reason = MXP_FAULT_INITIAL;
	}
	d->up = false;
	d->rx_count = 0;
	wake_up_interruptible(&d->wait);
}

/* Core integration wrappers are intentionally thin: ABI/lifecycle belong to
 * et-common-libs, copied verbatim by install-packet-overlay.py.
 */
static void mxp_refresh(struct mxp_device *d)
{
	mxp_get_status(&d->core, &d->status);
	d->up = d->status.local_state == MXP_STATE_UP &&
		d->status.peer_state == MXP_STATE_UP;
	if (d->status.local_state == MXP_STATE_FAULT ||
	    d->status.peer_state == MXP_STATE_FAULT)
		mxp_set_fault(d, -EIO);
	else if (d->status.local_state == MXP_STATE_QUIESCING ||
		 d->status.peer_state == MXP_STATE_QUIESCING)
		mxp_set_fault(d, -EPIPE);
}

static int mxp_validate(struct mxp_device *d)
{
	int result = MXP_NOT_UP;

	if (!d->stopping && !d->fault && d->attached) {
		result = mxp_service(&d->core);
		if (result == MXP_FAULTED || result == MXP_INVALID)
			mxp_set_fault(d, -EIO);
		mxp_refresh(d);
	}
	return result;
}

/* Shared native pump callbacks run with io_lock held. Deferred entropy and
 * trusted firmware matching are the same attach gates as the raw worker.
 * Neither control-fd polling nor a raw worker pumps the native transport.
 */
static int guest_net_service(void *cookie)
{
	struct mxp_device *d = cookie;
	struct mxp_id boot;
	int result;

	if (d->stopping)
		return d->stop_error;
	if (d->fault)
		return d->error;
	if (!d->attached) {
		if (!rng_is_initialized())
			return -EAGAIN;
		get_random_bytes(&boot, sizeof(boot));
		if (!(boot.word[0] | boot.word[1] | boot.word[2] | boot.word[3]))
			return -EAGAIN;
		result = mxp_attach(&d->core, &mxp_mmio_ops, d, MXP_GUEST, &boot);
		if (result == MXP_AGAIN)
			return -EAGAIN;
		mxp_get_status(&d->core, &d->status);
		if (result != MXP_OK ||
		    memcmp(&d->status.firmware_id, &d->firmware, sizeof(d->firmware))) {
			/* Attach is read-only. Never publish into an untrusted page. */
			if (result == MXP_OK)
				d->status.fault_reason = MXP_FAULT_IDENTITY;
			mxp_set_fault(d, -EIO);
			return d->error;
		}
		d->attached = true;
	}
	result = mxp_validate(d);
	if (d->fault)
		return d->error;
	return result == MXP_OK && d->up ? 0 : -EAGAIN;
}

static void guest_net_result(void *cookie, int result)
{
	struct mxp_device *d = cookie;

	if (d->stopping || d->fault)
		return;
	mxp_refresh(d);
	if (result != MXP_OK && result != MXP_AGAIN && result != MXP_NOT_UP)
		mxp_set_fault(d, -EIO);
	/* No raw work scheduling or FIFO: the helper owns native RX/TX. */
}

static const struct mxp_net_ops guest_net_ops = {
	.service = guest_net_service,
	.result = guest_net_result,
};

/* Native raw operations must reject before length checks or usercopy. Cached
 * terminal errors take precedence; this gate itself never performs MMIO.
 */
static int mxp_native_raw_error(struct mxp_device *d)
{
	int result;

	mutex_lock(&d->io_lock);
	result = d->stopping ? d->stop_error : d->fault ? d->error : -EBUSY;
	mutex_unlock(&d->io_lock);
	return result;
}

/* io_lock held, immediately after fresh validation. A successful RX hint only
 * permits one recv into an EMPTY FIFO; recv still freshly validates generation,
 * header, CRC and copy-before-credit. No loop/kick: periodic worker unchanged.
 */
static int mxp_demand_rx(struct mxp_device *d, int result)
{
	struct mxp_local_packet *p;
	mxp_u32 length;

	if (result != MXP_OK || d->stopping || d->fault || !d->attached ||
	    !d->up || d->rx_count || !d->status.rx_used)
		return result;
	p = &d->rx[d->rx_head];
	result = mxp_recv(&d->core, p->data, sizeof(p->data), &length);
	if (result == MXP_OK) {
		p->length = length;
		d->rx_count++;
	} else if (result != MXP_AGAIN && result != MXP_NOT_UP) {
		mxp_set_fault(d, -EIO);
	}
	mxp_refresh(d);
	/* Notify committed RX (and freshly validated TX credits), not a transient
	 * attempt: poll_wait already registered this caller, so waking on AGAIN
	 * could create immediate unbounded repolls. The unchanged worker supplies
	 * future retries/credit wakes; terminal refresh/fault paths already wake.
	 */
	if (result == MXP_OK) {
		d->progress++;
		wake_up_interruptible(&d->wait);
	}
	return result;
}

static void mxp_worker(struct work_struct *work)
{
	struct mxp_device *d = container_of(to_delayed_work(work),
					 struct mxp_device, worker);
	unsigned int budget = MXP_RX_SLOTS;
	struct mxp_id boot;
	int result;

	mutex_lock(&d->io_lock);
	if (d->native || d->stopping || d->fault)
		goto unlock;
	if (!d->attached) {
		/* Do not stall Linux boot waiting for entropy, nor invent predictable
		 * session identities. No SRAM access until the kernel CSPRNG is ready.
		 */
		if (!rng_is_initialized())
			goto reschedule;
		get_random_bytes(&boot, sizeof(boot));
		if (!(boot.word[0] | boot.word[1] | boot.word[2] | boot.word[3]))
			goto reschedule;
		result = mxp_attach(&d->core, &mxp_mmio_ops, d, MXP_GUEST, &boot);
		if (result == MXP_AGAIN)
			goto reschedule; /* read-only concurrent attach preflight */
		mxp_get_status(&d->core, &d->status);
		if (result != MXP_OK ||
		    memcmp(&d->status.firmware_id, &d->firmware, sizeof(d->firmware))) {
			/* Attach publishes nothing for guest. Do not shutdown/write a
			 * generation not vouched for by the trusted handoff.
			 */
			if (result == MXP_OK)
				d->status.fault_reason = MXP_FAULT_IDENTITY;
			mxp_set_fault(d, -EIO);
			goto unlock;
		}
		d->attached = true;
	}
	result = mxp_service(&d->core);
	if (result == MXP_FAULTED) {
		mxp_set_fault(d, -EIO);
		goto unlock;
	}
	mxp_refresh(d);
	/* RX is serviced regardless of TX credits; bounded local queue. */
	while (d->up && !d->fault && d->rx_count < MXP_RX_SLOTS && budget--) {
		struct mxp_local_packet *p = &d->rx[(d->rx_head + d->rx_count) % MXP_RX_SLOTS];
		mxp_u32 length;

		result = mxp_recv(&d->core, p->data, sizeof(p->data), &length);
		if (result == MXP_AGAIN || result == MXP_NOT_UP)
			break;
		if (result != MXP_OK) {
			mxp_set_fault(d, -EIO);
			break;
		}
		p->length = length;
		d->rx_count++;
	}
	if (!d->fault)
		mxp_refresh(d);
	d->progress++;
	wake_up_interruptible(&d->wait);
reschedule:
	if (!d->stopping && !d->fault)
		schedule_delayed_work(&d->worker, msecs_to_jiffies(MXP_POLL_MS));
unlock:
	mutex_unlock(&d->io_lock);
}

static int mxp_open(struct inode *inode, struct file *file)
{
	struct mxp_device *d = container_of(file->private_data, struct mxp_device, misc);
	int result = 0;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (mutex_lock_interruptible(&d->io_lock))
		return -ERESTARTSYS;
	if (d->stopping)
		result = d->stop_error;
	else if (d->fault)
		result = d->error;
	else if (d->owner)
		result = -EBUSY;
	else {
		d->owner = true;
		kref_get(&d->ref);
		file->private_data = d;
	}
	mutex_unlock(&d->io_lock);
	if (result)
		return result;
	return nonseekable_open(inode, file);
}

static int mxp_release(struct inode *inode, struct file *file)
{
	struct mxp_device *d = file->private_data;

	mutex_lock(&d->io_lock);
	d->owner = false;
	/* Do not touch SRAM, indices or session; queued RX survives client reopen. */
	mutex_unlock(&d->io_lock);
	kref_put(&d->ref, mxp_free);
	return 0;
}

static ssize_t mxp_read(struct file *file, char __user *buf, size_t count, loff_t *off)
{
	struct mxp_device *d = file->private_data;
	u8 packet[MXP_MAX_PAYLOAD];
	u32 length;
	ssize_t result;

	if (d->native)
		return mxp_native_raw_error(d);
	if (!count)
		return -EINVAL;
	if (mutex_lock_interruptible(&d->read_lock))
		return -ERESTARTSYS;
	for (;;) {
		if (mutex_lock_interruptible(&d->io_lock)) {
			result = -ERESTARTSYS;
			break;
		}
		result = mxp_validate(d);
		result = mxp_demand_rx(d, result);
		if (d->stopping || d->fault || !d->up) {
			result = d->stopping ? d->stop_error : d->fault ? d->error : -ENOTCONN;
			mutex_unlock(&d->io_lock);
			break;
		}
		if (result == MXP_AGAIN) {
			result = -EAGAIN;
			mutex_unlock(&d->io_lock);
			break;
		}
		if (d->rx_count) {
			struct mxp_local_packet *p = &d->rx[d->rx_head];

			length = p->length;
			if (count < length) {
				result = -EMSGSIZE; /* leave packet intact */
				mutex_unlock(&d->io_lock);
				break;
			}
			memcpy(packet, p->data, length);
			mutex_unlock(&d->io_lock);
			if (copy_to_user(buf, packet, length)) {
				result = -EFAULT; /* retry may read the same packet */
				break;
			}
			mutex_lock(&d->io_lock);
			result = mxp_validate(d);
			if (d->fault || d->stopping) {
				result = d->stopping ? d->stop_error : d->error;
			} else if (result == MXP_AGAIN) {
				result = -EAGAIN; /* retain packet on unstable validation */
			} else {
				d->rx_head = (d->rx_head + 1) % MXP_RX_SLOTS;
				d->rx_count--;
				result = length;
				/* Kick RX after freeing a local slot, even if TX is full. */
				mod_delayed_work(system_wq, &d->worker, 0);
			}
			mutex_unlock(&d->io_lock);
			break;
		}
		mutex_unlock(&d->io_lock);
		if (file->f_flags & O_NONBLOCK) {
			result = -EAGAIN;
			break;
		}
		result = wait_event_interruptible(d->wait, READ_ONCE(d->rx_count) ||
			READ_ONCE(d->fault) || READ_ONCE(d->stopping) || !READ_ONCE(d->up));
		if (result)
			break;
	}
	mutex_unlock(&d->read_lock);
	return result;
}

static ssize_t mxp_write(struct file *file, const char __user *buf, size_t count, loff_t *off)
{
	struct mxp_device *d = file->private_data;
	u8 packet[MXP_MAX_PAYLOAD];
	u32 progress;
	ssize_t result;
	int sent, terminal;

	if (d->native)
		return mxp_native_raw_error(d);
	if (count < MXP_MIN_PAYLOAD)
		return -EINVAL;
	if (count > MXP_MAX_PAYLOAD)
		return -EMSGSIZE;
	if (mutex_lock_interruptible(&d->write_lock))
		return -ERESTARTSYS;
	if (copy_from_user(packet, buf, count)) {
		result = -EFAULT;
		goto done;
	}
	for (;;) {
		if (mutex_lock_interruptible(&d->io_lock)) {
			result = -ERESTARTSYS;
			break;
		}
		if (d->stopping || d->fault || !d->up) {
			result = d->stopping ? d->stop_error : d->fault ? d->error : -ENOTCONN;
			mutex_unlock(&d->io_lock);
			break;
		}
		sent = mxp_send(&d->core, packet, count);
		mxp_refresh(d);
		terminal = d->error;
		progress = d->progress;
		mutex_unlock(&d->io_lock);
		if (sent == MXP_OK) {
			result = count; /* enqueue completion, not delivery guarantee */
			break;
		}
		if (terminal) {
			result = terminal;
			break;
		}
		if (sent != MXP_AGAIN) {
			result = sent == MXP_NOT_UP ? -ENOTCONN : -EIO;
			break;
		}
		if (file->f_flags & O_NONBLOCK) {
			result = -EAGAIN;
			break;
		}
		/* AGAIN can also mean a changing peer snapshot, not just no credits.
		 * Await a worker pass instead of spinning on a stale tx_free snapshot.
		 */
		result = wait_event_interruptible(d->wait,
			READ_ONCE(d->progress) != progress || READ_ONCE(d->fault) ||
			READ_ONCE(d->stopping) || !READ_ONCE(d->up));
		if (result)
			break;
	}
done:
	mutex_unlock(&d->write_lock);
	return result;
}

static __poll_t mxp_poll(struct file *file, poll_table *wait)
{
	struct mxp_device *d = file->private_data;
	__poll_t result = 0;
	int live;

	poll_wait(file, &d->wait, wait);
	mutex_lock(&d->io_lock);
	if (d->native) {
		/* Native pump owns fresh validation; control poll is terminal only. */
		if (d->stopping || d->fault)
			result = EPOLLERR | EPOLLHUP;
		goto unlock;
	}
	live = mxp_validate(d);
	live = mxp_demand_rx(d, live);
	if (d->stopping || d->fault)
		result = EPOLLERR | EPOLLHUP;
	else if (d->up && live == MXP_OK) {
		if (d->rx_count)
			result |= EPOLLIN | EPOLLRDNORM;
		/* Poll promises room for a minimum packet, not necessarily MTU-sized. */
		if (d->status.tx_free >= ALIGN(MXP_HEADER_BYTES + MXP_MIN_PAYLOAD, 4))
			result |= EPOLLOUT | EPOLLWRNORM;
	}
unlock:
	mutex_unlock(&d->io_lock);
	return result;
}

/* Local-only, one-way termination. No userspace-copy mutex is acquired, so a
 * blocked client cannot prevent shutdown. Serializing complete stop operations
 * also prevents an idempotent ioctl racing remove from returning before work
 * cancellation has completed. The fd's kref makes this independent of pdev.
 */
static void mxp_stop_device(struct mxp_device *d, int error)
{
	mutex_lock(&d->stop_lock);
	mutex_lock(&d->io_lock);
	if (!d->stopping) {
		d->stopping = true; /* fence every new core call before draining */
		d->stop_error = error;
		d->up = false;
		d->rx_count = 0; /* discard local pending RX, no delivery promise */
		if (d->attached && !d->fault) {
			/* Shared core checks generation/revocation before publication;
			 * every publication drains. Never reset any page/index.
			 * A frontend-only fault may leave core cached UP: the fault
			 * fence still forbids even shutdown MMIO. Retain diagnostics.
			 */
			mxp_shutdown(&d->core);
			mxp_get_status(&d->core, &d->status);
		} else if (!d->fault) {
			/* No page ownership/issued writes: cache local stop only. */
			d->status.local_state = MXP_STATE_QUIESCING;
		}
	} else if (error == -ENODEV) {
		/* Physical teardown supersedes an earlier voluntary local stop. */
		d->stop_error = -ENODEV;
	}
	wake_up_interruptible(&d->wait);
	mutex_unlock(&d->io_lock);
	/* Both pumps take io_lock; cancellation/join MUST follow its release. */
	cancel_delayed_work_sync(&d->worker);
	mxp_net_stop(d->net);
	mutex_unlock(&d->stop_lock);
}

/* Serialize pointer retirement with repeated control-FD QUIESCE. Native
 * callbacks never take stop_lock; unregister/destroy must not hold io_lock.
 */
static void mxp_destroy_net(struct mxp_device *d)
{
	mutex_lock(&d->stop_lock);
	mxp_net_destroy(d->net);
	d->net = NULL;
	mutex_unlock(&d->stop_lock);
}

/* Read-only, fixed-width snapshots: safe after terminal fault/removal. The time
 * CSR sample is raw hardware ticks, NOT wall time, ns or a calibrated timebase.
 */
static long mxp_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct mxp_device *d = file->private_data;
	struct mxp_status status = { 0 };
	struct mxp_diag diag = { 0 };
	struct mxp_info info = { 0 };
	unsigned int i;

	if (cmd == MXP_IOC_QUIESCE) {
		mxp_stop_device(d, -EPIPE);
		return 0;
	}
	if (cmd != MXP_IOC_GET_INFO)
		return -ENOTTY;
	_Static_assert(sizeof(info) == MXP_INFO_BYTES, "shared ioctl layout drift");
	mutex_lock(&d->io_lock);
	if (d->attached) {
		/* No MMIO in GET_INFO, including after mapping teardown. */
		mxp_get_status(&d->core, &status);
		mxp_get_diag(&d->core, &diag);
	} else {
		status = d->status;
	}
	info.version = MXP_INFO_VERSION;
	info.size = sizeof(info);
	info.role = MXP_GUEST;
	info.local_state = status.local_state;
	info.peer_state = status.peer_state;
	info.fault_reason = status.fault_reason;
	if (d->stopping || d->fault)
		info.ready = MXP_READY_ERROR | MXP_READY_HUP;
	else if (!d->native && d->up) {
		if (d->rx_count)
			info.ready |= MXP_READY_READ;
		if (status.tx_free >= ALIGN(MXP_HEADER_BYTES + MXP_MIN_PAYLOAD, 4))
			info.ready |= MXP_READY_WRITE;
	}
	for (i = 0; i < 4; i++) {
		info.firmware_id[i] = status.firmware_id.word[i];
		info.host_nonce[i] = status.host_nonce.word[i];
		info.guest_boot_id[i] = status.guest_boot_id.word[i];
	}
	info.tx_free = d->up ? status.tx_free : 0;
	info.rx_used = status.rx_used;
	info.tx_sequence = status.tx_sequence;
	info.rx_sequence = status.rx_sequence;
	info.flags = MXP_INFO_RAW_TIME_VALID;
	mb();
	info.raw_time = get_cycles64(); /* rv64 S-mode: csr_read(CSR_TIME) */
	mb();
	info.tx_packets = diag.tx_packets;
	info.rx_packets = diag.rx_packets;
	info.tx_bytes = diag.tx_bytes;
	info.rx_bytes = diag.rx_bytes;
	info.tx_full = diag.tx_full;
	info.rx_empty = diag.rx_empty;
	info.rx_short = diag.rx_short;
	info.faults = diag.faults;
	mutex_unlock(&d->io_lock);
	return copy_to_user((void __user *)arg, &info, sizeof(info)) ? -EFAULT : 0;
}

static const struct file_operations mxp_fops = {
	.owner = THIS_MODULE,
	.open = mxp_open,
	.release = mxp_release,
	.read = mxp_read,
	.write = mxp_write,
	.poll = mxp_poll,
	.unlocked_ioctl = mxp_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = compat_ptr_ioctl,
#endif

};

/* Validate ONLY trusted DT metadata here; no candidate SRAM access allowed.
 * Handoff producer must freshly obtain current FW identity through safe SP DIR
 * after firmware's full-page parity initialization; static DT is not evidence.
 */
static int mxp_bootstrap(struct platform_device *pdev, struct mxp_id *firmware)
{
	struct device_node *chosen;
	struct resource *res;
	u32 abi;
	int error = -ENODEV;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res || res->start != MXP_PHYS_BASE || resource_size(res) != MXP_PAGE_BYTES)
		return -EINVAL;
	chosen = of_find_node_by_path("/chosen");
	if (!chosen)
		return -ENODEV;
	if (!of_property_read_bool(chosen, "esperanto,mxpacket-page-initialized") ||
	    of_property_read_u32(chosen, "esperanto,mxpacket-abi", &abi) ||
	    abi != MXP_ABI_VERSION ||
	    of_property_count_u32_elems(chosen, "esperanto,mxpacket-fw-id") != 4 ||
	    of_property_read_u32_array(chosen, "esperanto,mxpacket-fw-id", firmware->word, 4))
		goto done;
	if (firmware->word[0] | firmware->word[1] | firmware->word[2] | firmware->word[3])
		error = 0;
done:
	of_node_put(chosen);
	return error;
}

static int mxp_probe(struct platform_device *pdev)
{
	struct mxp_id firmware;
	struct mxp_device *d;
	int result;

	result = mxp_bootstrap(pdev, &firmware);
	if (result)
		return dev_err_probe(&pdev->dev, result,
			"PC-MX disabled: missing/invalid trusted firmware bootstrap\n");
	if (netdev && (poll_us < MXP_NET_POLL_US_MIN ||
		       poll_us > MXP_NET_POLL_US_MAX))
		return -EINVAL;
	d = kzalloc(sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	kref_init(&d->ref);
	mutex_init(&d->io_lock);
	mutex_init(&d->stop_lock);
	mutex_init(&d->read_lock);
	mutex_init(&d->write_lock);
	init_waitqueue_head(&d->wait);
	INIT_DELAYED_WORK(&d->worker, mxp_worker);
	d->firmware = firmware;
	d->native = netdev;
	d->status.firmware_id = firmware;
	/* request_mem_region ownership + uncached device mapping; no DMA. */
	d->page = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(d->page)) {
		result = PTR_ERR(d->page);
		goto free;
	}

	d->misc.minor = MISC_DYNAMIC_MINOR;
	d->misc.name = "et_mx_packet";
	d->misc.fops = &mxp_fops;
	d->misc.mode = 0600;
	d->misc.parent = &pdev->dev;
	if (d->native) {
		d->net = mxp_net_create(&pdev->dev, "mxp%d", &d->io_lock,
				       &d->core, &guest_net_ops, d, poll_us);
		if (IS_ERR(d->net)) {
			result = PTR_ERR(d->net);
			d->net = NULL;
			goto free;
		}
	}
	/* Helper pointer assigned before control-FD publication. */
	result = misc_register(&d->misc);
	if (result) {
		mxp_stop_device(d, -ENODEV);
		mxp_destroy_net(d);
		goto free;
	}
	platform_set_drvdata(pdev, d);
	if (!d->native)
		schedule_delayed_work(&d->worker, 0);
	return 0;
free:
	kref_put(&d->ref, mxp_free);
	return result;
}

static void mxp_stop(struct platform_device *pdev)
{
	struct mxp_device *d = platform_get_drvdata(pdev);

	mxp_stop_device(d, -ENODEV);
}

static void mxp_remove(struct platform_device *pdev)
{
	struct mxp_device *d = platform_get_drvdata(pdev);

	mxp_stop(pdev);
	misc_deregister(&d->misc);
	mxp_destroy_net(d);
	/* Open fds retain local object; all MMIO calls fenced before devm unmaps. */
	kref_put(&d->ref, mxp_free);
}

static const struct of_device_id mxp_match[] = {
	{ .compatible = "esperanto,maxion-packet-v1" },
	{ }
};
MODULE_DEVICE_TABLE(of, mxp_match);

static struct platform_driver mxp_platform_driver = {
	.probe = mxp_probe,
	.remove = mxp_remove,
	.shutdown = mxp_stop,
	.driver = {
		.name = "et-mx-packet",
		.of_match_table = mxp_match,
	},
};
builtin_platform_driver(mxp_platform_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Opt-in Maxion PC-MX packet endpoint (built-in)");
