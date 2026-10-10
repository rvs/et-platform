/* SPDX-License-Identifier: GPL-2.0-only */
/* Compile the real built-in frontend with mocked kernel/MMIO, real shared core. */
#include "kernel-shim.h"
#include <assert.h>
#include <time.h>
#include <unistd.h>
#include "core.h"
/* Frontend-boundary instrumentation only; delegate to the unmodified real core. */
static unsigned frontend_recvs;
static int frontend_recv_result;
static struct mutex *frontend_io_mutex;
static void (*before_frontend_recv)(void);
static int frontend_recv(struct mxp *core, void *data, mxp_u32 capacity, mxp_u32 *length)
{
    assert(frontend_io_mutex);
    assert(mock_copy_mmio_locked);
    assert(pthread_mutex_trylock(&frontend_io_mutex->value)==EBUSY);
    frontend_recvs++;
    if (before_frontend_recv) {
        void (*hook)(void)=before_frontend_recv; before_frontend_recv=NULL; hook();
    }
    return frontend_recv_result = mxp_recv(core,data,capacity,length);
}
#define mxp_recv frontend_recv
#include "et_mx_packet_driver.c"
#undef mxp_recv

struct fixture { struct platform_device device; struct file file; struct mxp host; };
static struct mxp_id host_id={{0x51,0x52,0x53,0x54}};
static void init_page(void)
{
    const struct { u32 offset,value; } constants[]={
        {MXP_M_MAGIC,MXP_PAGE_MAGIC},{MXP_M_ABI,MXP_ABI_VERSION},
        {MXP_M_PAGE_BYTES,MXP_PAGE_BYTES},{MXP_M_META_BYTES,MXP_META_BYTES},
        {MXP_M_RING_BYTES,MXP_RING_BYTES},{MXP_M_HEADER_BYTES,MXP_HEADER_BYTES},
        {MXP_M_MAX_PAYLOAD,MXP_MAX_PAYLOAD},{MXP_M_FEATURES,MXP_V1_FEATURES},
        {MXP_M_H2G_BASE,MXP_H2G_BASE},{MXP_M_G2H_BASE,MXP_G2H_BASE},
        {MXP_M_GAP_BYTES,MXP_GAP_BYTES},{MXP_M_PAGE_FLAGS,MXP_PAGE_INITIALIZED}
    };
    memset(mock_page,0,sizeof(mock_page));
    for (unsigned int i=0;i<sizeof(constants)/sizeof(constants[0]);i++)
        mock_page[constants[i].offset/4]=constants[i].value;
    for(unsigned int i=0;i<4;i++) mock_page[MXP_M_FW_ID/4+i]=i+1;
    mock_bootstrap=true; mock_rng=true; mock_unmapped=false; mock_copy_fail=false;
    mock_privileged=true; mock_interrupt=false; mock_reads=mock_writes=0;
    mock_cancel_probe=NULL; mock_cancel_cookie=NULL;
    mock_copy_mutex=frontend_io_mutex=NULL;
    mock_read_value=NULL; mock_write_at=NULL; mock_after_copy=NULL;
    before_frontend_recv=NULL; frontend_recvs=0;
    mock_schedules=0; mock_last_delay=0;
    mock_copy_prefix=0;
    for(unsigned int i=0;i<4;i++) mock_fw_id[i]=i+1;
}
static struct mxp_device *dev(struct fixture *f) { return f->device.data; }
static void tick(struct fixture *f) { mxp_worker(&dev(f)->worker.work); }
static void probe(struct fixture *f)
{
    memset(f,0,sizeof(*f)); init_page();
    f->device.resource.start=MXP_PHYS_BASE;
    f->device.resource.end=MXP_PHYS_BASE+MXP_PAGE_BYTES-1;
    assert(mxp_probe(&f->device)==0);
    mock_copy_mutex=frontend_io_mutex=&dev(f)->io_lock;
    f->file.private_data=&dev(f)->misc;
    f->file.f_flags=O_NONBLOCK;
    assert(mxp_open(NULL,&f->file)==0);
}
static void up(struct fixture *f)
{
    probe(f);
    assert(mxp_attach(&f->host,&mxp_mmio_ops,dev(f),MXP_HOST,&host_id)==MXP_OK);
    tick(f);
    int result=mxp_service(&f->host);
    assert(result==MXP_NOT_UP || result==MXP_OK);
    tick(f); assert(mxp_service(&f->host)==MXP_OK);
    tick(f); assert(dev(f)->up);
}
static void cleanup(struct fixture *f)
{
    mxp_release(NULL,&f->file);
    mxp_remove(&f->device);
}
static void test_bootstrap_and_rng(void)
{
    struct fixture f;
    memset(&f,0,sizeof(f)); init_page();
    f.device.resource.start=MXP_PHYS_BASE;
    f.device.resource.end=MXP_PHYS_BASE+MXP_PAGE_BYTES-1;
    mock_bootstrap=false;
    assert(mxp_probe(&f.device)==-ENODEV);
    assert(mock_reads==0 && mock_writes==0);
    f.device.resource.start++;
    assert(mxp_probe(&f.device)==-EINVAL);
    assert(mock_reads==0 && mock_writes==0);
    probe(&f); mock_rng=false; tick(&f);
    assert(!dev(&f)->attached && mock_reads==0 && mock_writes==0);
    struct mxp_info info;
    assert(mxp_ioctl(&f.file,MXP_IOC_GET_INFO,(unsigned long)&info)==0);
    assert(info.version==MXP_INFO_VERSION && info.size==MXP_INFO_BYTES);
    assert(info.role==MXP_GUEST && info.flags==MXP_INFO_RAW_TIME_VALID);
    assert(info.raw_time==UINT64_C(0x123456789abc));
    assert(mock_reads==0 && mock_writes==0);
    mock_rng=true; tick(&f); assert(dev(&f)->attached);
    assert(mock_writes==0); /* guest DOWN before host offer writes no page words */
    cleanup(&f);
    probe(&f); dev(&f)->firmware.word[0]^=1; tick(&f);
    assert(dev(&f)->fault && !dev(&f)->attached && mock_writes==0);
    cleanup(&f); assert(mock_writes==0);
}
static void test_packet_api(void)
{
    struct fixture f; u8 packet[1500], output[1500]; struct file other;
    memset(packet,0xa5,sizeof(packet)); up(&f);
    other.private_data=&dev(&f)->misc;
    assert(mxp_open(NULL,&other)==-EBUSY);
    mock_privileged=false; assert(mxp_open(NULL,&other)==-EPERM); mock_privileged=true;
    assert(mxp_write(&f.file,(char *)packet,0,NULL)==-EINVAL);
    assert(mxp_read(&f.file,(char *)output,0,NULL)==-EINVAL);
    assert(mxp_write(&f.file,(char *)packet,1501,NULL)==-EMSGSIZE);
    assert(mxp_read(&f.file,(char *)output,sizeof(output),NULL)==-EAGAIN);
    assert(mxp_send(&f.host,packet,37)==MXP_OK); tick(&f);
    assert(mxp_poll(&f.file,NULL)&EPOLLIN);
    assert(mxp_read(&f.file,(char *)output,36,NULL)==-EMSGSIZE);
    assert(dev(&f)->rx_count==1);
    mock_copy_fail=true; assert(mxp_read(&f.file,(char *)output,1500,NULL)==-EFAULT);
    mock_copy_fail=false; assert(dev(&f)->rx_count==1);
    struct mxp_id identity=dev(&f)->status.guest_boot_id;
    mxp_release(NULL,&f.file); f.file.private_data=&dev(&f)->misc;
    assert(mxp_open(NULL,&f.file)==0);
    assert(!memcmp(&identity,&dev(&f)->status.guest_boot_id,sizeof(identity)));
    assert(mxp_read(&f.file,(char *)output,sizeof(output),NULL)==37);
    assert(!memcmp(output,packet,37) && dev(&f)->rx_count==0);
    assert(mxp_write(&f.file,(char *)packet,1500,NULL)==1500);
    assert(mxp_write(&f.file,(char *)packet,1500,NULL)==-EAGAIN);
    assert(mxp_send(&f.host,packet,41)==MXP_OK); tick(&f);
    assert(mxp_read(&f.file,(char *)output,sizeof(output),NULL)==41);
    mxp_u32 length=0;
    assert(mxp_recv(&f.host,output,sizeof(output),&length)==MXP_OK && length==1500);
    tick(&f); assert(mxp_write(&f.file,(char *)packet,1500,NULL)==1500);
    cleanup(&f);
}
struct writer { struct fixture *f; ssize_t result; };
static void *write_thread(void *cookie)
{
    struct writer *w=cookie; u8 packet[1500]; memset(packet,0x5c,sizeof(packet));
    w->result=mxp_write(&w->f->file,(char *)packet,sizeof(packet),NULL); return NULL;
}
static void test_blocked_writer_progress(void)
{
    struct fixture f; struct writer writer={&f,0}; pthread_t thread;
    u8 packet[1500],output[1500]; mxp_u32 length; memset(packet,0xef,sizeof(packet));
    up(&f); assert(mxp_write(&f.file,(char *)packet,sizeof(packet),NULL)==1500);
    f.file.f_flags=0; assert(!pthread_create(&thread,NULL,write_thread,&writer));
    for(unsigned int i=0;i<1000 && !atomic_load(&mock_waiting);i++) usleep(1000);
    assert(atomic_load(&mock_waiting));
    assert(mxp_send(&f.host,packet,73)==MXP_OK); tick(&f);
    assert(mxp_read(&f.file,(char *)output,sizeof(output),NULL)==73);
    assert(mxp_recv(&f.host,output,sizeof(output),&length)==MXP_OK && length==1500);
    tick(&f); assert(!pthread_join(thread,NULL)); assert(writer.result==1500);
    mock_interrupt=true;
    assert(mxp_write(&f.file,(char *)packet,sizeof(packet),NULL)==-ERESTARTSYS);
    mock_interrupt=false;
    cleanup(&f);
}
static void test_bounded_rx(void)
{
    struct fixture f; u8 packet[1],output[1500];
    up(&f);
    for(unsigned int i=0;i<MXP_RX_SLOTS+1;i++) {
        packet[0]=(u8)i;
        assert(mxp_send(&f.host,packet,sizeof(packet))==MXP_OK); tick(&f);
        assert(dev(&f)->rx_count<=MXP_RX_SLOTS);
    }
    assert(dev(&f)->rx_count==MXP_RX_SLOTS);
    assert(mxp_read(&f.file,(char *)output,sizeof(output),NULL)==1 && output[0]==0);
    tick(&f); assert(dev(&f)->rx_count==MXP_RX_SLOTS);
    for(unsigned int i=1;i<MXP_RX_SLOTS+1;i++)
        assert(mxp_read(&f.file,(char *)output,sizeof(output),NULL)==1 && output[0]==i);
    cleanup(&f);
}
static void *read_thread(void *cookie)
{
    struct writer *w=cookie; u8 packet[1500];
    w->result=mxp_read(&w->f->file,(char *)packet,sizeof(packet),NULL); return NULL;
}
static void test_blocked_remove(void)
{
    struct fixture f; struct writer reader={&f,0}; pthread_t thread;
    up(&f); f.file.f_flags=0;
    assert(!pthread_create(&thread,NULL,read_thread,&reader));
    for(unsigned int i=0;i<1000 && !atomic_load(&mock_waiting);i++) usleep(1000);
    assert(atomic_load(&mock_waiting));
    mxp_remove(&f.device); mock_unmapped=true;
    unsigned int reads=mock_reads,writes=mock_writes;
    assert(!pthread_join(thread,NULL)); assert(reader.result==-ENODEV);
    assert(mock_reads==reads && mock_writes==writes);
    mxp_release(NULL,&f.file); mock_unmapped=false;
}
static void test_fault_and_remove(void)
{
    struct fixture f; u8 packet[1500]={0}; unsigned int reads,writes;
    up(&f); assert(mxp_send(&f.host,packet,37)==MXP_OK); tick(&f);
    mock_page[MXP_H_NONCE/4]^=1; /* observable peer reboot/identity loss */
    assert(mxp_poll(&f.file,NULL)==(EPOLLERR|EPOLLHUP));
    assert(dev(&f)->rx_count==0);
    assert(mxp_read(&f.file,(char *)packet,sizeof(packet),NULL)==-EIO);
    assert(mxp_write(&f.file,(char *)packet,37,NULL)==-EIO);
    cleanup(&f);
    up(&f); assert(mxp_shutdown(&f.host)==MXP_OK);
    assert(mxp_write(&f.file,(char *)packet,37,NULL)==-EPIPE);
    assert(mxp_read(&f.file,(char *)packet,sizeof(packet),NULL)==-EPIPE);
    assert(mxp_poll(&f.file,NULL)==(EPOLLERR|EPOLLHUP));
    cleanup(&f);
    up(&f); unsigned int frees=mock_frees;
    mxp_remove(&f.device); assert(mock_frees==frees); /* fd holds kref */
    reads=mock_reads; writes=mock_writes; mock_unmapped=true;
    assert(mxp_poll(&f.file,NULL)==(EPOLLERR|EPOLLHUP));
    assert(mxp_read(&f.file,(char *)packet,sizeof(packet),NULL)==-ENODEV);
    assert(mxp_write(&f.file,(char *)packet,37,NULL)==-ENODEV);
    struct mxp_info info;
    assert(mxp_ioctl(&f.file,MXP_IOC_GET_INFO,(unsigned long)&info)==0);
    assert(info.ready==(MXP_READY_ERROR|MXP_READY_HUP));
    assert(mxp_ioctl(&f.file,0,(unsigned long)&info)==-ENOTTY);
    assert(mock_reads==reads && mock_writes==writes);
    mxp_release(NULL,&f.file); assert(mock_frees==frees+1);
    assert(mock_cancels);
    mock_unmapped=false;
}
static void test_firmware_revocation(void)
{
    struct fixture f; u8 packet[1500]={0}; struct mxp_info info;
    probe(&f);
    mock_page[MXP_M_FW_FAULT/4]=MXP_FAULT_FIRMWARE;
    tick(&f);
    assert(dev(&f)->fault && !dev(&f)->attached && mock_writes==0);
    cleanup(&f); assert(mock_writes==0);
    up(&f); assert(mxp_send(&f.host,packet,37)==MXP_OK); tick(&f);
    assert(dev(&f)->rx_count==1);
    unsigned int writes=mock_writes;
    mock_page[MXP_M_FW_FAULT/4]=MXP_FAULT_FIRMWARE;
    assert(mxp_read(&f.file,(char *)packet,sizeof(packet),NULL)==-EIO);
    assert(dev(&f)->rx_count==0 && mock_writes==writes);
    assert(mxp_poll(&f.file,NULL)==(EPOLLERR|EPOLLHUP));
    assert(mxp_ioctl(&f.file,MXP_IOC_GET_INFO,(unsigned long)&info)==0);
    assert(info.fault_reason==MXP_FAULT_FIRMWARE);
    assert(mock_writes==writes);
    cleanup(&f); assert(mock_writes==writes); /* no quiesce into revoked page */
}

