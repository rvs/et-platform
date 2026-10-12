/* SPDX-License-Identifier: GPL-2.0 */
/* Real frontend + real portable core, mocked Linux/MMIO (no hardware). */
#include "packet_kernel_shim.h"
#include <assert.h>
#include <unistd.h>
#include "transports/mxpacket/core.h"
/* Count frontend receive attempts only; every call delegates to the REAL core.
 * Macro is scoped to the included frontend, never peer traffic or core internals.
 */
static unsigned frontend_recvs;
static int frontend_recv_result;
static struct mutex *frontend_io_mutex;
static void (*before_frontend_recv)(void);
static int frontend_recv(struct mxp *core, void *data, mxp_u32 capacity, mxp_u32 *length)
{
	assert(frontend_io_mutex);
	assert(mock_copy_mmio_locked);
	assert(pthread_mutex_trylock(&frontend_io_mutex->value) == EBUSY);
	frontend_recvs++;
	if (before_frontend_recv) {
		void (*hook)(void) = before_frontend_recv;
		before_frontend_recv = NULL;
		hook();
	}
	return frontend_recv_result = mxp_recv(core, data, capacity, length);
}
#define mxp_recv frontend_recv
#include "../et_packet.c"
#undef mxp_recv

struct fixture {
	struct pci_dev pci;
	struct et_pci_dev et;
	struct file file;
	u8 mgmt[512], ops[512];
	struct et_packet peer_io;
	struct mxp guest;
};
static const struct mxp_id guest_id = {{0x51, 0x52, 0x53, 0x54}};
static unsigned checks;
#define CHECK(c) do { assert(c); checks++; } while (0)
static void le16(u8 *p, unsigned n) { p[0] = n; p[1] = n >> 8; }
static void le32(u8 *p, unsigned n) { le16(p, n); le16(p + 2, n >> 16); }
static void le64(u8 *p, u64 n) { le32(p, n); le32(p + 4, n >> 32); }
static void region(u8 *r, unsigned type, unsigned access, unsigned bar, u64 off, u64 size)
{
	le16(r, 32); r[2] = type; r[3] = bar;
	le32(r + 4, access); le64(r + 8, off); le64(r + 16, size);
}
static void init_page(void)
{
	const struct { u32 offset, value; } words[] = {
		{MXP_M_MAGIC, MXP_PAGE_MAGIC}, {MXP_M_ABI, MXP_ABI_VERSION},
		{MXP_M_PAGE_BYTES, MXP_PAGE_BYTES}, {MXP_M_META_BYTES, MXP_META_BYTES},
		{MXP_M_RING_BYTES, MXP_RING_BYTES}, {MXP_M_HEADER_BYTES, MXP_HEADER_BYTES},
		{MXP_M_MAX_PAYLOAD, MXP_MAX_PAYLOAD}, {MXP_M_FEATURES, MXP_V1_FEATURES},
		{MXP_M_H2G_BASE, MXP_H2G_BASE}, {MXP_M_G2H_BASE, MXP_G2H_BASE},
		{MXP_M_GAP_BYTES, MXP_GAP_BYTES}, {MXP_M_PAGE_FLAGS, MXP_PAGE_INITIALIZED},
	};
	memset(mock_page, 0, sizeof(mock_page));
	for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++)
		mock_page[words[i].offset / 4] = words[i].value;
	for (unsigned i = 0; i < 4; i++) mock_page[MXP_M_FW_ID / 4 + i] = i + 1;
	mock_rng = true; mock_unmapped = false; mock_wc_conflict = false;
	mock_privileged = true; mock_copy_fail = false; mock_interrupt = false; mock_after_copy = NULL; mock_cancel_hook = NULL; mock_read_hook = NULL;
	mock_maps = mock_unmaps = mock_packet_reads = mock_packet_writes = 0;
	mock_reads = mock_writes = 0;
	mock_rng_checks = mock_random_calls = 0;
	mock_schedules = 0; mock_last_delay = 0;
	mock_copy_mutex = frontend_io_mutex = NULL;
	mock_read_value = NULL; mock_write_at = NULL; before_frontend_recv = NULL;
	frontend_recvs = 0;
	mock_copy_prefix = 0;
}
static void setup(struct fixture *f)
{
	u8 *d, *r;
	memset(f, 0, sizeof(*f)); init_page();
	f->pci.dev.name = "0000:2a:00.0";
	f->pci.start[0] = 0x100000000000ULL;
	f->pci.length[0] = 0x800000000ULL;
	f->pci.flags[0] = IORESOURCE_MEM;
	f->pci.start[2] = 0x200000000000ULL;
	f->pci.length[2] = 0x4000; f->pci.flags[2] = IORESOURCE_MEM;
	f->et.pdev = &f->pci; mutex_init(&f->et.packet_lock);
	mutex_init(&f->et.mgmt.init_mutex); mutex_init(&f->et.ops.init_mutex);
	INIT_LIST_HEAD(&f->et.bar_region_list);
	f->et.mgmt.is_initialized = f->et.ops.is_initialized = true;
	f->et.mgmt.dir = f->mgmt; f->et.ops.dir = f->ops;
	d = f->mgmt; le16(d, 80); le16(d + 2, 2); le16(d + 4, 200);
	le16(d + 6, 2); le16(d + 44, MGMT_BOOT_STATUS_DEV_READY); le16(d + 80, 24);
	region(d + 104, 0, 1, 2, 0x1000, 0x200);
	r = d + 136; region(r, ET_PACKET_CAP_TYPE, 0, 0, ET_PACKET_CAP_BAR_OFFSET, 4096);
	le16(r, ET_PACKET_CAP_BYTES); le64(r + 24, ET_PACKET_CAP_DEVICE_BASE);
	le32(r + 32, ET_PACKET_CAP_MAGIC); le32(r + 36, ET_PACKET_CAP_VERSION);
	le32(r + 40, ET_PACKET_CAP_READY_FLAGS); le32(r + 44, ET_PACKET_CAP_IATU);
	for (unsigned i = 0; i < 4; i++) le32(r + 48 + i * 4, i + 1);
	le32(d + 16, et_packet_dir_crc(d + 80, 120));
	d = f->ops; le16(d, 16); le16(d + 2, 1); le16(d + 4, 80);
	le16(d + 6, 1); le16(d + 8, OPS_BOOT_STATUS_MM_READY); le16(d + 16, 32);
	region(d + 48, 1, 0, 0, 0, ET_PACKET_CAP_BAR_OFFSET);
	le32(d + 10, et_packet_dir_crc(d + 16, 64));
	f->peer_io.io = mock_page;
	mx_packet = true;
	mx_packet_bdf = "";
	mx_packet_netdev = false; mx_packet_poll_us = MXP_NET_POLL_US_DEFAULT;
	mock_net_create_error = mock_misc_error = 0;
	mock_net_creates = mock_net_stops = mock_net_destroys = 0;
	mock_misc_registers = mock_misc_deregisters = 0;
	mock_misc_publish = NULL; mock_net_stop_hook = NULL; mock_net_destroy_hook = NULL;
}
static struct et_packet *dev(struct fixture *f) { return f->et.packet; }
static void open_nonseekable(struct fixture *f)
{
	/* Start with the VFS open defaults so omitting nonseekable_open fails.
	 * Test raw and native control fds: no lseek callback or positional I/O.
	 * This checks the frontend contract, not execution of real VFS syscalls.
	 */
	const struct file_operations *ops = dev(f)->misc.fops;
	f->file.f_mode = FMODE_READ | FMODE_WRITE | FMODE_LSEEK | FMODE_PREAD | FMODE_PWRITE;
	CHECK(ops->open(NULL, &f->file) == 0);
	CHECK(f->file.f_mode == (FMODE_READ | FMODE_WRITE));
	CHECK(ops->llseek == NULL);
}
static void tick(struct fixture *f)
{
	dev(f)->work.scheduled = false;
	et_packet_progress(&dev(f)->work.work);
}
static void probe(struct fixture *f)
{
	setup(f); et_packet_start(&f->et);
	CHECK(dev(f) && dev(f)->registered && dev(f)->misc.mode == 0600);
	mock_copy_mutex = frontend_io_mutex = &dev(f)->lock;
	CHECK(mock_maps == 1 && mock_packet_reads > 0 && mock_packet_writes > 0);
	f->file.private_data = &dev(f)->misc; f->file.f_flags = O_NONBLOCK;
	open_nonseekable(f);
}
static void up(struct fixture *f)
{
	probe(f);
	CHECK(mxp_attach(&f->guest, &et_packet_io_ops, &f->peer_io, MXP_GUEST, &guest_id) == MXP_OK);
	for (unsigned i = 0; i < 8; i++) {
		(void)mxp_service(&f->guest); tick(f);
	}
	CHECK(dev(f)->up);
}
static void cleanup(struct fixture *f)
{
	et_packet_release(NULL, &f->file); et_packet_remove(&f->et);
	CHECK(f->pci.refs == 0 && !f->et.packet);
}
static void check_no_packet_start(struct fixture *f)
{
	CHECK(!dev(f) && !f->et.packet_reserved && !f->pci.refs);
	CHECK(!mock_reads && !mock_writes && !mock_packet_reads && !mock_packet_writes);
	CHECK(!mock_rng_checks && !mock_random_calls && !mock_maps && !mock_unmaps);
	CHECK(!mock_misc_registers && !mock_net_creates && !mock_schedules);
	CHECK(f->et.mgmt.is_initialized && f->et.ops.is_initialized);
	CHECK(f->et.mgmt.dir == f->mgmt && f->et.ops.dir == f->ops);
}
static void test_bdf_selector(void)
{
	struct fixture f;
	const char *names[] = {"0000:2a:00.0", "0000:2b:00.0"};
	char selected[] = "0000:2a:00.0"; /* distinct storage from pci_name */
	char rejected[][32] = {
		"0000:2b:00.0", "0001:2a:00.0", "0000:2a:01.0", "0000:2a:00.1",
		"0000:2a:00", "0000:2a:", "0000", "2a:00.0", "0000:2a:00.0extra",
		"0000:2a:00.0 ", " 0000:2a:00.0", "0000:2A:00.0", "*",
		"0000:2a:00.8", "0000:2a:00.0,0000:2b:00.0", "not-a-bdf",
	};

	for (unsigned native = 0; native < 2; native++) {
		/* Empty/default retains all-eligible behavior, not just card zero. */
		for (unsigned i = 0; i < 2; i++) {
			setup(&f); CHECK(!mx_packet_bdf[0]);
			f.pci.dev.name = names[i]; mx_packet_netdev = native;
			CHECK(!strcmp(pci_name(&f.pci), names[i]));
			et_packet_start(&f.et);
			CHECK(dev(&f) && dev(&f)->registered && dev(&f)->net_mode == native);
			CHECK(mock_maps == 1 && mock_rng_checks == 1 && mock_random_calls == 1);
			et_packet_remove(&f.et); CHECK(!f.pci.refs);
		}
		/* The same selector activates one BDF and excludes the other even
		 * though both fixtures advertise a valid packet capability.
		 */
		for (unsigned i = 0; i < 2; i++) {
			setup(&f); f.pci.dev.name = names[i];
			mx_packet_bdf = selected; mx_packet_netdev = native;
			et_packet_start(&f.et);
			if (!i) {
				CHECK(dev(&f) && dev(&f)->registered && dev(&f)->net_mode == native);
				CHECK(mock_maps == 1 && mock_rng_checks == 1 && mock_random_calls == 1);
				CHECK(mock_misc_registers == 1 && mock_net_creates == native);
				et_packet_remove(&f.et); CHECK(!f.pci.refs);
			} else {
				check_no_packet_start(&f);
			}
		}
		for (unsigned i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
			setup(&f); mx_packet_bdf = rejected[i]; mx_packet_netdev = native;
			et_packet_start(&f.et); check_no_packet_start(&f);
		}
		/* Selection does not itself enable packets or bypass capability/RNG. */
		setup(&f); mx_packet_bdf = selected; mx_packet_netdev = native; mx_packet = false;
		et_packet_start(&f.et); check_no_packet_start(&f);
		setup(&f); mx_packet_bdf = selected; mx_packet_netdev = native;
		le16(f.mgmt + 4, 136); le16(f.mgmt + 6, 1);
		le32(f.mgmt + 16, et_packet_dir_crc(f.mgmt + 80, 56));
		et_packet_start(&f.et);
		CHECK(!dev(&f) && !mock_maps && !mock_rng_checks && !mock_random_calls);
		CHECK(!mock_packet_reads && !mock_packet_writes && !mock_misc_registers && !mock_net_creates);
		setup(&f); mx_packet_bdf = selected; mx_packet_netdev = native; mock_rng = false;
		et_packet_start(&f.et);
		CHECK(!dev(&f) && mock_rng_checks == 1 && !mock_random_calls && !mock_maps);
		CHECK(!mock_packet_reads && !mock_packet_writes && !mock_misc_registers && !mock_net_creates);
	}
	setup(&f); /* Never leave a stack-backed selector or nondefault fixture state. */
	puts("host BDF selector: exact raw/native activation; excluded/partial/malformed names have zero DIR/RNG/map/endpoint access; empty permits both BDFs PASS");
}
static void test_discovery_gate(void)
{
	struct fixture f;
	setup(&f); mx_packet = false; et_packet_start(&f.et);
	CHECK(!dev(&f) && !mock_reads && !mock_maps);
	setup(&f); memmove(f.mgmt + 72, f.mgmt + 80, 120);
	le16(f.mgmt, 72); le16(f.mgmt + 4, 192);
	le32(f.mgmt + 16, et_packet_dir_crc(f.mgmt + 72, 120));
	et_packet_start(&f.et); CHECK(dev(&f) && mock_maps == 1);
	et_packet_remove(&f.et); CHECK(f.pci.refs == 0);
	setup(&f); le16(f.mgmt + 4, 136); le16(f.mgmt + 6, 1);
	le32(f.mgmt + 16, et_packet_dir_crc(f.mgmt + 80, 56)); et_packet_start(&f.et);
	CHECK(!dev(&f) && !mock_maps && !mock_packet_reads && !mock_packet_writes);
	CHECK(f.et.mgmt.is_initialized && f.et.ops.is_initialized);
	/* Installed old mappings can differ from newly published DIR descriptors. */
	setup(&f); struct et_bar_region old = {.region_start = f.pci.start[0] + ET_PACKET_CAP_BAR_OFFSET,
		.region_end = f.pci.start[0] + ET_PACKET_CAP_BAR_OFFSET + 4095};
	old.list.next = old.list.prev = &f.et.bar_region_list;
	f.et.bar_region_list.next = f.et.bar_region_list.prev = &old.list;
	et_packet_start(&f.et); CHECK(!dev(&f) && !mock_maps && !mock_packet_reads);
	setup(&f); f.et.ops.regions[1].is_valid = true; f.et.ops.regions[1].size = 4096;
	f.et.ops.regions[1].io.host_phys_addr = f.pci.start[0] + ET_PACKET_CAP_BAR_OFFSET;
	et_packet_start(&f.et); CHECK(!dev(&f) && !mock_maps && !mock_packet_reads);
	/* Static BAR2 DIR pages must not physically alias the candidate either. */
	setup(&f); f.pci.start[2] = f.pci.start[0] + ET_PACKET_CAP_BAR_OFFSET;
	et_packet_start(&f.et); CHECK(!dev(&f) && !mock_maps && !mock_packet_reads);
	setup(&f); f.pci.length[0]--; et_packet_start(&f.et);
	CHECK(!dev(&f) && !mock_maps && !mock_packet_reads);
	setup(&f); mock_rng = false; et_packet_start(&f.et);
	CHECK(!dev(&f) && !mock_maps && !mock_packet_reads && !mock_packet_writes);
	setup(&f); mock_wc_conflict = true; et_packet_start(&f.et);
	CHECK(!dev(&f) && mock_maps == 1 && !mock_packet_reads && !mock_packet_writes);
	setup(&f); f.ops[48 + 16] |= 4;
	le32(f.ops + 10, et_packet_dir_crc(f.ops + 16, 64)); et_packet_start(&f.et);
	CHECK(!dev(&f) && !mock_maps && !mock_packet_reads);
	setup(&f); mock_page[MXP_M_FW_ID / 4] ^= 1; et_packet_start(&f.et);
	CHECK(!dev(&f) && mock_maps == 1 && mock_packet_reads && !mock_packet_writes && mock_unmaps == 1);
	setup(&f); mock_page[MXP_H_STATE / 4] = MXP_STATE_UP; et_packet_start(&f.et);
	CHECK(!dev(&f) && !mock_packet_writes); /* stale page cannot attach/reset */
}
static void test_future_alias_exclusion(void)
{
	struct fixture f; struct et_bar_mapping m = {0, ET_PACKET_CAP_BAR_OFFSET, 4096};
	setup(&f); CHECK(!et_packet_region_conflicts(&f.et, &m));
	et_packet_start(&f.et); CHECK(dev(&f));
	CHECK(et_packet_region_conflicts(&f.et, &m));
	m.bar_offset = 0; m.size = ET_PACKET_CAP_BAR_OFFSET;
	CHECK(!et_packet_region_conflicts(&f.et, &m));
	m.size++; CHECK(et_packet_region_conflicts(&f.et, &m));
	m.bar = 2; m.bar_offset = 0; m.size = 4096;
	CHECK(!et_packet_region_conflicts(&f.et, &m));
	f.pci.start[2] = f.et.packet_start;
	CHECK(et_packet_region_conflicts(&f.et, &m));
	et_packet_stop(&f.et); CHECK(et_packet_region_conflicts(&f.et, &m));
	et_packet_remove(&f.et); CHECK(et_packet_region_conflicts(&f.et, &m));
	CHECK(f.pci.refs == 0); /* Local reservation lasts the entire binding. */
}
static void *start_thread(void *cookie)
{
	struct fixture *f = cookie;
	et_packet_start(&f->et);
	return NULL;
}
static void test_startup_serializes_legacy_mapping(void)
{
	struct fixture f; pthread_t t; bool blocked = false;
	setup(&f); mutex_lock(&f.et.ops.init_mutex);
	CHECK(!pthread_create(&t, NULL, start_thread, &f));
	/* Observe start holding mgmt init while waiting for the legacy ops mapper. */
	for (unsigned i = 0; i < 1000; i++) {
		int result = pthread_mutex_trylock(&f.et.mgmt.init_mutex.value);
		if (result == EBUSY) { blocked = true; break; }
		assert(result == 0); pthread_mutex_unlock(&f.et.mgmt.init_mutex.value);
		usleep(1000);
	}
	CHECK(blocked && !mock_maps && !mock_reads);
	/* Simulate old ops mapping finishing after its original conflict check. */
	f.et.ops.regions[1].is_valid = true;
	f.et.ops.regions[1].size = 4096;
	f.et.ops.regions[1].io.host_phys_addr = f.pci.start[0] + ET_PACKET_CAP_BAR_OFFSET;
	mutex_unlock(&f.et.ops.init_mutex);
	CHECK(!pthread_join(t, NULL));
	CHECK(!dev(&f) && !mock_maps && !mock_packet_reads);
}
static void test_firmware_terminal_revocation(void)
{
	struct fixture f; u8 packet[1500] = {0}; struct mxp_info info;
	setup(&f); mock_page[MXP_M_FW_FAULT / 4] = 0xa5;
	et_packet_start(&f.et);
	CHECK(!dev(&f) && mock_maps == 1 && !mock_packet_writes);
	CHECK(mock_page[MXP_M_FW_FAULT / 4] == 0xa5 && f.pci.refs == 0);
	up(&f); CHECK(mxp_send(&f.guest, packet, 17) == MXP_OK); tick(&f);
	unsigned writes = mock_packet_writes;
	u32 head = mock_page[MXP_H_TX_HEAD / 4], tail = mock_page[MXP_H_RX_TAIL / 4];
	mock_page[MXP_M_FW_FAULT / 4] = 0xa5;
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
	CHECK(info.fault_reason == MXP_FAULT_FIRMWARE);
	CHECK(info.ready == (MXP_READY_ERROR | MXP_READY_HUP) && !dev(&f)->rx_count);
	CHECK(et_packet_read(&f.file, (char *)packet, 1500, NULL) == -EIO);
	CHECK(et_packet_write(&f.file, (char *)packet, 17, NULL) == -EIO);
	CHECK(mock_packet_writes == writes && mock_page[MXP_M_FW_FAULT / 4] == 0xa5);
	CHECK(mock_page[MXP_H_TX_HEAD / 4] == head && mock_page[MXP_H_RX_TAIL / 4] == tail);
	cleanup(&f);
}
static void test_offer_info(void)
{
	struct fixture f; struct mxp_info info;
	probe(&f);
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
	CHECK(info.size == MXP_INFO_BYTES && info.version == MXP_INFO_VERSION);
	CHECK(info.local_state == MXP_STATE_OFFER && info.role == MXP_HOST);
	CHECK(info.firmware_id[0] == 1 && info.firmware_id[3] == 4 && !info.flags && !info.raw_time);
	CHECK(et_packet_write(&f.file, "a", 1, NULL) == -ENOTCONN);
	char out; CHECK(et_packet_read(&f.file, &out, 1, NULL) == -ENOTCONN);
	CHECK(et_packet_ioctl(&f.file, 0, (unsigned long)&info) == -ENOTTY);
	cleanup(&f);
}
static void test_frame_api(void)
{
	struct fixture f; struct file other; u8 packet[1500], out[1500]; mxp_u32 len;
	memset(packet, 0xa5, sizeof(packet)); up(&f);
	other.private_data = &dev(&f)->misc;
	CHECK(et_packet_open(NULL, &other) == -EBUSY);
	mock_privileged = false; CHECK(et_packet_open(NULL, &other) == -EPERM); mock_privileged = true;
	CHECK(et_packet_write(&f.file, (char *)packet, 0, NULL) == -EINVAL);
	CHECK(et_packet_read(&f.file, (char *)out, 0, NULL) == -EINVAL);
	CHECK(et_packet_write(&f.file, (char *)packet, 1501, NULL) == -EMSGSIZE);
	CHECK(et_packet_read(&f.file, (char *)out, 1500, NULL) == -EAGAIN);
	CHECK(mxp_send(&f.guest, packet, 37) == MXP_OK); tick(&f);
	CHECK(et_packet_poll(&f.file, NULL) & EPOLLIN);
	CHECK(et_packet_read(&f.file, (char *)out, 36, NULL) == -EMSGSIZE && dev(&f)->rx_count == 1);
	mock_copy_fail = true;
	CHECK(et_packet_read(&f.file, (char *)out, 1500, NULL) == -EFAULT && dev(&f)->rx_count == 1);
	mock_copy_fail = false;
	struct mxp_status before, after;
	mxp_get_status(&dev(&f)->core, &before);
	et_packet_release(NULL, &f.file); f.file.private_data = &dev(&f)->misc;
	CHECK(et_packet_open(NULL, &f.file) == 0); mxp_get_status(&dev(&f)->core, &after);
	CHECK(!memcmp(&before, &after, sizeof(before)) && dev(&f)->rx_count == 1);
	CHECK(et_packet_read(&f.file, (char *)out, 1500, NULL) == 37 && !memcmp(packet, out, 37));
	CHECK(et_packet_write(&f.file, (char *)packet, 1500, NULL) == 1500);
	CHECK(et_packet_write(&f.file, (char *)packet, 1500, NULL) == -EAGAIN);
	/* RX and credit progress cannot be starved by a full H2G ring. */
	CHECK(mxp_send(&f.guest, packet, 41) == MXP_OK); tick(&f);
	CHECK(et_packet_read(&f.file, (char *)out, 1500, NULL) == 41);
	CHECK(mxp_recv(&f.guest, out, sizeof(out), &len) == MXP_OK && len == 1500);
	tick(&f); CHECK(et_packet_write(&f.file, (char *)packet, 1500, NULL) == 1500);
	cleanup(&f);
}
static void test_bounded_rx_and_credits(void)
{
	struct fixture f; u8 packet[1500] = {0}, out[1500]; mxp_u32 len;
	up(&f);
	for (unsigned i = 0; i < ET_PACKET_RX_SLOTS; i++) {
		CHECK(mxp_send(&f.guest, packet, 37) == MXP_OK); tick(&f);
	}
	CHECK(dev(&f)->rx_count == ET_PACKET_RX_SLOTS);
	CHECK(mxp_send(&f.guest, packet, 1500) == MXP_OK); tick(&f);
	CHECK(dev(&f)->rx_count == ET_PACKET_RX_SLOTS);
	CHECK(mxp_send(&f.guest, packet, 1500) == MXP_AGAIN);
	CHECK(et_packet_write(&f.file, (char *)packet, 1500, NULL) == 1500);
	CHECK(et_packet_write(&f.file, (char *)packet, 1500, NULL) == -EAGAIN);
	CHECK(mxp_recv(&f.guest, out, sizeof(out), &len) == MXP_OK && len == 1500);
	tick(&f); /* Return TX credit even though local RX FIFO remains full. */
	CHECK(dev(&f)->tx_free == MXP_MAX_USED && dev(&f)->rx_count == ET_PACKET_RX_SLOTS);
	CHECK(et_packet_write(&f.file, (char *)packet, 1500, NULL) == 1500);
	CHECK(et_packet_read(&f.file, (char *)out, 1500, NULL) == 37); tick(&f);
	CHECK(dev(&f)->rx_count == ET_PACKET_RX_SLOTS);
	CHECK(mxp_send(&f.guest, packet, 1500) == MXP_OK);
	cleanup(&f);
}
struct blocker { struct fixture *f; ssize_t result; bool read; };
static void *blocked_call(void *cookie)
{
	struct blocker *b = cookie; char packet[1500] = {0};
	b->result = b->read ? et_packet_read(&b->f->file, packet, 1500, NULL) :
		et_packet_write(&b->f->file, packet, 1500, NULL);
	return NULL;
}
static void wait_for_block(void)
{
	for (unsigned i = 0; i < 1000 && !atomic_load(&mock_waiting); i++) usleep(1000);
	CHECK(atomic_load(&mock_waiting));
}
static void test_blocking(void)
{
	struct fixture f; struct blocker b = {.f = &f}; pthread_t t;
	u8 packet[1500] = {0}, out[1500]; mxp_u32 len;
	up(&f); CHECK(et_packet_write(&f.file, (char *)packet, 1500, NULL) == 1500);
	f.file.f_flags = 0; CHECK(!pthread_create(&t, NULL, blocked_call, &b)); wait_for_block();
	CHECK(mxp_send(&f.guest, packet, 73) == MXP_OK); tick(&f);
	CHECK(et_packet_read(&f.file, (char *)out, 1500, NULL) == 73);
	CHECK(mxp_recv(&f.guest, out, 1500, &len) == MXP_OK && len == 1500);
	tick(&f); CHECK(!pthread_join(t, NULL) && b.result == 1500);
	mock_interrupt = true; CHECK(et_packet_write(&f.file, (char *)packet, 1500, NULL) == -ERESTARTSYS);
	mock_interrupt = false;
	CHECK(!pthread_create(&t, NULL, blocked_call, &b)); wait_for_block();
	et_packet_stop(&f.et); CHECK(!pthread_join(t, NULL) && b.result == -ENODEV);
	cleanup(&f);
	up(&f); f.file.f_flags = 0; b.read = true;
	CHECK(!pthread_create(&t, NULL, blocked_call, &b)); wait_for_block();
	et_packet_remove(&f.et); CHECK(!pthread_join(t, NULL) && b.result == -ENODEV);
	CHECK(et_packet_release(NULL, &f.file) == 0 && f.pci.refs == 0);
}
static void test_fault_wakes_both_directions(void)
{
	struct fixture f; struct blocker read = {.f = &f, .read = true}, write = {.f = &f};
	pthread_t r, w; char packet[1500] = {0};
	up(&f); CHECK(et_packet_write(&f.file, packet, 1500, NULL) == 1500);
	f.file.f_flags = 0;
	CHECK(!pthread_create(&r, NULL, blocked_call, &read)); wait_for_block();
	CHECK(!pthread_create(&w, NULL, blocked_call, &write));
	for (unsigned i = 0; i < 1000 && atomic_load(&mock_waiting) < 2; i++) usleep(1000);
	CHECK(atomic_load(&mock_waiting) == 2);
	mock_page[MXP_G_BOOT_ID / 4] ^= 1; tick(&f);
	CHECK(!pthread_join(r, NULL) && read.result == -EIO);
	CHECK(!pthread_join(w, NULL) && write.result == -EIO);
	CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
	cleanup(&f);
}
static void change_generation_after_user_copy(void)
{
	mock_page[MXP_M_FW_ID / 4] ^= 1;
}
static void test_fault_during_user_copy(void)
{
	struct fixture f; u8 packet[1500] = {0}, out[1500];
	up(&f); CHECK(mxp_send(&f.guest, packet, 17) == MXP_OK); tick(&f);
	unsigned writes = mock_packet_writes;
	mock_after_copy = change_generation_after_user_copy;
	CHECK(et_packet_read(&f.file, (char *)out, 1500, NULL) == -EIO);
	CHECK(!dev(&f)->rx_count && et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
	CHECK(mock_packet_writes == writes); /* no publication into a changed generation */
	cleanup(&f);
}
static void test_fault_remove(void)
{
	struct fixture f; u8 packet[1500] = {0}; struct mxp_info info;
	up(&f); CHECK(mxp_send(&f.guest, packet, 17) == MXP_OK); tick(&f);
	mock_page[MXP_G_BOOT_ID / 4] ^= 1; /* poll validates without waiting for worker */
	CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP) && !dev(&f)->rx_count);
	CHECK(et_packet_read(&f.file, (char *)packet, 1500, NULL) == -EIO);
	CHECK(et_packet_write(&f.file, (char *)packet, 37, NULL) == -EIO);
	cleanup(&f);
	up(&f); unsigned reads = mock_packet_reads, writes = mock_packet_writes;
	struct et_packet *p = dev(&f); et_packet_remove(&f.et);
	CHECK(p->ref.count == 1 && !p->work.scheduled && f.pci.refs == 1);
	CHECK(mock_packet_reads == reads && mock_packet_writes == writes && mock_unmapped);
	CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
	CHECK(info.ready == (MXP_READY_ERROR | MXP_READY_HUP));
	CHECK(et_packet_read(&f.file, (char *)packet, 1500, NULL) == -ENODEV);
	CHECK(et_packet_write(&f.file, (char *)packet, 37, NULL) == -ENODEV);
	CHECK(mock_packet_reads == reads && mock_packet_writes == writes);
	CHECK(et_packet_release(NULL, &f.file) == 0 && f.pci.refs == 0);
	up(&f); et_packet_quiesce(&f.et);
	CHECK(mock_page[MXP_H_STATE / 4] == MXP_STATE_QUIESCING);
	CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP)); cleanup(&f);
}
/* Cancellation must run with the worker mutex available, not held by stop. */
static void assert_cancel_lock_released(struct delayed_work *work)
{
	struct et_packet *p = container_of(work, struct et_packet, work);
	assert(!pthread_mutex_trylock(&p->lock.value));
	pthread_mutex_unlock(&p->lock.value);
	assert(p->stopped);
}
static void test_quiesce_ioctl(void)
{
	struct fixture f; struct mxp_info before, after; u8 packet[1500] = {0};
	u32 page_before[1024];
	up(&f);
	CHECK(et_packet_write(&f.file, (char *)packet, 1500, NULL) == 1500);
	CHECK(mxp_send(&f.guest, packet, 17) == MXP_OK); tick(&f);
	CHECK(dev(&f)->rx_count == 1);
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&before) == 0);
	memcpy(page_before, mock_page, sizeof(page_before));
	mock_cancel_hook = assert_cancel_lock_released;
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
	struct et_packet *p = dev(&f);
	CHECK(p->stopped && !p->up && !p->io && !p->rx_count && !p->tx_free);
	CHECK(mock_unmapped && !p->work.scheduled);
	CHECK(f.et.mgmt.is_initialized && f.et.ops.is_initialized && p->registered);
	CHECK(mock_page[MXP_H_STATE / 4] == MXP_STATE_QUIESCING);
	for (unsigned i = 0; i < 1024; i++)
		if (i != MXP_H_STATE / 4) CHECK(mock_page[i] == page_before[i]);
	unsigned reads = mock_packet_reads, writes = mock_packet_writes;
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&after) == 0);
	CHECK(sizeof(after) == 192 && after.local_state == MXP_STATE_QUIESCING && !after.fault_reason);
	CHECK(!after.tx_free && !after.rx_used && after.ready == (MXP_READY_ERROR | MXP_READY_HUP));
	CHECK(after.tx_packets == before.tx_packets && after.rx_packets == before.rx_packets);
	CHECK(!memcmp(after.host_nonce, before.host_nonce, sizeof(after.host_nonce)));
	CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
	CHECK(et_packet_read(&f.file, (char *)packet, 1500, NULL) == -EPIPE);
	CHECK(et_packet_write(&f.file, (char *)packet, 17, NULL) == -EPIPE);
	tick(&f); /* even an erroneously invoked worker cannot access stopped MMIO */
	CHECK(mock_packet_reads == reads && mock_packet_writes == writes && !p->work.scheduled);
	struct file reopened = {.private_data = &p->misc};
	CHECK(et_packet_release(NULL, &f.file) == 0);
	CHECK(et_packet_open(NULL, &reopened) == -EPIPE); /* no reattach/rearm */
	mock_cancel_hook = NULL; et_packet_remove(&f.et); CHECK(f.pci.refs == 0);
	/* OFFER shutdown is legal before a guest exists, but permanently terminal. */
	probe(&f); mock_cancel_hook = assert_cancel_lock_released;
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&after) == 0);
	CHECK(after.local_state == MXP_STATE_QUIESCING && after.firmware_id[0] == 1);
	mock_cancel_hook = NULL; cleanup(&f);
	/* An invalid generation must not be overwritten to pretend quiescence. */
	up(&f); mock_page[MXP_M_FW_ID / 4] ^= 1; writes = mock_packet_writes;
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&after) == 0);
	CHECK(after.local_state == MXP_STATE_FAULT && after.fault_reason == MXP_FAULT_METADATA);
	CHECK(mock_packet_writes == writes && mock_unmapped);
	reads = mock_packet_reads;
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
	CHECK(mock_packet_reads == reads && mock_packet_writes == writes); cleanup(&f);
	/* Already removed fd can be quiesced idempotently without dead MMIO. */
	up(&f); et_packet_remove(&f.et); reads = mock_packet_reads; writes = mock_packet_writes;
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&after) == 0);
	CHECK(mock_packet_reads == reads && mock_packet_writes == writes);
	CHECK(et_packet_release(NULL, &f.file) == 0 && f.pci.refs == 0);
}
static void test_quiesce_wakes_blocked_calls(void)
{
	struct fixture f; struct blocker read = {.f = &f, .read = true}, write = {.f = &f};
	pthread_t r, w; char packet[1500] = {0};
	up(&f); CHECK(et_packet_write(&f.file, packet, 1500, NULL) == 1500);
	f.file.f_flags = 0;
	CHECK(!pthread_create(&r, NULL, blocked_call, &read)); wait_for_block();
	CHECK(!pthread_create(&w, NULL, blocked_call, &write));
	for (unsigned i = 0; i < 1000 && atomic_load(&mock_waiting) < 2; i++) usleep(1000);
	CHECK(atomic_load(&mock_waiting) == 2);
	mock_cancel_hook = assert_cancel_lock_released;
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
	CHECK(!pthread_join(r, NULL) && read.result == -EPIPE);
	CHECK(!pthread_join(w, NULL) && write.result == -EPIPE);
	CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
	mock_cancel_hook = NULL; cleanup(&f);
}
static struct fixture *copy_quiesce_fixture;
static void quiesce_after_user_copy(void)
{
	/* Stalled user copy must not hold the transport lock needed for shutdown. */
	assert(et_packet_ioctl(&copy_quiesce_fixture->file, MXP_IOC_QUIESCE, 0) == 0);
}
static void test_quiesce_during_user_copy(void)
{
	struct fixture f; u8 packet[1500] = {0}, out[1500];
	up(&f); CHECK(mxp_send(&f.guest, packet, 17) == MXP_OK); tick(&f);
	copy_quiesce_fixture = &f; mock_after_copy = quiesce_after_user_copy;
	mock_cancel_hook = assert_cancel_lock_released;
	CHECK(et_packet_read(&f.file, (char *)out, 1500, NULL) == -EPIPE);
	CHECK(!dev(&f)->rx_count && !dev(&f)->io && mock_unmapped);
	copy_quiesce_fixture = NULL; mock_cancel_hook = NULL; cleanup(&f);
}
static atomic_int worker_read_entered, release_worker_read, worker_body_done, release_worker_exit;
static atomic_int cancel_entered, quiesce_started, quiesce_done;
struct quiesce_thread_arg { struct fixture *fixture; long result; };
static void pause_worker_mmio(void)
{
	mock_read_hook = NULL;
	atomic_store(&worker_read_entered, 1);
	while (!atomic_load(&release_worker_read)) sched_yield();
}
static void cancel_observe(struct delayed_work *work)
{
	assert_cancel_lock_released(work);
	atomic_store(&cancel_entered, 1);
}
static void *active_worker(void *cookie)
{
	struct fixture *f = cookie;
	struct delayed_work *work = &dev(f)->work;
	atomic_fetch_add(&work->running, 1);
	et_packet_progress(&work->work);
	atomic_store(&worker_body_done, 1);
	/* Keep the simulated work item executing past its I/O-mutex release. */
	while (!atomic_load(&release_worker_exit)) sched_yield();
	atomic_fetch_sub(&work->running, 1);
	return NULL;
}
static void *quiesce_thread(void *cookie)
{
	struct quiesce_thread_arg *arg = cookie;
	atomic_store(&quiesce_started, 1);
	arg->result = et_packet_ioctl(&arg->fixture->file, MXP_IOC_QUIESCE, 0);
	atomic_store(&quiesce_done, 1);
	return NULL;
}
static void wait_atomic(atomic_int *flag)
{
	for (unsigned i = 0; i < 1000 && !atomic_load(flag); i++) usleep(1000);
	CHECK(atomic_load(flag));
}
static void test_quiesce_waits_for_active_worker(void)
{
	struct fixture f; pthread_t worker, stop; struct quiesce_thread_arg arg = {&f, -1};
	up(&f);
	atomic_store(&worker_read_entered, 0); atomic_store(&release_worker_read, 0);
	atomic_store(&worker_body_done, 0); atomic_store(&release_worker_exit, 0);
	atomic_store(&cancel_entered, 0); atomic_store(&quiesce_started, 0); atomic_store(&quiesce_done, 0);
	mock_read_hook = pause_worker_mmio; mock_cancel_hook = cancel_observe;
	CHECK(!pthread_create(&worker, NULL, active_worker, &f)); wait_atomic(&worker_read_entered);
	CHECK(!pthread_create(&stop, NULL, quiesce_thread, &arg)); wait_atomic(&quiesce_started);
	CHECK(!atomic_load(&quiesce_done)); /* still waiting for in-flight MMIO lock */
	atomic_store(&release_worker_read, 1); wait_atomic(&worker_body_done); wait_atomic(&cancel_entered);
	CHECK(!atomic_load(&quiesce_done)); /* cancel_sync must wait for work completion */
	atomic_store(&release_worker_exit, 1);
	CHECK(!pthread_join(worker, NULL)); CHECK(!pthread_join(stop, NULL));
	CHECK(arg.result == 0 && atomic_load(&quiesce_done) && !atomic_load(&dev(&f)->work.running));
	CHECK(!dev(&f)->io && !dev(&f)->work.scheduled && mock_unmapped);
	unsigned reads = mock_packet_reads, writes = mock_packet_writes;
	tick(&f); CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
	CHECK(mock_packet_reads == reads && mock_packet_writes == writes);
	mock_cancel_hook = NULL; cleanup(&f);
}
/* Demand tests never run the worker after up(), unless explicitly testing its
 * unchanged eight-record budget. Scheduling is a shim, not kernel/HW timing.
 */
