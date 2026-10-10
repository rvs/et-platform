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
#define IS_ERR(x) false
#define PTR_ERR(x) (-EINVAL)
#define MODULE_DEVICE_TABLE(a,b)
#define MODULE_LICENSE(a)
#define MODULE_DESCRIPTION(a)
#define builtin_platform_driver(x) static void *mock_driver_ref __attribute__((unused)) = &(x)
struct mutex { pthread_mutex_t value; };
static inline void mutex_init(struct mutex *m) { pthread_mutex_init(&m->value, NULL); }
static inline void mutex_lock(struct mutex *m) { pthread_mutex_lock(&m->value); }
static inline int mutex_lock_interruptible(struct mutex *m) { mutex_lock(m); return 0; }
static inline void mutex_unlock(struct mutex *m) { pthread_mutex_unlock(&m->value); }
typedef struct { pthread_mutex_t lock; pthread_cond_t cond; } wait_queue_head_t;
static atomic_int mock_waiting;
static bool mock_interrupt;
static inline void init_waitqueue_head(wait_queue_head_t *q) {
    pthread_mutex_init(&q->lock,NULL); pthread_cond_init(&q->cond,NULL);
}
static inline void wake_up_interruptible(wait_queue_head_t *q) {
    pthread_mutex_lock(&q->lock); pthread_cond_broadcast(&q->cond); pthread_mutex_unlock(&q->lock);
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
static void (*mock_cancel_probe)(void *);
static void *mock_cancel_cookie;
static void *system_wq;
static inline unsigned long msecs_to_jiffies(unsigned int ms) { return ms; }
static inline int schedule_delayed_work(struct delayed_work *w, unsigned long delay) { (void)delay; w->scheduled=true; return 1; }
static inline int mod_delayed_work(void *queue, struct delayed_work *w, unsigned long delay) { (void)queue; return schedule_delayed_work(w,delay); }
static inline void cancel_delayed_work_sync(struct delayed_work *w) {
    w->scheduled=false; mock_cancels++;
    if (mock_cancel_probe) mock_cancel_probe(mock_cancel_cookie);
}
struct inode { int unused; };
struct file { void *private_data; unsigned int f_flags; };
typedef struct { int unused; } poll_table;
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
static inline void poll_wait(struct file *f, wait_queue_head_t *q, poll_table *p) { (void)f; (void)q; (void)p; }
static bool mock_privileged=true, mock_copy_fail;
static inline bool capable(int cap) { (void)cap; return mock_privileged; }
static inline unsigned long copy_to_user(void *dst,const void *src,size_t n) {
    if (mock_copy_fail) return n; memcpy(dst,src,n); return 0;
}
static inline unsigned long copy_from_user(void *dst,const void *src,size_t n) { return copy_to_user(dst,src,n); }
struct device { int unused; };
struct miscdevice { int minor; const char *name; const struct file_operations *fops; unsigned int mode; struct device *parent; };
static inline int misc_register(struct miscdevice *m) { (void)m; return 0; }
static inline void misc_deregister(struct miscdevice *m) { (void)m; }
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
static uint32_t mock_fw_id[4]={1,2,3,4};
static inline struct device_node *of_find_node_by_path(const char *path) { (void)path; static struct device_node n; return &n; }
static inline bool of_property_read_bool(struct device_node *n,const char *key) { (void)n; (void)key; return mock_bootstrap; }
static inline int of_property_read_u32(struct device_node *n,const char *key,u32 *value) { (void)n; (void)key; *value=1; return 0; }
static inline int of_property_count_u32_elems(struct device_node *n,const char *key) { (void)n; (void)key; return 4; }
static inline int of_property_read_u32_array(struct device_node *n,const char *key,u32 *value,int count) { (void)n; (void)key; memcpy(value,mock_fw_id,count*4); return 0; }
static inline void of_node_put(struct device_node *n) { (void)n; }
static inline int dev_err_probe(struct device *d,int error,const char *message) { (void)d; (void)message; return error; }
static inline void *devm_platform_ioremap_resource(struct platform_device *d,int index) { (void)d; (void)index; return mock_page; }
static inline u32 readl(const void *address) { if(mock_unmapped) abort(); mock_reads++; return *(const u32 *)address; }
static inline void writel(u32 value,void *address) { if(mock_unmapped) abort(); mock_writes++; *(u32 *)address=value; }
static inline bool rng_is_initialized(void) { return mock_rng; }
static inline void get_random_bytes(void *dst,size_t size) { memset(dst,0x9d,size); }
static inline u64 get_cycles64(void) { return UINT64_C(0x123456789abc); }
struct of_device_id { const char *compatible; };
struct platform_driver { int (*probe)(struct platform_device *); void (*remove)(struct platform_device *); void (*shutdown)(struct platform_device *); struct { const char *name; const struct of_device_id *of_match_table; } driver; };
#endif