static void cancellation_io_unlocked(void *cookie)
{
    struct mxp_device *d=cookie;
    /* If cancellation held io_lock, a real in-flight worker would deadlock. */
    struct timespec deadline;
    assert(!clock_gettime(CLOCK_REALTIME,&deadline)); deadline.tv_sec++;
    assert(pthread_mutex_timedlock(&d->io_lock.value,&deadline)==0);
    assert(d->stopping);
    mutex_unlock(&d->io_lock);
}

static void test_quiesce_busy_writer(void)
{
    struct fixture f; struct writer writer={&f,0}; pthread_t thread;
    struct mxp_info before,after; u8 packet[1500]={0};
    up(&f);
    assert(mxp_ioctl(&f.file,MXP_IOC_GET_INFO,(unsigned long)&before)==0);
    assert(mxp_write(&f.file,(char *)packet,sizeof(packet),NULL)==1500);
    assert(mxp_send(&f.host,packet,37)==MXP_OK); tick(&f);
    assert(dev(&f)->rx_count==1);
    u32 indexes[4]={mock_page[MXP_H_TX_HEAD/4],mock_page[MXP_H_RX_TAIL/4],
                    mock_page[MXP_G_TX_HEAD/4],mock_page[MXP_G_RX_TAIL/4]};
    f.file.f_flags=0; assert(!pthread_create(&thread,NULL,write_thread,&writer));
    for(unsigned int i=0;i<1000 && !atomic_load(&mock_waiting);i++) usleep(1000);
    assert(atomic_load(&mock_waiting));
    mock_cancel_probe=cancellation_io_unlocked; mock_cancel_cookie=dev(&f);
    assert(mxp_ioctl(&f.file,MXP_IOC_QUIESCE,0)==0);
    assert(!pthread_join(thread,NULL) && writer.result==-EPIPE);
    assert(dev(&f)->stopping && dev(&f)->rx_count==0 && !dev(&f)->worker.scheduled);
    assert(mock_page[MXP_G_STATE/4]==MXP_STATE_QUIESCING);
    assert(mock_page[MXP_H_TX_HEAD/4]==indexes[0] && mock_page[MXP_H_RX_TAIL/4]==indexes[1]);
    assert(mock_page[MXP_G_TX_HEAD/4]==indexes[2] && mock_page[MXP_G_RX_TAIL/4]==indexes[3]);
    unsigned int reads=mock_reads,writes=mock_writes;
    mock_unmapped=true; /* stronger than count-only: abort on EVERY page access */
    assert(mxp_ioctl(&f.file,MXP_IOC_QUIESCE,0)==0); /* idempotent */
    assert(mxp_poll(&f.file,NULL)==(EPOLLERR|EPOLLHUP));
    assert(mxp_read(&f.file,(char *)packet,sizeof(packet),NULL)==-EPIPE);
    assert(mxp_write(&f.file,(char *)packet,37,NULL)==-EPIPE);
    tick(&f); /* even an artificially stale callback cannot access MMIO */
    assert(mxp_ioctl(&f.file,MXP_IOC_GET_INFO,(unsigned long)&after)==0);
    assert(after.local_state==MXP_STATE_QUIESCING && after.ready==(MXP_READY_ERROR|MXP_READY_HUP));
    assert(after.flags==MXP_INFO_RAW_TIME_VALID && after.raw_time==UINT64_C(0x123456789abc));
    assert(!memcmp(after.firmware_id,before.firmware_id,sizeof(after.firmware_id)));
    struct file another={.private_data=&dev(&f)->misc};
    assert(mxp_open(NULL,&another)==-EPIPE); /* no reattach through open */
    mxp_remove(&f.device); /* fd survives remove; no repeated generation write */
    assert(mxp_ioctl(&f.file,MXP_IOC_QUIESCE,0)==0);
    assert(mxp_ioctl(&f.file,MXP_IOC_GET_INFO,(unsigned long)&after)==0);
    assert(mxp_read(&f.file,(char *)packet,sizeof(packet),NULL)==-ENODEV);
    assert(mock_reads==reads && mock_writes==writes);
    mxp_release(NULL,&f.file); mock_unmapped=false;
    mock_cancel_probe=NULL; mock_cancel_cookie=NULL;
}