static void test_demand_read_poll_retention(void)
{
	struct fixture f; u8 packet[1500], out[1500];
	memset(packet, 0xa5, sizeof(packet)); up(&f);
	unsigned calls = frontend_recvs, schedules = mock_schedules;
	for (unsigned i = 0; i < 16; i++)
		CHECK((et_packet_poll(&f.file, NULL) & (EPOLLIN | EPOLLOUT)) == EPOLLOUT);
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == -EAGAIN);
	CHECK(frontend_recvs == calls && mock_schedules == schedules);
	CHECK(mxp_send(&f.guest, packet, 37) == MXP_OK);
	CHECK(mxp_send(&f.guest, packet, 41) == MXP_OK);
	CHECK(mxp_send(&f.guest, packet, 17) == MXP_OK);
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == 37);
	CHECK(!memcmp(out, packet, 37) && !dev(&f)->rx_count);
	CHECK(frontend_recvs == ++calls);
	/* Only the preexisting post-delivery worker kick; no demand scheduling. */
	CHECK(mock_schedules == schedules + 1 && mock_last_delay == 0);
	schedules = mock_schedules;
	CHECK(et_packet_poll(&f.file, NULL) & EPOLLIN);
	CHECK(frontend_recvs == ++calls && dev(&f)->rx_count == 1);
	u32 tail = mock_page[MXP_H_RX_TAIL / 4];
	for (unsigned i = 0; i < 32; i++) CHECK(et_packet_poll(&f.file, NULL) & EPOLLIN);
	CHECK(frontend_recvs == calls && mock_page[MXP_H_RX_TAIL / 4] == tail);
	CHECK(mock_schedules == schedules); /* no spin/drain/governor on repeated poll */
	CHECK(et_packet_write(&f.file, (char *)packet, 1500, NULL) == 1500);
	CHECK(et_packet_write(&f.file, (char *)packet, 1500, NULL) == -EAGAIN);
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == 41);
	CHECK(frontend_recvs == calls); /* already-local front, even with full TX */
	CHECK(et_packet_read(&f.file, (char *)out, 16, NULL) == -EMSGSIZE);
	CHECK(frontend_recvs == ++calls && dev(&f)->rx_count == 1);
	tail = mock_page[MXP_H_RX_TAIL / 4]; mock_copy_fail = true;
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == -EFAULT);
	mock_copy_fail = false;
	CHECK(dev(&f)->rx_count == 1 && frontend_recvs == calls);
	CHECK(mock_page[MXP_H_RX_TAIL / 4] == tail);
	memset(out, 0, sizeof(out)); mock_copy_prefix = 13;
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == -EFAULT);
	mock_copy_prefix = 0;
	CHECK(!memcmp(out, packet, 13) && !out[13]); /* true partial usercopy */
	CHECK(dev(&f)->rx_count == 1 && frontend_recvs == calls);
	CHECK(mock_page[MXP_H_RX_TAIL / 4] == tail);
	struct mxp_status before, after;
	mxp_get_status(&dev(&f)->core, &before);
	et_packet_release(NULL, &f.file); f.file.private_data = &dev(&f)->misc;
	CHECK(et_packet_open(NULL, &f.file) == 0);
	mxp_get_status(&dev(&f)->core, &after);
	CHECK(!memcmp(&before, &after, sizeof(before)) && dev(&f)->rx_count == 1);
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == 17);
	CHECK(!memcmp(out, packet, 17) && frontend_recvs == calls);
	/* Blocking read at entry also receives immediately, not via wait/worker. */
	CHECK(mxp_send(&f.guest, packet, 19) == MXP_OK); f.file.f_flags = 0;
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == 19);
	CHECK(frontend_recvs == ++calls && !atomic_load(&mock_waiting));
	cleanup(&f);
}
static void test_demand_bounds_worker_policy(void)
{
	struct fixture f; u8 packet[1] = {0x65}, out[1500];
	up(&f);
	for (unsigned i = 0; i < ET_PACKET_RX_SLOTS + 1; i++)
		CHECK(mxp_send(&f.guest, packet, 1) == MXP_OK);
	unsigned calls = frontend_recvs, schedules = mock_schedules;
	CHECK(et_packet_poll(&f.file, NULL) & EPOLLIN);
	CHECK(frontend_recvs == calls + 1 && dev(&f)->rx_count == 1);
	CHECK(mock_schedules == schedules); /* one-call/one-record CPU work policy */
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == 1);
	/* The unchanged autonomous worker fills, but never exceeds, eight slots. */
	calls = frontend_recvs; tick(&f);
	CHECK(frontend_recvs == calls + ET_PACKET_RX_SLOTS);
	CHECK(dev(&f)->rx_count == ET_PACKET_RX_SLOTS);
	CHECK(mock_last_delay == msecs_to_jiffies(ET_PACKET_POLL_MS));
	CHECK(mxp_send(&f.guest, packet, 1) == MXP_OK);
	calls = frontend_recvs; u32 tail = mock_page[MXP_H_RX_TAIL / 4];
	schedules = mock_schedules;
	for (unsigned i = 0; i < 32; i++) CHECK(et_packet_poll(&f.file, NULL) & EPOLLIN);
	mock_copy_fail = true;
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == -EFAULT);
	mock_copy_fail = false;
	CHECK(frontend_recvs == calls && mock_schedules == schedules);
	CHECK(dev(&f)->rx_count == ET_PACKET_RX_SLOTS && mock_page[MXP_H_RX_TAIL / 4] == tail);
	for (unsigned i = 0; i < ET_PACKET_RX_SLOTS; i++) {
		CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == 1);
		CHECK(frontend_recvs == calls); /* even the final queued read does not refill */
	}
	CHECK(mock_page[MXP_H_RX_TAIL / 4] == tail);
	CHECK(et_packet_poll(&f.file, NULL) & EPOLLIN);
	CHECK(frontend_recvs == calls + 1 && dev(&f)->rx_count == 1);
	cleanup(&f);
}
static unsigned unstable_peer_reads;
static u32 unstable_peer_snapshot(u32 offset, u32 value)
{
	if (offset == MXP_G_STATE && ++unstable_peer_reads == 2)
		return value ^ 1; /* real service's snapshot comparison returns AGAIN */
	return value;
}
static void arm_unstable_snapshot(void)
{
	unstable_peer_reads = 0; mock_read_value = unstable_peer_snapshot;
}
static void test_demand_again_is_not_hint(void)
{
	struct fixture f; u8 packet[37] = {0}, out[1500];
	up(&f); CHECK(mxp_send(&f.guest, packet, sizeof(packet)) == MXP_OK);
	mutex_lock(&dev(&f)->lock);
	CHECK(mxp_service(&dev(&f)->core) == MXP_OK);
	mutex_unlock(&dev(&f)->lock);
	CHECK(dev(&f)->core.rx_used && dev(&f)->up); /* deliberately cached hint */
	unsigned calls = frontend_recvs; u32 tail = mock_page[MXP_H_RX_TAIL / 4];
	arm_unstable_snapshot(); CHECK(et_packet_poll(&f.file, NULL) == 0);
	arm_unstable_snapshot();
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == -EAGAIN);
	CHECK(frontend_recvs == calls && !dev(&f)->rx_count);
	CHECK(mock_page[MXP_H_RX_TAIL / 4] == tail);
	/* The hint was successful, but recv's own fresh service now gets AGAIN. */
	mock_read_value = NULL; before_frontend_recv = arm_unstable_snapshot;
	CHECK(et_packet_poll(&f.file, NULL) == 0);
	CHECK(frontend_recvs == ++calls && !dev(&f)->rx_count);
	CHECK(mock_page[MXP_H_RX_TAIL / 4] == tail);
	mock_read_value = NULL; CHECK(et_packet_poll(&f.file, NULL) & EPOLLIN);
	CHECK(frontend_recvs == ++calls && dev(&f)->rx_count == 1);
	/* Do not deliver an already-local packet from stale AGAIN status either. */
	arm_unstable_snapshot(); CHECK(et_packet_poll(&f.file, NULL) == 0);
	mock_read_value = NULL; mock_after_copy = arm_unstable_snapshot;
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == -EAGAIN);
	CHECK(dev(&f)->rx_count == 1 && frontend_recvs == calls);
	mock_read_value = NULL;
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == sizeof(packet));
	CHECK(frontend_recvs == calls); cleanup(&f);
}
static unsigned demand_revoke_kind;
static void revoke_demand_generation(void)
{
	if (demand_revoke_kind) mock_page[MXP_M_FW_FAULT / 4] = MXP_FAULT_FIRMWARE;
	else mock_page[MXP_M_FW_ID / 4] ^= 1;
}
static u32 revoke_during_record(u32 offset, u32 value)
{
	if (offset == MXP_G2H_BASE + MXP_HEADER_BYTES) {
		mock_read_value = NULL; revoke_demand_generation();
	}
	return value;
}
static void test_demand_generation_revalidation(void)
{
	/* Between successful hint and recv, AND while recv reads the whole record. */
	for (unsigned during = 0; during < 2; during++)
	for (unsigned kind = 0; kind < 2; kind++)
	for (unsigned poll = 0; poll < 2; poll++) {
		struct fixture f; u8 packet[37] = {0}, out[1500]; struct mxp_info info;
		up(&f); CHECK(mxp_send(&f.guest, packet, sizeof(packet)) == MXP_OK);
		demand_revoke_kind = kind;
		if (during) mock_read_value = revoke_during_record;
		else before_frontend_recv = revoke_demand_generation;
		unsigned calls = frontend_recvs, writes = mock_packet_writes;
		u32 tail = mock_page[MXP_H_RX_TAIL / 4];
		if (poll) CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
		else CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == -EIO);
		CHECK(frontend_recvs == calls + 1 && !dev(&f)->rx_count);
		CHECK(mock_packet_writes == writes && mock_page[MXP_H_RX_TAIL / 4] == tail);
		CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
		CHECK(info.fault_reason == (kind ? MXP_FAULT_FIRMWARE : MXP_FAULT_METADATA));
		CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
		CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == -EIO);
		CHECK(frontend_recvs == calls + 1); cleanup(&f);
		CHECK(mock_packet_writes == writes);
	}
}
static void test_demand_corruption_no_credit(void)
{
	/* CRC/payload, invalid header and nonzero rounded padding are core-owned. */
	for (unsigned kind = 0; kind < 3; kind++) {
		struct fixture f; u8 packet[37] = {0}, out[1500]; struct mxp_info info;
		up(&f); CHECK(mxp_send(&f.guest, packet, sizeof(packet)) == MXP_OK);
		unsigned offset = kind == 0 ? MXP_HEADER_BYTES : kind == 1 ? MXP_R_MAGIC : MXP_HEADER_BYTES + 37;
		mock_page[(MXP_G2H_BASE + offset) / 4] ^= 1U << ((offset & 3) * 8);
		if (kind == 2) /* valid CRC cannot authorize nonzero padding */
			mock_page[(MXP_G2H_BASE + MXP_R_CRC) / 4] =
				mxp_record_crc((const u8 *)mock_page + MXP_G2H_BASE, mxp_record_bytes(37));
		u32 tail = mock_page[MXP_H_RX_TAIL / 4];
		CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == -EIO);
		CHECK(!dev(&f)->rx_count && mock_page[MXP_H_RX_TAIL / 4] == tail);
		CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
		CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
		CHECK(info.fault_reason == (kind == 0 ? MXP_FAULT_CRC : MXP_FAULT_HEADER));
		CHECK(!info.rx_packets); cleanup(&f);
	}
}
static struct fixture *credit_fixture;
static bool credit_observed;
static void check_copy_before_credit(u32 offset, u32 value)
{
	if (offset != MXP_H_RX_TAIL) return;
	struct et_packet *p = dev(credit_fixture);
	CHECK(!p->rx_count && value == mxp_record_bytes(37));
	for (unsigned i = 0; i < 37; i++) CHECK(p->rx[p->rx_head].bytes[i] == 0xa5);
	credit_observed = true;
}
static unsigned writes_after_demand_copy;
static void revoke_after_demand_copy(void)
{
	writes_after_demand_copy = mock_packet_writes;
	revoke_demand_generation();
}
static void test_demand_copy_credit_and_postcopy_validation(void)
{
	for (unsigned kind = 0; kind < 2; kind++) {
		struct fixture f; u8 packet[37], out[1500]; memset(packet, 0xa5, sizeof(packet));
		up(&f); CHECK(mxp_send(&f.guest, packet, sizeof(packet)) == MXP_OK);
		credit_fixture = &f; credit_observed = false; mock_write_at = check_copy_before_credit;
		demand_revoke_kind = kind; mock_after_copy = revoke_after_demand_copy;
		CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == -EIO);
		CHECK(credit_observed && !dev(&f)->rx_count);
		CHECK(mock_packet_writes == writes_after_demand_copy);
		mock_write_at = NULL; credit_fixture = NULL; cleanup(&f);
	}
}
static void test_demand_waitqueue_progress(void)
{
	struct fixture f; u8 packet[1500] = {0}, out[1500]; mxp_u32 len;
	struct blocker writer = {.f = &f}, reader = {.f = &f, .read = true}; pthread_t t;
	up(&f); CHECK(et_packet_write(&f.file, (char *)packet, sizeof(packet), NULL) == 1500);
	f.file.f_flags = 0; CHECK(!pthread_create(&t, NULL, blocked_call, &writer)); wait_for_block();
	CHECK(mxp_send(&f.guest, packet, 37) == MXP_OK);
	CHECK(mxp_recv(&f.guest, out, sizeof(out), &len) == MXP_OK && len == 1500);
	unsigned calls = frontend_recvs;
	CHECK(et_packet_poll(&f.file, NULL) & EPOLLIN); /* fresh TX credit + one RX wakes writer */
	CHECK(!pthread_join(t, NULL) && writer.result == 1500);
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == 37);
	CHECK(frontend_recvs == calls + 1); cleanup(&f);
	up(&f); f.file.f_flags = 0;
	CHECK(!pthread_create(&t, NULL, blocked_call, &reader)); wait_for_block();
	CHECK(mxp_send(&f.guest, packet, 37) == MXP_OK); calls = frontend_recvs;
	CHECK(et_packet_poll(&f.file, NULL) & EPOLLIN); /* wake a reader already asleep */
	CHECK(!pthread_join(t, NULL) && reader.result == 37);
	CHECK(frontend_recvs == calls + 1); cleanup(&f);
}
static atomic_int demand_copy_entered, demand_copy_release;
static void hold_demand_user_copy(void)
{
	atomic_store(&demand_copy_entered, 1);
	while (!atomic_load(&demand_copy_release)) sched_yield();
}
static void test_demand_stalled_copy_shutdown(void)
{
	for (unsigned removal = 0; removal < 2; removal++) {
		struct fixture f; u8 packet[37] = {0}; struct mxp_info info;
		struct blocker reader = {.f = &f, .read = true}; pthread_t t;
		up(&f); CHECK(mxp_send(&f.guest, packet, sizeof(packet)) == MXP_OK);
		struct et_packet *p = dev(&f);
		atomic_store(&demand_copy_entered, 0); atomic_store(&demand_copy_release, 0);
		mock_after_copy = hold_demand_user_copy;
		CHECK(!pthread_create(&t, NULL, blocked_call, &reader)); wait_atomic(&demand_copy_entered);
		CHECK(p->rx_count == 1); /* read_lock held, MMIO mutex MUST be free */
		if (removal) et_packet_remove(&f.et);
		else CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
		unsigned reads = mock_packet_reads, writes = mock_packet_writes, calls = frontend_recvs;
		CHECK(mock_unmapped && !p->rx_count && !p->work.scheduled);
		CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
		CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
		et_packet_progress(&p->work.work); /* stale callback also obeys fence */
		CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
		atomic_store(&demand_copy_release, 1);
		CHECK(!pthread_join(t, NULL) && reader.result == (removal ? -ENODEV : -EPIPE));
		CHECK(et_packet_read(&f.file, (char *)packet, sizeof(packet), NULL) == reader.result);
		CHECK(et_packet_write(&f.file, (char *)packet, sizeof(packet), NULL) == reader.result);
		CHECK(mock_packet_reads == reads && mock_packet_writes == writes && frontend_recvs == calls);
		if (removal) CHECK(et_packet_release(NULL, &f.file) == 0 && !f.pci.refs);
		else cleanup(&f);
	}
}

