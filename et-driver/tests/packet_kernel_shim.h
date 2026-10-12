/* SPDX-License-Identifier: GPL-2.0-only */
/* Userspace mock kernel for testing the ACTUAL frontend source, not hardware. */
#ifndef ET_PACKET_KERNEL_SHIM_H
#define ET_PACKET_KERNEL_SHIM_H
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <stddef.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/types.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/epoll.h>
#include <sched.h>
#include <assert.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef unsigned int __poll_t;
#define __iomem
#define __user
#define GFP_KERNEL 0
#define CAP_SYS_ADMIN 1
#define MISC_DYNAMIC_MINOR 255
#define IORESOURCE_MEM 1
#define THIS_MODULE NULL
#define ERESTARTSYS 512
#define container_of(ptr,type,member) ((type *)((char *)(ptr)-offsetof(type,member)))
#define ALIGN(value,boundary) (((value)+(boundary)-1)&~((boundary)-1))
#define READ_ONCE(x) (*(volatile __typeof__(x) *)&(x))
#define WARN_ON_ONCE(x) (x)
#define mb() atomic_thread_fence(memory_order_seq_cst)
#define smp_load_acquire(p) __atomic_load_n((p),__ATOMIC_ACQUIRE)
#define smp_store_release(p,v) __atomic_store_n((p),(v),__ATOMIC_RELEASE)
#define ERR_PTR(x) ((void *)(intptr_t)(x))
#define IS_ERR(x) ((uintptr_t)(x) >= (uintptr_t)-4095)
#define PTR_ERR(x) ((intptr_t)(x))
#define MODULE_DEVICE_TABLE(a,b)
#define MODULE_LICENSE(a)
#define MODULE_DESCRIPTION(a)
#define builtin_platform_driver(x) static void *mock_driver_ref __attribute__((unused)) = &(x)
struct mutex { pthread_mutex_t value; };
static struct mutex *mock_copy_mutex;
static _Thread_local bool mock_copy_mmio_locked;
static inline void mutex_init(struct mutex *m) { pthread_mutex_init(&m->value, NULL); }
static inline void mutex_lock(struct mutex *m) {
    pthread_mutex_lock(&m->value);
    if (m == mock_copy_mutex) mock_copy_mmio_locked=true;
}
static inline int mutex_lock_interruptible(struct mutex *m) { mutex_lock(m); return 0; }
static inline void mutex_unlock(struct mutex *m) {
    if (m == mock_copy_mutex) mock_copy_mmio_locked=false;
    pthread_mutex_unlock(&m->value);
}
/* Registered poll waiter: wake sets triggered like Linux pollwake. No actual
 * kernel scheduler/epoll execution is emulated; tests model skip-sleep/repoll.
 */
struct mock_wait_queue;
typedef struct mock_poll_table {
    struct mock_wait_queue *queue;
    struct mock_poll_table *next;
    atomic_bool triggered;
    atomic_uint wakes;
    unsigned sleeps, repolls;
} poll_table;
typedef struct mock_wait_queue {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    poll_table *pollers;
} wait_queue_head_t;
static atomic_int mock_waiting;
static bool mock_interrupt;
static inline void init_waitqueue_head(wait_queue_head_t *q) {
    pthread_mutex_init(&q->lock,NULL); pthread_cond_init(&q->cond,NULL);
    q->pollers=NULL;
}
static inline void wake_up_interruptible(wait_queue_head_t *q) {
    pthread_mutex_lock(&q->lock);
    for (poll_table *p=q->pollers; p; p=p->next) {
        atomic_store(&p->triggered,true); atomic_fetch_add(&p->wakes,1);
    }
    pthread_cond_broadcast(&q->cond); pthread_mutex_unlock(&q->lock);
}
#define wait_event_interruptible(q, condition) ({ int error=0; \
    pthread_mutex_lock(&(q).lock); atomic_fetch_add(&mock_waiting,1); \
    while (!(condition)) { if (mock_interrupt) { error=-ERESTARTSYS; break; } \
        pthread_cond_wait(&(q).cond,&(q).lock); } \
    atomic_fetch_sub(&mock_waiting,1); pthread_mutex_unlock(&(q).lock); error; })