static void test_quiesce_before_attach_and_revoked_generation(void)
{
    struct fixture f; struct mxp_info info;
    probe(&f); mock_rng=false; tick(&f);
    assert(mxp_ioctl(&f.file,MXP_IOC_QUIESCE,0)==0);
    assert(!dev(&f)->attached && mock_reads==0 && mock_writes==0);
    mock_rng=true; mock_unmapped=true; tick(&f);
    assert(mxp_ioctl(&f.file,MXP_IOC_GET_INFO,(unsigned long)&info)==0);
    assert(info.local_state==MXP_STATE_QUIESCING);
    assert(mxp_ioctl(&f.file,MXP_IOC_QUIESCE,0)==0);
    cleanup(&f); assert(mock_reads==0 && mock_writes==0); mock_unmapped=false;

    up(&f);
    unsigned int writes=mock_writes;
    mock_page[MXP_M_FW_FAULT/4]=MXP_FAULT_FIRMWARE;
    assert(mxp_ioctl(&f.file,MXP_IOC_QUIESCE,0)==0);
    assert(mock_writes==writes); /* revoked generation: no QUIESCING publication */
    unsigned int reads=mock_reads; mock_unmapped=true;
    assert(mxp_ioctl(&f.file,MXP_IOC_GET_INFO,(unsigned long)&info)==0);
    assert(info.local_state==MXP_STATE_FAULT && info.fault_reason==MXP_FAULT_FIRMWARE);
    assert(mxp_ioctl(&f.file,MXP_IOC_QUIESCE,0)==0);
    cleanup(&f); assert(mock_reads==reads && mock_writes==writes); mock_unmapped=false;
}