static void test_demand_peer_terminal(void)
{
	for (unsigned fault = 0; fault < 2; fault++) {
		struct fixture f; u8 packet[37] = {0}, out[1500];
		up(&f); CHECK(mxp_send(&f.guest, packet, sizeof(packet)) == MXP_OK);
		if (fault) {
			mock_page[MXP_G_FAULT / 4] = MXP_FAULT_CRC;
			mock_page[MXP_G_STATE / 4] = MXP_STATE_FAULT;
		} else CHECK(mxp_shutdown(&f.guest) == MXP_OK);
		unsigned calls = frontend_recvs; u32 tail = mock_page[MXP_H_RX_TAIL / 4];
		CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
		CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == (fault ? -EIO : -EPIPE));
		CHECK(frontend_recvs == calls && !dev(&f)->rx_count);
		CHECK(mock_page[MXP_H_RX_TAIL / 4] == tail); cleanup(&f);
	}
}

/* Pollwake/skip-sleep regression: a real recv-level AGAIN must not manufacture
 * a new registered-waiter event. Only the unchanged worker retries later.
 */
static void repeat_again_before_recv(void)
{
	arm_unstable_snapshot();
	before_frontend_recv = repeat_again_before_recv;
}
static void test_registered_poll_again_bounded(void)
{
	struct fixture f; u8 packet[1500] = {0}, out[1500];
	poll_table waiter = {0}, observer = {0};
	up(&f); CHECK(et_packet_write(&f.file, (char *)packet, sizeof(packet), NULL) == 1500);
	CHECK(mxp_send(&f.guest, packet, 37) == MXP_OK);
	poll_wait(&f.file, &dev(&f)->wait, &observer);
	unsigned calls = frontend_recvs, schedules = mock_schedules, writes = mock_packet_writes;
	u32 tail = mock_page[MXP_H_RX_TAIL / 4];
	mutex_lock(&dev(&f)->lock);
	CHECK(mxp_service(&dev(&f)->core) == MXP_OK); /* seed a stale positive hint */
	mutex_unlock(&dev(&f)->lock);
	for (unsigned cycle = 0; cycle < 32; cycle++) {
		arm_unstable_snapshot(); /* AGAIN in the initial frontend service */
		CHECK(et_packet_poll(&f.file, &waiter) == 0);
		CHECK(frontend_recvs == calls && !atomic_load(&waiter.wakes));
		CHECK(mock_poll_schedule_timeout(&waiter));
	}
	mock_read_value = NULL;
	before_frontend_recv = repeat_again_before_recv;
	for (unsigned cycle = 0; cycle < 32; cycle++) {
		unsigned evaluations = 0;
		/* Bounded do_poll-style model: triggered + no readiness skips sleep.
		 * Each external cycle must stop after ONE evaluation, not self-repoll.
		 */
		do {
			CHECK(et_packet_poll(&f.file, &waiter) == 0);
			CHECK(frontend_recv_result == MXP_AGAIN);
			evaluations++;
			if (mock_poll_schedule_timeout(&waiter)) break;
		} while (evaluations < 32);
		CHECK(evaluations == 1 && waiter.queue == &dev(&f)->wait);
		CHECK(!atomic_load(&waiter.wakes) && !atomic_load(&observer.wakes));
		CHECK(!atomic_load(&observer.triggered));
		CHECK(frontend_recvs == calls + cycle + 1 && !dev(&f)->rx_count);
		CHECK(mock_packet_writes == writes && mock_page[MXP_H_RX_TAIL / 4] == tail);
	}
	CHECK(waiter.sleeps == 64 && !waiter.repolls && mock_schedules == schedules);
	/* Even under continuing instability the existing worker supplies ONE
	 * periodic wake, not a demand-generated wake chain on every immediate poll.
	 */
	calls = frontend_recvs; tick(&f);
	CHECK(frontend_recvs == calls + 1 && frontend_recv_result == MXP_AGAIN);
	CHECK(atomic_load(&waiter.wakes) == 1 && atomic_load(&observer.wakes) == 1);
	CHECK(!mock_poll_schedule_timeout(&waiter) && !mock_poll_schedule_timeout(&observer));
	CHECK(mock_schedules == schedules + 1 && mock_last_delay == msecs_to_jiffies(ET_PACKET_POLL_MS));
	calls = frontend_recvs;
	CHECK(et_packet_poll(&f.file, &waiter) == 0);
	CHECK(frontend_recvs == calls + 1 && mock_poll_schedule_timeout(&waiter));
	CHECK(atomic_load(&waiter.wakes) == 1 && atomic_load(&observer.wakes) == 1);
	CHECK(waiter.repolls == 1 && mock_schedules == schedules + 1);
	/* Committed receive DOES notify both the caller and other waiters. Ready
	 * poll returns to its caller; the trigger is not an unready retry chain.
	 */
	before_frontend_recv = NULL; mock_read_value = NULL;
	CHECK(et_packet_poll(&f.file, &waiter) & EPOLLIN);
	CHECK(dev(&f)->rx_count == 1 && frontend_recvs == calls + 2);
	CHECK(atomic_load(&waiter.wakes) == 2 && atomic_load(&observer.wakes) == 2);
	CHECK(atomic_load(&waiter.triggered) && atomic_load(&observer.triggered));
	CHECK(et_packet_poll(&f.file, &waiter) & EPOLLIN);
	CHECK(atomic_load(&waiter.wakes) == 2 && frontend_recvs == calls + 2);
	mock_poll_unregister(&waiter); mock_poll_unregister(&observer);
	CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == 37);
	cleanup(&f);
	puts("registered poll: 32 service-AGAIN + 32 recv-AGAIN cycles, zero self-wakes/progress; one worker wake permits one bounded retry; committed RX wakes PASS");
}
static void test_registered_poll_real_credit_retry(void)
{
	/* Credit changes observed by a failed demand attempt are not sufficient
	 * to trust AGAIN status. Retry/wake is supplied by normal periodic work,
	 * including a TX-only pass with no RX hint/demand attempt at all.
	 */
	for (unsigned pending_rx = 0; pending_rx < 2; pending_rx++) {
		struct fixture f; u8 packet[1500] = {0}, out[1500]; mxp_u32 length;
		struct blocker writer = {.f = &f}; pthread_t thread; poll_table waiter = {0};
		up(&f); CHECK(et_packet_write(&f.file, (char *)packet, sizeof(packet), NULL) == 1500);
		CHECK(et_packet_write(&f.file, (char *)packet, 224, NULL) == 224); /* zero minimum-packet credits */
		CHECK(!dev(&f)->core.tx_free);
		f.file.f_flags = 0;
		CHECK(!pthread_create(&thread, NULL, blocked_call, &writer)); wait_for_block();
		CHECK(mxp_recv(&f.guest, out, sizeof(out), &length) == MXP_OK && length == 1500);
		if (pending_rx) CHECK(mxp_send(&f.guest, packet, 37) == MXP_OK);
		unsigned calls = frontend_recvs, schedules = mock_schedules;
		if (pending_rx) before_frontend_recv = arm_unstable_snapshot;
		__poll_t mask = et_packet_poll(&f.file, &waiter);
		CHECK(pending_rx ? mask == 0 : (mask & EPOLLOUT) != 0);
		CHECK(frontend_recvs == calls + pending_rx && !dev(&f)->rx_count);
		CHECK(dev(&f)->core.tx_free == mxp_record_bytes(1500)); /* actual returned credit */
		CHECK(waiter.queue == &dev(&f)->wait && !atomic_load(&waiter.wakes));
		CHECK(!atomic_load(&waiter.triggered) && mock_schedules == schedules);
		CHECK(atomic_load(&mock_waiting) == 1); /* no invented writer progress */
		if (pending_rx) CHECK(mock_poll_schedule_timeout(&waiter));
		mock_read_value = NULL; tick(&f);
		CHECK(!pthread_join(thread, NULL) && writer.result == 1500);
		CHECK(!dev(&f)->core.tx_free); /* writer used all returned credit */
		CHECK(atomic_load(&waiter.wakes) == 1 && !mock_poll_schedule_timeout(&waiter));
		CHECK(mock_schedules == schedules + 1 && mock_last_delay == msecs_to_jiffies(ET_PACKET_POLL_MS));
		mask = et_packet_poll(&f.file, &waiter);
		CHECK(pending_rx ? (mask & EPOLLIN) != 0 : mask == 0);
		CHECK(atomic_load(&waiter.wakes) == 1); /* no synthetic follow-up wake */
		if (!pending_rx) CHECK(mock_poll_schedule_timeout(&waiter));
		mock_poll_unregister(&waiter);
		if (pending_rx) CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == 37);
		cleanup(&f);
	}
	puts("registered poll: real TX credits survive recv AGAIN/TX-only service; periodic work wakes blocked writer and poll PASS");
}
static struct fixture *poll_terminal_fixture;
static unsigned poll_terminal_event;
static void terminal_before_recv(void)
{
	if (poll_terminal_event == 0) mock_page[MXP_M_FW_FAULT / 4] = MXP_FAULT_FIRMWARE;
	else if (poll_terminal_event == 2) CHECK(mxp_shutdown(&poll_terminal_fixture->guest) == MXP_OK);
	else {
		CHECK(poll_terminal_event == 3);
		mock_page[MXP_G_FAULT / 4] = MXP_FAULT_CRC;
		mock_page[MXP_G_STATE / 4] = MXP_STATE_FAULT;
	}
}
static void test_registered_poll_terminal_and_not_up(void)
{
	for (unsigned event = 0; event < 4; event++) {
		struct fixture f; u8 packet[37] = {0}, out[1500]; poll_table waiter = {0};
		up(&f); CHECK(mxp_send(&f.guest, packet, sizeof(packet)) == MXP_OK);
		poll_terminal_fixture = &f; poll_terminal_event = event;
		if (event == 1) mock_page[(MXP_G2H_BASE + MXP_HEADER_BYTES) / 4] ^= 1;
		else before_frontend_recv = terminal_before_recv;
		unsigned calls = frontend_recvs; u32 tail = mock_page[MXP_H_RX_TAIL / 4];
		CHECK(et_packet_poll(&f.file, &waiter) == (EPOLLERR | EPOLLHUP));
		CHECK(frontend_recvs == calls + 1 && !dev(&f)->rx_count);
		CHECK(frontend_recv_result == (event == 2 ? MXP_NOT_UP : MXP_FAULTED));
		CHECK(mock_page[MXP_H_RX_TAIL / 4] == tail);
		CHECK(atomic_load(&waiter.wakes) && atomic_load(&waiter.triggered));
		/* Terminal fail/refresh supplies the event, NOT synthetic RX progress. */
		unsigned wakes = atomic_load(&waiter.wakes), reads = mock_packet_reads, writes = mock_packet_writes;
		CHECK(et_packet_poll(&f.file, &waiter) == (EPOLLERR | EPOLLHUP));
		CHECK(et_packet_read(&f.file, (char *)out, sizeof(out), NULL) == (event == 2 ? -EPIPE : -EIO));
		CHECK(atomic_load(&waiter.wakes) == wakes && frontend_recvs == calls + 1);
		CHECK(mock_packet_reads == reads && mock_packet_writes == writes);
		mock_poll_unregister(&waiter); poll_terminal_fixture = NULL; cleanup(&f);
	}
	/* Nonterminal negotiation NOT_UP cannot pass the demand healthy-UP gate. */
	struct fixture f; poll_table waiter = {0}; probe(&f);
	unsigned calls = frontend_recvs;
	CHECK(et_packet_poll(&f.file, &waiter) == 0);
	CHECK(frontend_recvs == calls && !atomic_load(&waiter.wakes));
	CHECK(mock_poll_schedule_timeout(&waiter));
	CHECK(dev(&f)->work.scheduled); /* normal worker remains the future service */
	mock_poll_unregister(&waiter); cleanup(&f);
	puts("registered poll: CRC/revocation/peer-fault and recv NOT_UP terminal wakes preserved; negotiating NOT_UP has no demand self-wake PASS");
}