struct kref { int count; };
static unsigned int mock_frees;
static inline void kref_init(struct kref *r) { r->count=1; }
static inline void kref_get(struct kref *r) { r->count++; }
static inline void kref_put(struct kref *r, void (*free_fn)(struct kref *)) { if (!--r->count) free_fn(r); }
static inline void *kzalloc(size_t size, int flags) { (void)flags; return calloc(1,size); }
static inline void kfree(void *p) { mock_frees++; free(p); }
struct work_struct { void (*fn)(struct work_struct *); };
struct delayed_work { struct work_struct work; bool scheduled; atomic_int running; };
#define INIT_DELAYED_WORK(w,f) ((w)->work.fn=(f), (w)->scheduled=false, atomic_init(&(w)->running,0))
#define to_delayed_work(w) container_of(w,struct delayed_work,work)
static unsigned int mock_cancels;
static unsigned int mock_schedules;
static unsigned long mock_last_delay;
static void *system_wq;
static inline unsigned long msecs_to_jiffies(unsigned int ms) { return ms; }
static inline int schedule_delayed_work(struct delayed_work *w, unsigned long delay) { mock_schedules++; mock_last_delay=delay; w->scheduled=true; return 1; }
static inline int mod_delayed_work(void *queue, struct delayed_work *w, unsigned long delay) { (void)queue; return schedule_delayed_work(w,delay); }
static void (*mock_cancel_hook)(struct delayed_work *);
static inline void cancel_delayed_work_sync(struct delayed_work *w) {
    w->scheduled=false; mock_cancels++;
    if (mock_cancel_hook) mock_cancel_hook(w);
    unsigned spins=0;
    while (atomic_load(&w->running)) { assert(++spins < 10000000); sched_yield(); }
}
struct inode { int unused; };
#define FMODE_READ 0x1
#define FMODE_WRITE 0x2
#define FMODE_LSEEK 0x4
#define FMODE_PREAD 0x8
#define FMODE_PWRITE 0x10
struct file { void *private_data; unsigned int f_flags, f_mode; };

struct file_operations {
    void *owner;
    int (*open)(struct inode *,struct file *);
    int (*release)(struct inode *,struct file *);
    ssize_t (*read)(struct file *,char *,size_t,loff_t *);
    ssize_t (*write)(struct file *,const char *,size_t,loff_t *);
    __poll_t (*poll)(struct file *,poll_table *);
    long (*unlocked_ioctl)(struct file *,unsigned int,unsigned long);
    long (*compat_ioctl)(struct file *,unsigned int,unsigned long);
    loff_t (*llseek)(struct file *,loff_t,int);
};
/* Match Linux nonseekable_open; intentionally do not supply obsolete no_llseek. */
static inline int nonseekable_open(struct inode *i,struct file *f) {
    (void)i; f->f_mode &= ~(FMODE_LSEEK | FMODE_PREAD | FMODE_PWRITE); return 0;
}
static inline void poll_wait(struct file *f, wait_queue_head_t *q, poll_table *p) {
    (void)f;
    if (!p) return;
    pthread_mutex_lock(&q->lock);
    if (!p->queue) { p->queue=q; p->next=q->pollers; q->pollers=p; }
    else assert(p->queue==q); /* one queue per table suffices for these tests */
    pthread_mutex_unlock(&q->lock);
}
static inline void mock_poll_unregister(poll_table *p) {
    wait_queue_head_t *q=p->queue;
    if (!q) return;
    pthread_mutex_lock(&q->lock);
    poll_table **entry=&q->pollers;
    while (*entry && *entry!=p) entry=&(*entry)->next;
    assert(*entry==p); *entry=p->next; p->queue=NULL; p->next=NULL;
    pthread_mutex_unlock(&q->lock);
}
static inline bool mock_poll_schedule_timeout(poll_table *p) {
    /* A triggered unready poll would skip sleeping and immediately repoll. */
    if (atomic_exchange(&p->triggered,false)) { p->repolls++; return false; }
    p->sleeps++; return true;
}
static bool mock_privileged=true, mock_copy_fail;
static size_t mock_copy_prefix;
static void (*mock_after_copy)(void);

static inline bool capable(int cap) { (void)cap; return mock_privileged; }
static inline unsigned long copy_to_user(void *dst,const void *src,size_t n) {
    assert(!mock_copy_mmio_locked); /* other threads may legitimately hold it */
    if (mock_copy_prefix && mock_copy_prefix<n) {
        memcpy(dst,src,mock_copy_prefix); return n-mock_copy_prefix;
    }
    if (mock_copy_fail) return n; memcpy(dst,src,n);
    if (mock_after_copy) { void (*hook)(void)=mock_after_copy; mock_after_copy=NULL; hook(); }
    return 0;
}
static inline unsigned long copy_from_user(void *dst,const void *src,size_t n) { return copy_to_user(dst,src,n); }
struct device { const char *name; };
static inline const char *dev_name(const struct device *d) { return d->name; }
struct miscdevice { int minor; const char *name; const struct file_operations *fops; unsigned int mode; struct device *parent; };
static int mock_misc_error;
static unsigned mock_misc_registers, mock_misc_deregisters;
static void (*mock_misc_publish)(struct miscdevice *);
static inline int misc_register(struct miscdevice *m) {
    mock_misc_registers++;
    if (mock_misc_publish) mock_misc_publish(m);
    return mock_misc_error;
}
static inline void misc_deregister(struct miscdevice *m) { (void)m; mock_misc_deregisters++; }