static void test_quiesce_blocked_reader(void)
{
    struct fixture f; struct writer reader={&f,0}; pthread_t thread;
    up(&f); f.file.f_flags=0;
    assert(!pthread_create(&thread,NULL,read_thread,&reader));
    for(unsigned int i=0;i<1000 && !atomic_load(&mock_waiting);i++) usleep(1000);
    assert(atomic_load(&mock_waiting));
    assert(mxp_ioctl(&f.file,MXP_IOC_QUIESCE,0)==0);
    unsigned int reads=mock_reads,writes=mock_writes; mock_unmapped=true;
    assert(!pthread_join(thread,NULL) && reader.result==-EPIPE);
    assert(mxp_poll(&f.file,NULL)==(EPOLLERR|EPOLLHUP));
    cleanup(&f); assert(mock_reads==reads && mock_writes==writes); mock_unmapped=false;
}

struct stop_call { struct fixture *f; atomic_bool done; long result; bool remove; };
static pthread_mutex_t cancel_gate_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cancel_gate_cond=PTHREAD_COND_INITIALIZER;
static bool cancel_gate_release;
static atomic_bool cancel_gate_entered;

static void held_cancellation(void *cookie)
{
    cancellation_io_unlocked(cookie);
    pthread_mutex_lock(&cancel_gate_lock);
    atomic_store(&cancel_gate_entered,true);
    while(!cancel_gate_release) pthread_cond_wait(&cancel_gate_cond,&cancel_gate_lock);
    pthread_mutex_unlock(&cancel_gate_lock);
}
static void *stop_thread(void *cookie)
{
    struct stop_call *call=cookie;
    if(call->remove) { mxp_remove(&call->f->device); call->result=0; }
    else call->result=mxp_ioctl(&call->f->file,MXP_IOC_QUIESCE,0);
    atomic_store(&call->done,true); return NULL;
}
static void test_quiesce_cancel_serializes_idempotent_stop_and_remove(void)
{
    for(unsigned int removal=0;removal<2;removal++) {
        struct fixture f; pthread_t first,second;
        struct stop_call a={.f=&f,.done=false},b={.f=&f,.done=false,.remove=removal!=0};
        up(&f); atomic_store(&cancel_gate_entered,false); cancel_gate_release=false;
        mock_cancel_probe=held_cancellation; mock_cancel_cookie=dev(&f);
        assert(!pthread_create(&first,NULL,stop_thread,&a));
        for(unsigned int i=0;i<1000 && !atomic_load(&cancel_gate_entered);i++) usleep(1000);
        assert(atomic_load(&cancel_gate_entered));
        unsigned int reads=mock_reads,writes=mock_writes;
        mock_unmapped=true; /* first call has finished all legitimate MMIO */
        assert(!pthread_create(&second,NULL,stop_thread,&b));
        usleep(20000);
        assert(!atomic_load(&a.done) && !atomic_load(&b.done));
        pthread_mutex_lock(&cancel_gate_lock); cancel_gate_release=true;
        pthread_cond_broadcast(&cancel_gate_cond); pthread_mutex_unlock(&cancel_gate_lock);
        assert(!pthread_join(first,NULL) && !pthread_join(second,NULL));
        assert(a.result==0 && b.result==0);
        assert(mock_reads==reads && mock_writes==writes);
        mock_cancel_probe=NULL; mock_cancel_cookie=NULL;
        if(removal) mxp_release(NULL,&f.file);
        else cleanup(&f);
        mock_unmapped=false;
    }
}
/* Synchronization helpers for demand-only concurrent frontend tests. */
#define CHECK(c) assert(c)
struct demand_blocker { struct fixture *f; ssize_t result; bool read; };
static void *demand_blocked_call(void *cookie)
{
    struct demand_blocker *b=cookie; char packet[1500]={0};
    b->result=b->read ? mxp_read(&b->f->file,packet,1500,NULL) :
        mxp_write(&b->f->file,packet,1500,NULL);
    return NULL;
}
static void demand_wait_for_block(void)
{
    for(unsigned i=0;i<1000 && !atomic_load(&mock_waiting);i++) usleep(1000);
    CHECK(atomic_load(&mock_waiting));
}
static void demand_wait_atomic(atomic_int *flag)
{
    for(unsigned i=0;i<1000 && !atomic_load(flag);i++) usleep(1000);
    CHECK(atomic_load(flag));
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
		CHECK((mxp_poll(&f.file, NULL) & (EPOLLIN | EPOLLOUT)) == EPOLLOUT);
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == -EAGAIN);
	CHECK(frontend_recvs == calls && mock_schedules == schedules);
	CHECK(mxp_send(&f.host, packet, 37) == MXP_OK);
	CHECK(mxp_send(&f.host, packet, 41) == MXP_OK);
	CHECK(mxp_send(&f.host, packet, 17) == MXP_OK);
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == 37);
	CHECK(!memcmp(out, packet, 37) && !dev(&f)->rx_count);
	CHECK(frontend_recvs == ++calls);
	/* Only the preexisting post-delivery worker kick; no demand scheduling. */
	CHECK(mock_schedules == schedules + 1 && mock_last_delay == 0);
	schedules = mock_schedules;
	CHECK(mxp_poll(&f.file, NULL) & EPOLLIN);
	CHECK(frontend_recvs == ++calls && dev(&f)->rx_count == 1);
	u32 tail = mock_page[MXP_G_RX_TAIL / 4];
	for (unsigned i = 0; i < 32; i++) CHECK(mxp_poll(&f.file, NULL) & EPOLLIN);
	CHECK(frontend_recvs == calls && mock_page[MXP_G_RX_TAIL / 4] == tail);
	CHECK(mock_schedules == schedules); /* no spin/drain/governor on repeated poll */
	CHECK(mxp_write(&f.file, (char *)packet, 1500, NULL) == 1500);
	CHECK(mxp_write(&f.file, (char *)packet, 1500, NULL) == -EAGAIN);
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == 41);
	CHECK(frontend_recvs == calls); /* already-local front, even with full TX */
	CHECK(mxp_read(&f.file, (char *)out, 16, NULL) == -EMSGSIZE);
	CHECK(frontend_recvs == ++calls && dev(&f)->rx_count == 1);
	tail = mock_page[MXP_G_RX_TAIL / 4]; mock_copy_fail = true;
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == -EFAULT);
	mock_copy_fail = false;
	CHECK(dev(&f)->rx_count == 1 && frontend_recvs == calls);
	CHECK(mock_page[MXP_G_RX_TAIL / 4] == tail);
	memset(out, 0, sizeof(out)); mock_copy_prefix = 13;
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == -EFAULT);
	mock_copy_prefix = 0;
	CHECK(!memcmp(out, packet, 13) && !out[13]); /* true partial usercopy */
	CHECK(dev(&f)->rx_count == 1 && frontend_recvs == calls);
	CHECK(mock_page[MXP_G_RX_TAIL / 4] == tail);
	struct mxp_status before, after;
	mxp_get_status(&dev(&f)->core, &before);
	mxp_release(NULL, &f.file); f.file.private_data = &dev(&f)->misc;
	CHECK(mxp_open(NULL, &f.file) == 0);
	mxp_get_status(&dev(&f)->core, &after);
	CHECK(!memcmp(&before, &after, sizeof(before)) && dev(&f)->rx_count == 1);
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == 17);
	CHECK(!memcmp(out, packet, 17) && frontend_recvs == calls);
	/* Blocking read at entry also receives immediately, not via wait/worker. */
	CHECK(mxp_send(&f.host, packet, 19) == MXP_OK); f.file.f_flags = 0;
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == 19);
	CHECK(frontend_recvs == ++calls && !atomic_load(&mock_waiting));
	cleanup(&f);
}
static void test_demand_bounds_worker_policy(void)
{
	struct fixture f; u8 packet[1] = {0x65}, out[1500];
	up(&f);
	for (unsigned i = 0; i < MXP_RX_SLOTS + 1; i++)
		CHECK(mxp_send(&f.host, packet, 1) == MXP_OK);
	unsigned calls = frontend_recvs, schedules = mock_schedules;
	CHECK(mxp_poll(&f.file, NULL) & EPOLLIN);
	CHECK(frontend_recvs == calls + 1 && dev(&f)->rx_count == 1);
	CHECK(mock_schedules == schedules); /* one-call/one-record CPU work policy */
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == 1);
	/* The unchanged autonomous worker fills, but never exceeds, eight slots. */
	calls = frontend_recvs; tick(&f);
	CHECK(frontend_recvs == calls + MXP_RX_SLOTS);
	CHECK(dev(&f)->rx_count == MXP_RX_SLOTS);
	CHECK(mock_last_delay == msecs_to_jiffies(MXP_POLL_MS));
	CHECK(mxp_send(&f.host, packet, 1) == MXP_OK);
	calls = frontend_recvs; u32 tail = mock_page[MXP_G_RX_TAIL / 4];
	schedules = mock_schedules;
	for (unsigned i = 0; i < 32; i++) CHECK(mxp_poll(&f.file, NULL) & EPOLLIN);
	mock_copy_fail = true;
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == -EFAULT);
	mock_copy_fail = false;
	CHECK(frontend_recvs == calls && mock_schedules == schedules);
	CHECK(dev(&f)->rx_count == MXP_RX_SLOTS && mock_page[MXP_G_RX_TAIL / 4] == tail);
	for (unsigned i = 0; i < MXP_RX_SLOTS; i++) {
		CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == 1);
		CHECK(frontend_recvs == calls); /* even the final queued read does not refill */
	}
	CHECK(mock_page[MXP_G_RX_TAIL / 4] == tail);
	CHECK(mxp_poll(&f.file, NULL) & EPOLLIN);
	CHECK(frontend_recvs == calls + 1 && dev(&f)->rx_count == 1);
	cleanup(&f);
}
static unsigned unstable_peer_reads;
static u32 unstable_peer_snapshot(u32 offset, u32 value)
{
	if (offset == MXP_H_STATE && ++unstable_peer_reads == 2)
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
	up(&f); CHECK(mxp_send(&f.host, packet, sizeof(packet)) == MXP_OK);
	mutex_lock(&dev(&f)->io_lock);
	CHECK(mxp_service(&dev(&f)->core) == MXP_OK);
	mutex_unlock(&dev(&f)->io_lock);
	CHECK(dev(&f)->core.rx_used && dev(&f)->up); /* deliberately cached hint */
	unsigned calls = frontend_recvs; u32 tail = mock_page[MXP_G_RX_TAIL / 4];
	arm_unstable_snapshot(); CHECK(mxp_poll(&f.file, NULL) == 0);
	arm_unstable_snapshot();
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == -EAGAIN);
	CHECK(frontend_recvs == calls && !dev(&f)->rx_count);
	CHECK(mock_page[MXP_G_RX_TAIL / 4] == tail);
	/* The hint was successful, but recv's own fresh service now gets AGAIN. */
	mock_read_value = NULL; before_frontend_recv = arm_unstable_snapshot;
	CHECK(mxp_poll(&f.file, NULL) == 0);
	CHECK(frontend_recvs == ++calls && !dev(&f)->rx_count);
	CHECK(mock_page[MXP_G_RX_TAIL / 4] == tail);
	mock_read_value = NULL; CHECK(mxp_poll(&f.file, NULL) & EPOLLIN);
	CHECK(frontend_recvs == ++calls && dev(&f)->rx_count == 1);
	/* Do not deliver an already-local packet from stale AGAIN status either. */
	arm_unstable_snapshot(); CHECK(mxp_poll(&f.file, NULL) == 0);
	mock_read_value = NULL; mock_after_copy = arm_unstable_snapshot;
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == -EAGAIN);
	CHECK(dev(&f)->rx_count == 1 && frontend_recvs == calls);
	mock_read_value = NULL;
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == sizeof(packet));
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
	if (offset == MXP_H2G_BASE + MXP_HEADER_BYTES) {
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
		up(&f); CHECK(mxp_send(&f.host, packet, sizeof(packet)) == MXP_OK);
		demand_revoke_kind = kind;
		if (during) mock_read_value = revoke_during_record;
		else before_frontend_recv = revoke_demand_generation;
		unsigned calls = frontend_recvs, writes = mock_writes;
		u32 tail = mock_page[MXP_G_RX_TAIL / 4];
		if (poll) CHECK(mxp_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
		else CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == -EIO);
		CHECK(frontend_recvs == calls + 1 && !dev(&f)->rx_count);
		CHECK(mock_writes == writes && mock_page[MXP_G_RX_TAIL / 4] == tail);
		CHECK(mxp_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
		CHECK(info.fault_reason == (kind ? MXP_FAULT_FIRMWARE : MXP_FAULT_METADATA));
		CHECK(mxp_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
		CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == -EIO);
		CHECK(frontend_recvs == calls + 1); cleanup(&f);
		CHECK(mock_writes == writes);
	}
}
static void test_demand_corruption_no_credit(void)
{
	/* CRC/payload, invalid header and nonzero rounded padding are core-owned. */
	for (unsigned kind = 0; kind < 3; kind++) {
		struct fixture f; u8 packet[37] = {0}, out[1500]; struct mxp_info info;
		up(&f); CHECK(mxp_send(&f.host, packet, sizeof(packet)) == MXP_OK);
		unsigned offset = kind == 0 ? MXP_HEADER_BYTES : kind == 1 ? MXP_R_MAGIC : MXP_HEADER_BYTES + 37;
		mock_page[(MXP_H2G_BASE + offset) / 4] ^= 1U << ((offset & 3) * 8);
		if (kind == 2) /* valid CRC cannot authorize nonzero padding */
			mock_page[(MXP_H2G_BASE + MXP_R_CRC) / 4] =
				mxp_record_crc((const u8 *)mock_page + MXP_H2G_BASE, mxp_record_bytes(37));
		u32 tail = mock_page[MXP_G_RX_TAIL / 4];
		CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == -EIO);
		CHECK(!dev(&f)->rx_count && mock_page[MXP_G_RX_TAIL / 4] == tail);
		CHECK(mxp_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
		CHECK(mxp_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
		CHECK(info.fault_reason == (kind == 0 ? MXP_FAULT_CRC : MXP_FAULT_HEADER));
		CHECK(!info.rx_packets); cleanup(&f);
	}
}
static struct fixture *credit_fixture;
static bool credit_observed;
static void check_copy_before_credit(u32 offset, u32 value)
{
	if (offset != MXP_G_RX_TAIL) return;
	struct mxp_device *p = dev(credit_fixture);
	CHECK(!p->rx_count && value == mxp_record_bytes(37));
	for (unsigned i = 0; i < 37; i++) CHECK(p->rx[p->rx_head].data[i] == 0xa5);
	credit_observed = true;
}
static unsigned writes_after_demand_copy;
static void revoke_after_demand_copy(void)
{
	writes_after_demand_copy = mock_writes;
	revoke_demand_generation();
}
static void test_demand_copy_credit_and_postcopy_validation(void)
{
	for (unsigned kind = 0; kind < 2; kind++) {
		struct fixture f; u8 packet[37], out[1500]; memset(packet, 0xa5, sizeof(packet));
		up(&f); CHECK(mxp_send(&f.host, packet, sizeof(packet)) == MXP_OK);
		credit_fixture = &f; credit_observed = false; mock_write_at = check_copy_before_credit;
		demand_revoke_kind = kind; mock_after_copy = revoke_after_demand_copy;
		CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == -EIO);
		CHECK(credit_observed && !dev(&f)->rx_count);
		CHECK(mock_writes == writes_after_demand_copy);
		mock_write_at = NULL; credit_fixture = NULL; cleanup(&f);
	}
}
static void test_demand_waitqueue_progress(void)
{
	struct fixture f; u8 packet[1500] = {0}, out[1500]; mxp_u32 len;
	struct demand_blocker writer = {.f = &f}, reader = {.f = &f, .read = true}; pthread_t t;
	up(&f); CHECK(mxp_write(&f.file, (char *)packet, sizeof(packet), NULL) == 1500);
	f.file.f_flags = 0; CHECK(!pthread_create(&t, NULL, demand_blocked_call, &writer)); demand_wait_for_block();
	CHECK(mxp_send(&f.host, packet, 37) == MXP_OK);
	CHECK(mxp_recv(&f.host, out, sizeof(out), &len) == MXP_OK && len == 1500);
	unsigned calls = frontend_recvs;
	CHECK(mxp_poll(&f.file, NULL) & EPOLLIN); /* fresh TX credit + one RX wakes writer */
	CHECK(!pthread_join(t, NULL) && writer.result == 1500);
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == 37);
	CHECK(frontend_recvs == calls + 1); cleanup(&f);
	up(&f); f.file.f_flags = 0;
	CHECK(!pthread_create(&t, NULL, demand_blocked_call, &reader)); demand_wait_for_block();
	CHECK(mxp_send(&f.host, packet, 37) == MXP_OK); calls = frontend_recvs;
	CHECK(mxp_poll(&f.file, NULL) & EPOLLIN); /* wake a reader already asleep */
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
		struct demand_blocker reader = {.f = &f, .read = true}; pthread_t t;
		up(&f); CHECK(mxp_send(&f.host, packet, sizeof(packet)) == MXP_OK);
		struct mxp_device *p = dev(&f);
		atomic_store(&demand_copy_entered, 0); atomic_store(&demand_copy_release, 0);
		mock_after_copy = hold_demand_user_copy;
		CHECK(!pthread_create(&t, NULL, demand_blocked_call, &reader)); demand_wait_atomic(&demand_copy_entered);
		CHECK(p->rx_count == 1); /* read_lock held, MMIO mutex MUST be free */
		if (removal) mxp_remove(&f.device);
		else CHECK(mxp_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
		mock_unmapped = true; /* forbid EVERY access after the completed local fence */
		unsigned reads = mock_reads, writes = mock_writes, calls = frontend_recvs;
		CHECK(mock_unmapped && !p->rx_count && !p->worker.scheduled);
		CHECK(mxp_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
		CHECK(mxp_ioctl(&f.file, MXP_IOC_GET_INFO, (unsigned long)&info) == 0);
		mxp_worker(&p->worker.work); /* stale callback also obeys fence */
		CHECK(mxp_ioctl(&f.file, MXP_IOC_QUIESCE, 0) == 0);
		atomic_store(&demand_copy_release, 1);
		CHECK(!pthread_join(t, NULL) && reader.result == (removal ? -ENODEV : -EPIPE));
		CHECK(mxp_read(&f.file, (char *)packet, sizeof(packet), NULL) == reader.result);
		CHECK(mxp_write(&f.file, (char *)packet, sizeof(packet), NULL) == reader.result);
		CHECK(mock_reads == reads && mock_writes == writes && frontend_recvs == calls);
		if (removal) CHECK(mxp_release(NULL, &f.file) == 0);
		else cleanup(&f);
	}
}

