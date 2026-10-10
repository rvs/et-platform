/* SPDX-License-Identifier: GPL-2.0-only */
/* Compile the real built-in frontend with mocked kernel/MMIO, real shared core. */
#include "kernel-shim.h"
#include <assert.h>
#include <time.h>
#include <unistd.h>
#include "et_mx_packet_driver.c"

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
int main(void)
{
    test_bootstrap_and_rng(); test_packet_api(); test_blocked_writer_progress();
    test_bounded_rx(); test_blocked_remove(); test_fault_and_remove();
    test_firmware_revocation();
    test_quiesce_busy_writer();
    test_quiesce_before_attach_and_revoked_generation();
    test_quiesce_blocked_reader();
    test_quiesce_cancel_serializes_idempotent_stop_and_remove();
    puts("actual guest frontend mock tests: PASS"); return 0;
}