#define __ET_PCI_DEV_H
#define PAGE_SIZE 4096u
#define PCI_STD_NUM_BARS 6
#define MGMT_BOOT_STATUS_DEV_READY 12
#define OPS_BOOT_STATUS_MM_READY 8
#define module_param(a,b,c)
#define MODULE_PARM_DESC(a,b)
#define BUILD_BUG_ON(c) _Static_assert(!(c), "build assertion")
struct pci_dev {
    struct device dev;
    u64 start[6], length[6], flags[6];
    int refs;
};
struct list_head { struct list_head *next, *prev; };
#define INIT_LIST_HEAD(h) ((h)->next=(h), (h)->prev=(h))
#define list_for_each_entry(p,h,m) \
    for (p=container_of((h)->next,__typeof__(*p),m); &(p)->m!=(h); \
         p=container_of((p)->m.next,__typeof__(*p),m))
struct et_bar_region { struct list_head list; u64 region_start, region_end; };
#define MGMT_MEM_REGION_TYPE_NUM 8
#define OPS_MEM_REGION_TYPE_NUM 2
struct et_mapped_region {
    bool is_valid;
    struct { bool io_access, p2p_access; } access;
    struct { u64 host_phys_addr; } io;
    u64 size;
};
struct et_bar_mapping { u32 bar; u64 bar_offset, size; };
#define IOMEM_REGIONS 2
static const struct et_bar_mapping DIR_MAPPINGS[] = {{2,0,512},{2,0x1000,512}};
struct et_packet;
struct et_pci_dev {
    struct pci_dev *pdev;
    struct et_packet *packet;
    struct mutex packet_lock;
    struct list_head bar_region_list;
    bool packet_reserved;
    u64 packet_start, packet_end;
    unsigned int devnum;
    struct { bool is_initialized; void *dir; struct mutex init_mutex; struct et_mapped_region regions[8]; } mgmt, ops;
};
static bool mock_rng=true, mock_unmapped, mock_wc_conflict;
static uint32_t mock_page[1024];
static unsigned int mock_reads, mock_writes, mock_packet_reads, mock_packet_writes;
static unsigned int mock_maps, mock_unmaps;
static unsigned int mock_rng_checks, mock_random_calls;
static void (*mock_read_hook)(void);
static u32 (*mock_read_value)(u32 offset,u32 value);
static void (*mock_write_at)(u32 offset,u32 value);
static inline bool rng_is_initialized(void) { mock_rng_checks++; return mock_rng; }
static inline void get_random_bytes(void *dst,size_t size) { mock_random_calls++; memset(dst,0x9d,size); }
static inline const char *pci_name(const struct pci_dev *p) { return dev_name(&p->dev); }
static inline struct pci_dev *pci_dev_get(struct pci_dev *p) { p->refs++; return p; }
static inline void pci_dev_put(struct pci_dev *p) { p->refs--; }
static inline u64 pci_resource_start(struct pci_dev *p,unsigned int bar) { return p->start[bar]; }
static inline u64 pci_resource_len(struct pci_dev *p,unsigned int bar) { return p->length[bar]; }
static inline u64 pci_resource_flags(struct pci_dev *p,unsigned int bar) { return p->flags[bar]; }
static inline void *ioremap_uc(u64 address,u64 size) {
    (void)address; (void)size; mock_maps++;
    if (mock_wc_conflict) return NULL;
    mock_unmapped=false; return mock_page;
}
static inline void iounmap(void *address) { (void)address; mock_unmaps++; mock_unmapped=true; }
static inline u32 ioread32(const void *address) {
    uintptr_t a=(uintptr_t)address;
    if(a>=(uintptr_t)mock_page && a<(uintptr_t)mock_page+sizeof(mock_page)) {
        if(mock_unmapped || (a&3)) abort();
        if (mock_read_hook) mock_read_hook();
        __atomic_fetch_add(&mock_packet_reads,1,__ATOMIC_RELAXED);
        __atomic_fetch_add(&mock_reads,1,__ATOMIC_RELAXED);
        u32 value=__atomic_load_n((const u32 *)address,__ATOMIC_SEQ_CST);
        return mock_read_value ? mock_read_value(a-(uintptr_t)mock_page,value) : value;
    }
    mock_reads++;
    const u8 *p=address;
    return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);
}
static inline void iowrite32(u32 value,void *address) {
    uintptr_t a=(uintptr_t)address;
    if(a>=(uintptr_t)mock_page && a<(uintptr_t)mock_page+sizeof(mock_page)) {
        if(mock_unmapped || (a&3)) abort();
        if (mock_write_at) mock_write_at(a-(uintptr_t)mock_page,value);
        __atomic_fetch_add(&mock_packet_writes,1,__ATOMIC_RELAXED);
        __atomic_fetch_add(&mock_writes,1,__ATOMIC_RELAXED);
        __atomic_store_n((u32 *)address,value,__ATOMIC_SEQ_CST); return;
    }
    mock_writes++;
    u8 *p=address; p[0]=value; p[1]=value>>8; p[2]=value>>16; p[3]=value>>24;
}
#define dev_warn(device,...) ((void)(device))
#define dev_info(device,...) ((void)(device))
#endif