static void test_demand_peer_terminal(void)
{
	for (unsigned fault = 0; fault < 2; fault++) {
		struct fixture f; u8 packet[37] = {0}, out[1500];
		up(&f); CHECK(mxp_send(&f.host, packet, sizeof(packet)) == MXP_OK);
		if (fault) {
			mock_page[MXP_H_FAULT / 4] = MXP_FAULT_CRC;
			mock_page[MXP_H_STATE / 4] = MXP_STATE_FAULT;
		} else CHECK(mxp_shutdown(&f.host) == MXP_OK);
		unsigned calls = frontend_recvs; u32 tail = mock_page[MXP_G_RX_TAIL / 4];
		CHECK(mxp_poll(&f.file, NULL) == (EPOLLERR | EPOLLHUP));
		CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == (fault ? -EIO : -EPIPE));
		CHECK(frontend_recvs == calls && !dev(&f)->rx_count);
		CHECK(mock_page[MXP_G_RX_TAIL / 4] == tail); cleanup(&f);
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
	up(&f); CHECK(mxp_write(&f.file, (char *)packet, sizeof(packet), NULL) == 1500);
	CHECK(mxp_send(&f.host, packet, 37) == MXP_OK);
	poll_wait(&f.file, &dev(&f)->wait, &observer);
	unsigned calls = frontend_recvs, schedules = mock_schedules, writes = mock_writes;
	u32 tail = mock_page[MXP_G_RX_TAIL / 4];
	u32 progress = dev(&f)->progress;
	mutex_lock(&dev(&f)->io_lock);
	CHECK(mxp_service(&dev(&f)->core) == MXP_OK); /* seed a stale positive hint */
	mutex_unlock(&dev(&f)->io_lock);
	for (unsigned cycle = 0; cycle < 32; cycle++) {
		arm_unstable_snapshot(); /* AGAIN in the initial frontend service */
		CHECK(mxp_poll(&f.file, &waiter) == 0);
		CHECK(frontend_recvs == calls && !atomic_load(&waiter.wakes));
		CHECK(mock_poll_schedule_timeout(&waiter));
		CHECK(dev(&f)->progress == progress);
	}
	mock_read_value = NULL;
	before_frontend_recv = repeat_again_before_recv;
	for (unsigned cycle = 0; cycle < 32; cycle++) {
		unsigned evaluations = 0;
		/* Bounded do_poll-style model: triggered + no readiness skips sleep.
		 * Each external cycle must stop after ONE evaluation, not self-repoll.
		 */
		do {
			CHECK(mxp_poll(&f.file, &waiter) == 0);
			CHECK(frontend_recv_result == MXP_AGAIN);
			evaluations++;
			if (mock_poll_schedule_timeout(&waiter)) break;
		} while (evaluations < 32);
		CHECK(evaluations == 1 && waiter.queue == &dev(&f)->wait);
		CHECK(!atomic_load(&waiter.wakes) && !atomic_load(&observer.wakes));
		CHECK(!atomic_load(&observer.triggered));
		CHECK(frontend_recvs == calls + cycle + 1 && !dev(&f)->rx_count);
		CHECK(mock_writes == writes && mock_page[MXP_G_RX_TAIL / 4] == tail);
		CHECK(dev(&f)->progress == progress);
	}
	CHECK(waiter.sleeps == 64 && !waiter.repolls && mock_schedules == schedules);
	/* Even under continuing instability the existing worker supplies ONE
	 * periodic wake, not a demand-generated wake chain on every immediate poll.
	 */
	calls = frontend_recvs; tick(&f);
	CHECK(frontend_recvs == calls + 1 && frontend_recv_result == MXP_AGAIN);
	CHECK(atomic_load(&waiter.wakes) == 1 && atomic_load(&observer.wakes) == 1);
	CHECK(!mock_poll_schedule_timeout(&waiter) && !mock_poll_schedule_timeout(&observer));
	CHECK(mock_schedules == schedules + 1 && mock_last_delay == msecs_to_jiffies(MXP_POLL_MS));
	CHECK(dev(&f)->progress == ++progress);
	calls = frontend_recvs;
	CHECK(mxp_poll(&f.file, &waiter) == 0);
	CHECK(frontend_recvs == calls + 1 && mock_poll_schedule_timeout(&waiter));
	CHECK(atomic_load(&waiter.wakes) == 1 && atomic_load(&observer.wakes) == 1);
	CHECK(waiter.repolls == 1 && mock_schedules == schedules + 1);
	CHECK(dev(&f)->progress == progress);
	/* Committed receive DOES notify both the caller and other waiters. Ready
	 * poll returns to its caller; the trigger is not an unready retry chain.
	 */
	before_frontend_recv = NULL; mock_read_value = NULL;
	CHECK(mxp_poll(&f.file, &waiter) & EPOLLIN);
	CHECK(dev(&f)->rx_count == 1 && frontend_recvs == calls + 2);
	CHECK(atomic_load(&waiter.wakes) == 2 && atomic_load(&observer.wakes) == 2);
	CHECK(atomic_load(&waiter.triggered) && atomic_load(&observer.triggered));
	CHECK(dev(&f)->progress == progress + 1);
	CHECK(mxp_poll(&f.file, &waiter) & EPOLLIN);
	CHECK(atomic_load(&waiter.wakes) == 2 && frontend_recvs == calls + 2);
	mock_poll_unregister(&waiter); mock_poll_unregister(&observer);
	CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == 37);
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
		struct demand_blocker writer = {.f = &f}; pthread_t thread; poll_table waiter = {0};
		up(&f); CHECK(mxp_write(&f.file, (char *)packet, sizeof(packet), NULL) == 1500);
		CHECK(mxp_write(&f.file, (char *)packet, 224, NULL) == 224); /* zero minimum-packet credits */
		CHECK(!dev(&f)->core.tx_free);
		f.file.f_flags = 0;
		CHECK(!pthread_create(&thread, NULL, demand_blocked_call, &writer)); demand_wait_for_block();
		CHECK(mxp_recv(&f.host, out, sizeof(out), &length) == MXP_OK && length == 1500);
		if (pending_rx) CHECK(mxp_send(&f.host, packet, 37) == MXP_OK);
		unsigned calls = frontend_recvs, schedules = mock_schedules;
		u32 progress = dev(&f)->progress;
		if (pending_rx) before_frontend_recv = arm_unstable_snapshot;
		__poll_t mask = mxp_poll(&f.file, &waiter);
		CHECK(pending_rx ? mask == 0 : (mask & EPOLLOUT) != 0);
		CHECK(frontend_recvs == calls + pending_rx && !dev(&f)->rx_count);
		CHECK(dev(&f)->core.tx_free == mxp_record_bytes(1500)); /* actual returned credit */
		CHECK(waiter.queue == &dev(&f)->wait && !atomic_load(&waiter.wakes));
		CHECK(!atomic_load(&waiter.triggered) && mock_schedules == schedules);
		CHECK(atomic_load(&mock_waiting) == 1); /* no invented writer progress */
		if (pending_rx) CHECK(mock_poll_schedule_timeout(&waiter));
		CHECK(dev(&f)->progress == progress);
		mock_read_value = NULL; tick(&f);
		CHECK(!pthread_join(thread, NULL) && writer.result == 1500);
		CHECK(!dev(&f)->core.tx_free); /* writer used all returned credit */
		CHECK(atomic_load(&waiter.wakes) == 1 && !mock_poll_schedule_timeout(&waiter));
		CHECK(mock_schedules == schedules + 1 && mock_last_delay == msecs_to_jiffies(MXP_POLL_MS));
		CHECK(dev(&f)->progress == progress + 1);
		mask = mxp_poll(&f.file, &waiter);
		CHECK(pending_rx ? (mask & EPOLLIN) != 0 : mask == 0);
		CHECK(atomic_load(&waiter.wakes) == 1); /* no synthetic follow-up wake */
		if (!pending_rx) CHECK(mock_poll_schedule_timeout(&waiter));
		mock_poll_unregister(&waiter);
		if (pending_rx) CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == 37);
		cleanup(&f);
	}
	puts("registered poll: real TX credits survive recv AGAIN/TX-only service; periodic work wakes blocked writer and poll PASS");
}
static struct fixture *poll_terminal_fixture;
static unsigned poll_terminal_event;
static void terminal_before_recv(void)
{
	if (poll_terminal_event == 0) mock_page[MXP_M_FW_FAULT / 4] = MXP_FAULT_FIRMWARE;
	else if (poll_terminal_event == 2) CHECK(mxp_shutdown(&poll_terminal_fixture->host) == MXP_OK);
	else {
		CHECK(poll_terminal_event == 3);
		mock_page[MXP_H_FAULT / 4] = MXP_FAULT_CRC;
		mock_page[MXP_H_STATE / 4] = MXP_STATE_FAULT;
	}
}
static void test_registered_poll_terminal_and_not_up(void)
{
	for (unsigned event = 0; event < 4; event++) {
		struct fixture f; u8 packet[37] = {0}, out[1500]; poll_table waiter = {0};
		up(&f); CHECK(mxp_send(&f.host, packet, sizeof(packet)) == MXP_OK);
		poll_terminal_fixture = &f; poll_terminal_event = event;
		if (event == 1) mock_page[(MXP_H2G_BASE + MXP_HEADER_BYTES) / 4] ^= 1;
		else before_frontend_recv = terminal_before_recv;
		unsigned calls = frontend_recvs; u32 tail = mock_page[MXP_G_RX_TAIL / 4];
		u32 progress = dev(&f)->progress;
		CHECK(mxp_poll(&f.file, &waiter) == (EPOLLERR | EPOLLHUP));
		CHECK(frontend_recvs == calls + 1 && !dev(&f)->rx_count);
		CHECK(frontend_recv_result == (event == 2 ? MXP_NOT_UP : MXP_FAULTED));
		CHECK(mock_page[MXP_G_RX_TAIL / 4] == tail);
		CHECK(atomic_load(&waiter.wakes) && atomic_load(&waiter.triggered));
		/* Terminal fail/refresh supplies the event, NOT synthetic RX progress. */
		CHECK(dev(&f)->progress == progress);
		unsigned wakes = atomic_load(&waiter.wakes), reads = mock_reads, writes = mock_writes;
		CHECK(mxp_poll(&f.file, &waiter) == (EPOLLERR | EPOLLHUP));
		CHECK(mxp_read(&f.file, (char *)out, sizeof(out), NULL) == (event == 2 ? -EPIPE : -EIO));
		CHECK(atomic_load(&waiter.wakes) == wakes && frontend_recvs == calls + 1);
		CHECK(mock_reads == reads && mock_writes == writes);
		mock_poll_unregister(&waiter); poll_terminal_fixture = NULL; cleanup(&f);
	}
	/* Nonterminal negotiation NOT_UP cannot pass the demand healthy-UP gate. */
	struct fixture f; poll_table waiter = {0}; probe(&f);
	unsigned calls = frontend_recvs;
	CHECK(mxp_poll(&f.file, &waiter) == 0);
	CHECK(frontend_recvs == calls && !atomic_load(&waiter.wakes));
	CHECK(mock_poll_schedule_timeout(&waiter));
	CHECK(dev(&f)->worker.scheduled); /* normal worker remains the future service */
	mock_poll_unregister(&waiter); cleanup(&f);
	puts("registered poll: CRC/revocation/peer-fault and recv NOT_UP terminal wakes preserved; negotiating NOT_UP has no demand self-wake PASS");
}

int main(void)
{
    test_demand_read_poll_retention();
    test_registered_poll_again_bounded(); test_registered_poll_real_credit_retry();
    test_registered_poll_terminal_and_not_up();
    test_demand_bounds_worker_policy();
    test_demand_peer_terminal(); test_demand_again_is_not_hint(); test_demand_generation_revalidation();
    test_demand_corruption_no_credit(); test_demand_copy_credit_and_postcopy_validation();
    test_demand_waitqueue_progress(); test_demand_stalled_copy_shutdown();
    puts("guest demand RX: no-worker read/poll, single fetch/full FIFO, AGAIN, revocation/CRC, retention/reopen, waiters and stalled-copy fences PASS");
    test_bootstrap_and_rng(); test_packet_api(); test_blocked_writer_progress();
    test_bounded_rx(); test_blocked_remove(); test_fault_and_remove();
    test_firmware_revocation();
    test_quiesce_busy_writer();
    test_quiesce_before_attach_and_revoked_generation();
    test_quiesce_blocked_reader();
    test_quiesce_cancel_serializes_idempotent_stop_and_remove();
    puts("actual guest frontend mock tests: PASS"); return 0;
}
