/* SPDX-License-Identifier: GPL-2.0-only */
/* Userspace mock kernel for testing the ACTUAL frontend source, not hardware. */
#ifndef MXP_KERNEL_SHIM_H
#define MXP_KERNEL_SHIM_H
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
#define ERR_PTR(error) ((void *)(intptr_t)(error))
#define IS_ERR(x) ((uintptr_t)(x) >= (uintptr_t)-4095)
#define PTR_ERR(x) ((int)(intptr_t)(x))
#define module_param(name,type,mode)
#define MODULE_PARM_DESC(name,desc)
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
struct delayed_work { struct work_struct work; bool scheduled; };
#define INIT_DELAYED_WORK(w,f) ((w)->work.fn=(f), (w)->scheduled=false)
#define to_delayed_work(w) container_of(w,struct delayed_work,work)
static unsigned int mock_cancels;
static unsigned int mock_schedules;
static unsigned long mock_last_delay;
static void (*mock_cancel_probe)(void *);
static void *mock_cancel_cookie;
static void *system_wq;
static inline unsigned long msecs_to_jiffies(unsigned int ms) { return ms; }
static inline int schedule_delayed_work(struct delayed_work *w, unsigned long delay) { mock_schedules++; mock_last_delay=delay; w->scheduled=true; return 1; }
static inline int mod_delayed_work(void *queue, struct delayed_work *w, unsigned long delay) { (void)queue; return schedule_delayed_work(w,delay); }
static inline void cancel_delayed_work_sync(struct delayed_work *w) {
    w->scheduled=false; mock_cancels++;
    if (mock_cancel_probe) mock_cancel_probe(mock_cancel_cookie);
}
struct inode { int unused; };
struct file { void *private_data; unsigned int f_flags; };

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
static inline loff_t no_llseek(struct file *f, loff_t offset, int whence) { (void)f; (void)offset; (void)whence; return -ESPIPE; }
static inline int nonseekable_open(struct inode *i,struct file *f) { (void)i; (void)f; return 0; }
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
struct device { int unused; };
struct miscdevice { int minor; const char *name; const struct file_operations *fops; unsigned int mode; struct device *parent; };
static int mock_misc_error;
static bool mock_misc_registered;
static void (*mock_misc_register_probe)(void);
static inline int misc_register(struct miscdevice *m) {
    (void)m;
    if(mock_misc_register_probe) mock_misc_register_probe();
    if(mock_misc_error) return mock_misc_error;
    mock_misc_registered=true; return 0;
}
static inline void misc_deregister(struct miscdevice *m) { (void)m; mock_misc_registered=false; }
struct resource { uint64_t start,end; };
struct platform_device { struct device dev; struct resource resource; void *data; };
static inline struct resource *platform_get_resource(struct platform_device *p,unsigned int type,unsigned int index) { (void)type; (void)index; return &p->resource; }
static inline uint64_t resource_size(struct resource *r) { return r->end-r->start+1; }
static inline void platform_set_drvdata(struct platform_device *p,void *data) { p->data=data; }
static inline void *platform_get_drvdata(struct platform_device *p) { return p->data; }
struct device_node { int unused; };
static bool mock_bootstrap, mock_rng=true, mock_unmapped;
static uint32_t mock_page[1024];
static unsigned int mock_reads, mock_writes;
static u32 (*mock_read_value)(u32 offset,u32 value);
static void (*mock_write_at)(u32 offset,u32 value);
static uint32_t mock_fw_id[4]={1,2,3,4};
static inline struct device_node *of_find_node_by_path(const char *path) { (void)path; static struct device_node n; return &n; }
static inline bool of_property_read_bool(struct device_node *n,const char *key) { (void)n; (void)key; return mock_bootstrap; }
static inline int of_property_read_u32(struct device_node *n,const char *key,u32 *value) { (void)n; (void)key; *value=1; return 0; }
static inline int of_property_count_u32_elems(struct device_node *n,const char *key) { (void)n; (void)key; return 4; }
static inline int of_property_read_u32_array(struct device_node *n,const char *key,u32 *value,int count) { (void)n; (void)key; memcpy(value,mock_fw_id,count*4); return 0; }
static inline void of_node_put(struct device_node *n) { (void)n; }
static inline int dev_err_probe(struct device *d,int error,const char *message) { (void)d; (void)message; return error; }
static inline void *devm_platform_ioremap_resource(struct platform_device *d,int index) { (void)d; (void)index; return mock_page; }
static inline u32 readl(const void *address) {
    uintptr_t offset=(uintptr_t)address-(uintptr_t)mock_page;
    if(mock_unmapped || offset>=sizeof(mock_page) || (offset&3)) abort();
    __atomic_fetch_add(&mock_reads,1,__ATOMIC_RELAXED);
    u32 value=__atomic_load_n((const u32 *)address,__ATOMIC_SEQ_CST);
    return mock_read_value ? mock_read_value(offset,value) : value;
}
static inline void writel(u32 value,void *address) {
    uintptr_t offset=(uintptr_t)address-(uintptr_t)mock_page;
    if(mock_unmapped || offset>=sizeof(mock_page) || (offset&3)) abort();
    if(mock_write_at) mock_write_at(offset,value);
    __atomic_fetch_add(&mock_writes,1,__ATOMIC_RELAXED);
    __atomic_store_n((u32 *)address,value,__ATOMIC_SEQ_CST);
}
static inline bool rng_is_initialized(void) { return mock_rng; }
static inline void get_random_bytes(void *dst,size_t size) { memset(dst,0x9d,size); }
static inline u64 get_cycles64(void) { return UINT64_C(0x123456789abc); }
struct of_device_id { const char *compatible; };
struct platform_driver { int (*probe)(struct platform_device *); void (*remove)(struct platform_device *); void (*shutdown)(struct platform_device *); struct { const char *name; const struct of_device_id *of_match_table; } driver; };
#endif