/* Native integration tests use the contract stub for lifecycle and explicitly
 * pump the REAL shared core under the frontend's mutex. This does not claim
 * coverage of the shared helper's Linux networking/thread/queue implementation.
 */
static void native_publish_check(struct miscdevice *misc)
{
	struct et_packet *p = container_of(misc, struct et_packet, misc);
	CHECK(p->net_mode && p->net && p->net->cookie == p);
	CHECK(!p->work.scheduled && mock_net_creates == 1);
	CHECK(p->misc.mode == 0600);
}
static void native_probe(struct fixture *f)
{
	setup(f); mx_packet_netdev = true;
	mock_misc_publish = native_publish_check;
	et_packet_start(&f->et);
	CHECK(dev(f) && dev(f)->registered && dev(f)->net_mode && dev(f)->net);
	CHECK(!dev(f)->work.scheduled && !mock_schedules);
	CHECK(mock_net_poll_us == MXP_NET_POLL_US_DEFAULT);
	mock_copy_mutex = frontend_io_mutex = &dev(f)->lock;
	f->file.private_data = &dev(f)->misc; f->file.f_flags = O_NONBLOCK;
	open_nonseekable(f);
}
static int native_service(struct fixture *f)
{
	struct mxp_net *n = dev(f)->net;
	mutex_lock(n->io_lock);
	int result = n->ops->service(n->cookie);
	mutex_unlock(n->io_lock);
	return result;
}
static void native_up(struct fixture *f)
{
	native_probe(f);
	CHECK(native_service(f) == -EAGAIN); /* valid HOST OFFER is not fresh UP */
	CHECK(mxp_attach(&f->guest, &et_packet_io_ops, &f->peer_io, MXP_GUEST, &guest_id) == MXP_OK);
	for (unsigned i = 0; i < 8; i++) {
		(void)mxp_service(&f->guest); (void)native_service(f);
	}
	CHECK(dev(f)->up && native_service(f) == 0);
	CHECK(!mock_schedules && !dev(f)->rx_count);
}
static int native_transfer(struct fixture *f, bool send, u8 *data, u32 size, u32 *len)
{
	struct mxp_net *n = dev(f)->net;
	int result;
	mutex_lock(n->io_lock);
	result = n->ops->service(n->cookie);
	if (!result) {
		result = send ? mxp_send(n->core, data, size) :
			mxp_recv(n->core, data, size, len);
		n->ops->result(n->cookie, result);
	}
	mutex_unlock(n->io_lock);
	return result;
}
static void test_native_discovery_and_failures(void)
{
	struct fixture f;
	setup(&f); mx_packet_netdev = true; mx_packet = false;
	et_packet_start(&f.et);
	CHECK(!dev(&f) && !mock_maps && !mock_reads && !mock_net_creates);
	for (unsigned value = 0; value < 2; value++) {
		setup(&f); mx_packet_netdev = true;
		mx_packet_poll_us = value ? MXP_NET_POLL_US_MAX + 1 : MXP_NET_POLL_US_MIN - 1;
		et_packet_start(&f.et);
		CHECK(!dev(&f) && !mock_maps && !mock_reads && !mock_net_creates);
	}
	setup(&f); mx_packet_netdev = true;
	le16(f.mgmt + 4, 136); le16(f.mgmt + 6, 1);
	le32(f.mgmt + 16, et_packet_dir_crc(f.mgmt + 80, 56));
	et_packet_start(&f.et);
	CHECK(!dev(&f) && !mock_maps && !mock_packet_reads && !mock_net_creates);
	for (unsigned failure = 0; failure < 3; failure++) {
		setup(&f); mx_packet_netdev = true;
		if (failure == 0) mock_net_create_error = -EOPNOTSUPP; /* CONFIG_NET=n */
		if (failure == 1) mock_net_create_error = -ENOMEM;
		if (failure == 2) mock_misc_error = -ENOMEM;
		et_packet_start(&f.et);
		CHECK(!dev(&f) && f.pci.refs == 0 && mock_unmaps == 1);
		CHECK(mock_page[MXP_H_STATE / 4] == MXP_STATE_QUIESCING);
		CHECK(mock_net_creates == 1 && !mock_schedules);
		CHECK(mock_misc_registers == (failure == 2 ? 1u : 0u));
		CHECK(mock_net_destroys == (failure == 2 ? 1u : 0u));
		CHECK(f.et.packet_reserved); /* failure does not remove alias exclusion */
	}
	/* Raw behavior must not depend on an unused native interval. */
	setup(&f); mx_packet_poll_us = 0; et_packet_start(&f.et);
	CHECK(dev(&f) && !dev(&f)->net_mode && !mock_net_creates && mock_schedules == 1);
	et_packet_remove(&f.et); CHECK(!f.pci.refs);
	for (unsigned bound = 0; bound < 2; bound++) {
		setup(&f); mx_packet_netdev = true;
		mx_packet_poll_us = bound ? MXP_NET_POLL_US_MAX : MXP_NET_POLL_US_MIN;
		et_packet_start(&f.et);
		CHECK(dev(&f) && mock_net_poll_us == mx_packet_poll_us);
		et_packet_remove(&f.et); CHECK(mock_net_destroys == 1 && !f.pci.refs);
	}
	puts("native host: parameter/discovery gates, CONFIG_NET/create/register failure one-way cleanup, raw interval independence PASS");
}
static void test_native_control_and_transfer(void)
{
	struct fixture f; u8 packet[1500], out[1500]; u32 len; struct mxp_info info;
	memset(packet, 0x6a, sizeof(packet)); native_up(&f);
	struct file second = {.private_data = &dev(&f)->misc};
	mock_privileged = false; CHECK(et_packet_open(NULL, &second) == -EPERM);
	mock_privileged = true; CHECK(et_packet_open(NULL, &second) == -EBUSY);
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
	CHECK(info.ready == 0 && info.local_state == MXP_STATE_UP && info.peer_state == MXP_STATE_UP);
	CHECK(info.firmware_id[0] == 1 && info.guest_boot_id[0] == guest_id.word[0]);
	CHECK(mxp_send(&f.guest, packet, 37) == MXP_OK);
	u32 tail = mock_page[MXP_H_RX_TAIL / 4];
	unsigned calls = frontend_recvs, reads = mock_packet_reads, writes = mock_packet_writes;
	tick(&f); /* accidental stale raw worker is inert even while native RX pending */
	CHECK(mock_packet_reads == reads && mock_packet_writes == writes && !mock_schedules);
	mock_copy_fail = true; /* invalid user bytes must never even be copied */
	for (unsigned i = 0; i < 3; i++) {
		size_t size = i == 0 ? 0 : i == 1 ? 1 : MXP_MAX_PAYLOAD + 1;
		CHECK(et_packet_read(&f.file, NULL, size, NULL) == -EBUSY);
		CHECK(et_packet_write(&f.file, NULL, size, NULL) == -EBUSY);
	}
	mock_copy_fail = false;
	poll_table waiter = {0};
	for (unsigned i = 0; i < 32; i++) {
		CHECK(et_packet_poll(&f.file, &waiter) == 0);
		CHECK(mock_poll_schedule_timeout(&waiter));
	}
	CHECK(!atomic_load(&waiter.wakes) && !dev(&f)->rx_count && frontend_recvs == calls);
	CHECK(mock_page[MXP_H_RX_TAIL / 4] == tail);
	CHECK(mock_packet_reads == reads && mock_packet_writes == writes); /* all denied I/O/poll */
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
	CHECK(!info.ready && info.rx_used && !info.rx_packets && !info.tx_packets);
	CHECK(native_transfer(&f, false, out, sizeof(out), &len) == MXP_OK);
	CHECK(len == 37 && !memcmp(out, packet, len) && !dev(&f)->rx_count);
	CHECK(native_transfer(&f, true, packet, 41, &len) == MXP_OK);
	CHECK(mxp_recv(&f.guest, out, sizeof(out), &len) == MXP_OK && len == 41);
	CHECK(!memcmp(out, packet, len));
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
	CHECK(info.rx_packets == 1 && info.tx_packets == 1 && info.rx_bytes == 37 && info.tx_bytes == 41);
	CHECK(!info.ready && !mock_schedules && !dev(&f)->work.scheduled);
	struct mxp_status before, after;
	mxp_get_status(&dev(&f)->core, &before);
	CHECK(et_packet_release(NULL, &f.file) == 0);
	f.file.private_data = &dev(&f)->misc;
	CHECK(et_packet_open(NULL, &f.file) == 0);
	mxp_get_status(&dev(&f)->core, &after);
	CHECK(!memcmp(&before, &after, sizeof(before))); /* no transfer of session ownership */
	mock_poll_unregister(&waiter); cleanup(&f);
	CHECK(mock_net_destroys == 1);
	puts("native host: root/exclusive control FD, no bytes/readiness/demand/worker, real-core RX/TX and diagnostics, persistent reopen PASS");
}
static void test_native_fresh_service_and_result(void)
{
	struct fixture f; u8 packet[1500] = {0}, out[1500]; u32 len;
	native_up(&f);
	CHECK(native_transfer(&f, true, packet, sizeof(packet), &len) == MXP_OK);
	CHECK(native_transfer(&f, true, packet, sizeof(packet), &len) == MXP_AGAIN);
	CHECK(!dev(&f)->tx_free && !dev(&f)->error);
	CHECK(mxp_recv(&f.guest, out, sizeof(out), &len) == MXP_OK);
	CHECK(native_service(&f) == 0 && dev(&f)->tx_free >= mxp_record_bytes(sizeof(packet)));
	arm_unstable_snapshot();
	CHECK(native_service(&f) == -EAGAIN && !dev(&f)->tx_free && !dev(&f)->error);
	mock_read_value = NULL;
	CHECK(native_service(&f) == 0);
	mutex_lock(&dev(&f)->lock);
	dev(&f)->net->ops->result(dev(&f), MXP_AGAIN);
	CHECK(!dev(&f)->tx_free && !dev(&f)->error);
	dev(&f)->net->ops->result(dev(&f), MXP_NOT_UP);
	CHECK(!dev(&f)->error);
	dev(&f)->net->ops->result(dev(&f), MXP_INVALID);
	CHECK(dev(&f)->error == -EIO);
	mutex_unlock(&dev(&f)->lock);
	unsigned reads = mock_packet_reads, writes = mock_packet_writes;
	CHECK(native_service(&f) == -EIO);
	CHECK(et_packet_write(&f.file, NULL, 0, NULL) == -EIO);
	CHECK(et_packet_read(&f.file, NULL, 1501, NULL) == -EIO);
	CHECK(!mock_schedules && reads == mock_packet_reads && writes == mock_packet_writes);
	cleanup(&f);
	/* A CRC fault is only discovered by actual recv, not the service hint.
	 * Its result callback must latch frontend EIO and never publish RX credit.
	 */
	native_up(&f);
	CHECK(mxp_send(&f.guest, packet, 37) == MXP_OK);
	mock_page[(MXP_G2H_BASE + MXP_HEADER_BYTES) / 4] ^= 1;
	u32 tail = mock_page[MXP_H_RX_TAIL / 4];
	CHECK(native_transfer(&f, false, out, sizeof(out), &len) == MXP_FAULTED);
	CHECK(dev(&f)->error == -EIO && !dev(&f)->rx_count && !mock_schedules);
	CHECK(mock_page[MXP_H_RX_TAIL / 4] == tail);
	CHECK(et_packet_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
	cleanup(&f);
	for (unsigned event = 0; event < 4; event++) {
		native_up(&f); poll_table waiter = {0};
		CHECK(et_packet_poll(&f.file, &waiter) == 0);
		if (event == 0) mock_page[MXP_M_FW_ID / 4] ^= 1;
		else if (event == 1) mock_page[MXP_M_FW_FAULT / 4] = MXP_FAULT_FIRMWARE;
		else if (event == 2) CHECK(mxp_shutdown(&f.guest) == MXP_OK);
		else {
			mock_page[MXP_G_STATE / 4] = MXP_STATE_FAULT;
			mock_page[MXP_G_FAULT / 4] = MXP_FAULT_CRC;
		}
		int error = event == 2 ? -EPIPE : -EIO;
		/* Newly bad SRAM is intentionally invisible to cached control calls.
		 * Only the next native pump service diagnoses it and wakes poll.
		 */
		reads = mock_packet_reads; writes = mock_packet_writes;
		CHECK(et_packet_read(&f.file, NULL, 0, NULL) == -EBUSY);
		CHECK(et_packet_write(&f.file, NULL, 1501, NULL) == -EBUSY);
		CHECK(et_packet_poll(&f.file, &waiter) == 0);
		CHECK(!dev(&f)->error && !atomic_load(&waiter.wakes));
		CHECK(mock_poll_schedule_timeout(&waiter));
		CHECK(reads == mock_packet_reads && writes == mock_packet_writes);
		CHECK(native_service(&f) == error);
		CHECK(mock_packet_reads > reads);
		CHECK(atomic_load(&waiter.wakes));
		reads = mock_packet_reads; writes = mock_packet_writes;
		CHECK(et_packet_poll(&f.file, &waiter) == (EPOLLERR | EPOLLHUP));
		CHECK(et_packet_read(&f.file, NULL, 0, NULL) == error);
		CHECK(et_packet_write(&f.file, NULL, 1501, NULL) == error);
		CHECK(reads == mock_packet_reads && writes == mock_packet_writes);
		mock_poll_unregister(&waiter); cleanup(&f);
	}
	puts("native host: cached denied I/O/poll has zero MMIO before and after fault; next native pump diagnoses identity/revocation/peer-fault/peer-quiesce and wakes waiters; result latching PASS");
}
static void test_native_terminal_lifecycle(void)
{
	for (unsigned removal = 0; removal < 2; removal++) {
		struct fixture f; struct mxp_info info; native_up(&f);
		struct et_packet *p = dev(&f);
		unsigned reads = mock_packet_reads, writes = mock_packet_writes;
		if (removal) {
			/* Treat MMIO as already dead: any subsequent access aborts. */
			mock_unmapped = true;
			et_packet_remove(&f.et);
			CHECK(!p->net && mock_net_destroys == 1);
			CHECK(reads == mock_packet_reads && writes == mock_packet_writes);
		} else {
			CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
			CHECK(p->net && p->net->stopped && !mock_net_destroys);
			CHECK(mock_page[MXP_H_STATE / 4] == MXP_STATE_QUIESCING);
		}
		CHECK(!p->io && !p->rx_count && !p->work.scheduled && mock_unmaps == 1);
		reads = mock_packet_reads; writes = mock_packet_writes;
		CHECK(et_packet_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
		CHECK(info.ready == (MXP_READY_ERROR | MXP_READY_HUP));
		CHECK(et_packet_read(&f.file, NULL, 0, NULL) == (removal ? -ENODEV : -EPIPE));
		CHECK(et_packet_write(&f.file, NULL, 1501, NULL) == (removal ? -ENODEV : -EPIPE));
		CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
		CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
		et_packet_progress(&p->work.work);
		CHECK(reads == mock_packet_reads && writes == mock_packet_writes);
		if (!removal) {
			et_packet_remove(&f.et);
			CHECK(!p->net && mock_net_destroys == 1);
		}
		CHECK(p->ref.count == 1 && f.pci.refs == 1);
		CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
		CHECK(et_packet_release(NULL, &f.file) == 0 && !f.pci.refs);
	}
	/* AER stop leaves the object until remove, and must not touch dead MMIO. */
	struct fixture f; native_up(&f);
	unsigned reads = mock_packet_reads, writes = mock_packet_writes;
	mock_unmapped = true; et_packet_stop(&f.et);
	CHECK(dev(&f)->net->stopped && !mock_net_destroys);
	CHECK(reads == mock_packet_reads && writes == mock_packet_writes);
	cleanup(&f); CHECK(mock_net_destroys == 1);
	puts("native host: QUIESCE join-before-unmap, idempotence, no dead-MMIO AER/removal, unregister-before-ref-drop and surviving control FD PASS");
}
static atomic_int native_stop_entered;
static void native_join_observe(struct mxp_net *n)
{
	CHECK(n->stopped && !mock_unmapped);
	atomic_store(&native_stop_entered, 1);
}
static void *active_native_pump(void *cookie)
{
	struct fixture *f = cookie;
	struct mxp_net *n = dev(f)->net;
	atomic_fetch_add(&n->running, 1);
	(void)native_service(f);
	atomic_store(&worker_body_done, 1);
	while (!atomic_load(&release_worker_exit)) sched_yield();
	atomic_fetch_sub(&n->running, 1);
	return NULL;
}
static void test_native_quiesce_waits_for_pump(void)
{
	struct fixture f; pthread_t pump, stop; struct quiesce_thread_arg arg = {&f, -1};
	native_up(&f);
	atomic_store(&worker_read_entered, 0); atomic_store(&release_worker_read, 0);
	atomic_store(&worker_body_done, 0); atomic_store(&release_worker_exit, 0);
	atomic_store(&quiesce_started, 0); atomic_store(&quiesce_done, 0);
	atomic_store(&native_stop_entered, 0);
	mock_read_hook = pause_worker_mmio; mock_net_stop_hook = native_join_observe;
	CHECK(!pthread_create(&pump, NULL, active_native_pump, &f));
	wait_atomic(&worker_read_entered);
	CHECK(!pthread_create(&stop, NULL, quiesce_thread, &arg));
	wait_atomic(&quiesce_started);
	CHECK(!atomic_load(&quiesce_done) && !mock_unmaps);
	atomic_store(&release_worker_read, 1);
	wait_atomic(&worker_body_done); wait_atomic(&native_stop_entered);
	CHECK(!atomic_load(&quiesce_done) && !mock_unmaps); /* io unlocked, join still pending */
	atomic_store(&release_worker_exit, 1);
	CHECK(!pthread_join(pump, NULL) && !pthread_join(stop, NULL));
	CHECK(!arg.result && mock_unmaps == 1 && dev(&f)->net->stopped && !mock_schedules);
	mock_net_stop_hook = NULL; cleanup(&f);
	puts("native host: QUIESCE serializes with in-flight real core service and waits for simulated pump exit before unmapping PASS");
}

static atomic_int native_destroy_entered, native_destroy_release, native_quiesce_count;
static void pause_native_destroy(struct mxp_net *n)
{
	struct et_packet *p = n->cookie;
	CHECK(!p->net && p->stopped && !p->io); /* pointer cleared under stop_lock */
	int result = pthread_mutex_trylock(&p->stop_lock.value);
	CHECK(result == EBUSY);
	atomic_store(&native_destroy_entered, 1);
	while (!atomic_load(&native_destroy_release)) sched_yield();
}
static void *native_remove_thread(void *cookie)
{
	struct fixture *f = cookie;
	et_packet_remove(&f->et);
	return NULL;
}
static void *native_repeated_quiesce_thread(void *cookie)
{
	struct quiesce_thread_arg *arg = cookie;
	atomic_store(&quiesce_started, 1);
	for (unsigned i = 0; i < 64; i++) {
		arg->result = et_packet_ioctl(&arg->fixture->file, MXP_IOC_QUIESCE, 0);
		if (arg->result)
			break;
		atomic_fetch_add(&native_quiesce_count, 1);
	}
	atomic_store(&quiesce_done, 1);
	return NULL;
}
static void test_native_destroy_quiesce_race(void)
{
	struct fixture f; pthread_t remove, stop; struct quiesce_thread_arg arg = {&f, -1};
	native_up(&f); struct et_packet *p = dev(&f);
	atomic_store(&native_destroy_entered, 0); atomic_store(&native_destroy_release, 0);
	atomic_store(&native_quiesce_count, 0);
	atomic_store(&quiesce_started, 0); atomic_store(&quiesce_done, 0);
	mock_net_destroy_hook = pause_native_destroy;
	CHECK(!pthread_create(&remove, NULL, native_remove_thread, &f));
	wait_atomic(&native_destroy_entered);
	CHECK(!pthread_create(&stop, NULL, native_repeated_quiesce_thread, &arg)); wait_atomic(&quiesce_started);
	CHECK(!atomic_load(&quiesce_done)); /* cannot dereference helper during unregister */
	atomic_store(&native_destroy_release, 1);
	CHECK(!pthread_join(remove, NULL) && !pthread_join(stop, NULL));
	CHECK(!arg.result && !p->net && p->ref.count == 1 && mock_net_destroys == 1);
	CHECK(atomic_load(&native_quiesce_count) == 64);
	unsigned reads = mock_packet_reads, writes = mock_packet_writes;
	CHECK(et_packet_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
	CHECK(reads == mock_packet_reads && writes == mock_packet_writes);
	CHECK(et_packet_release(NULL, &f.file) == 0 && !f.pci.refs);
	mock_net_destroy_hook = NULL;
	puts("native host: concurrent remove/unregister and 64 repeated control QUIESCE calls serialize under stop_lock with cleared helper pointer PASS");
}
static void native_publish_quiesce(struct miscdevice *misc)
{
	native_publish_check(misc);
	struct file file = {.private_data = misc};
	CHECK(et_packet_open(NULL, &file) == 0);
	CHECK(et_packet_ioctl(&file, MXP_IOC_QUIESCE, 0) == 0);
	CHECK(et_packet_release(NULL, &file) == 0);
}
static void test_native_early_control_quiesce(void)
{
	struct fixture f; setup(&f); mx_packet_netdev = true;
	mock_misc_publish = native_publish_quiesce;
	et_packet_start(&f.et);
	CHECK(dev(&f) && dev(&f)->stopped && dev(&f)->net->stopped);
	CHECK(mock_unmaps == 1 && !mock_schedules);
	et_packet_remove(&f.et);
	CHECK(mock_net_destroys == 1 && !f.pci.refs);
	puts("native host: control QUIESCE during misc publication cannot race helper creation or rearm raw worker PASS");
}

int main(void)
{
	CHECK(!mx_packet_bdf[0]); /* actual module default, before any fixture reset */
	test_bdf_selector();
	test_demand_read_poll_retention();
	test_registered_poll_again_bounded(); test_registered_poll_real_credit_retry();
	test_registered_poll_terminal_and_not_up();
	test_demand_bounds_worker_policy();
	test_demand_peer_terminal(); test_demand_again_is_not_hint(); test_demand_generation_revalidation();
	test_demand_corruption_no_credit(); test_demand_copy_credit_and_postcopy_validation();
	test_demand_waitqueue_progress(); test_demand_stalled_copy_shutdown();
	puts("host demand RX: no-worker read/poll, single fetch/full FIFO, AGAIN, revocation/CRC, retention/reopen, waiters and stalled-copy fences PASS");
	test_discovery_gate(); test_future_alias_exclusion(); test_startup_serializes_legacy_mapping(); test_firmware_terminal_revocation(); test_offer_info(); test_frame_api();
	test_bounded_rx_and_credits(); test_blocking(); test_fault_wakes_both_directions();
	test_fault_during_user_copy(); test_fault_remove();
	test_quiesce_ioctl(); test_quiesce_wakes_blocked_calls(); test_quiesce_during_user_copy();
	test_quiesce_waits_for_active_worker();
	test_native_discovery_and_failures(); test_native_control_and_transfer();
	test_native_fresh_service_and_result(); test_native_terminal_lifecycle();
	test_native_quiesce_waits_for_pump();
	test_native_destroy_quiesce_race(); test_native_early_control_quiesce();
	printf("actual host frontend mock tests: %u checks PASS\n", checks);
	return 0;
}
