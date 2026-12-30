/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The Linux interfaces that kernel/engine and kernel/memory use, over os.h. Each keeps the meaning
 * its users rely on, and no more. Interrupt context is a raised section. build.sh makes every
 * <linux/...>, <drm/...> and <asm/...> name an include of this file. */
#ifndef SGX_KPI_H
#define SGX_KPI_H
#include "../os.h"
#include <mmio.h>
#include <limits.h>
#include <string.h>

/* ---- types and small things ---- */
typedef uint8_t u8, __u8;
typedef int16_t s16, __s16;
typedef uint16_t u16, __u16;
typedef int32_t s32, __s32;
typedef uint32_t u32, __u32;
typedef int64_t s64, __s64;
typedef uint64_t u64, __u64;
typedef int8_t s8, __s8;
typedef unsigned int gfp_t;
typedef int pid_t;
typedef u32 dma_addr_t;
typedef u64 ktime_t;
#define __iomem
#define __user
#define __rcu
#define __init
#define noinline __attribute__((noinline))
#define U32_MAX UINT32_MAX
#define U64_MAX UINT64_MAX
#define PAGE_SHIFT 12
#define PAGE_SIZE 4096UL
#define PAGE_MASK (~(PAGE_SIZE - 1))
#define KERNEL_VERSION(a, b, c) (((a) << 16) + ((b) << 8) + (c))
#define LINUX_VERSION_CODE KERNEL_VERSION(6, 18, 0)

#define EPERM 1
#define ENOENT 2
#define EIO 5
#define E2BIG 7
#define EAGAIN 11
#define ENOMEM 12
#define EFAULT 14
#define EBUSY 16
#define ENODEV 19
#define EINVAL 22
#define ENOSPC 28
#define ERANGE 34
#define EPROTO 71
#define EOVERFLOW 75
#define EOPNOTSUPP 95
#define ETIMEDOUT 110
#define EALREADY 114
#define ESTALE 116
#define ECANCELED 125

#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define READ_ONCE(x) (*(const volatile __typeof__(x) *)&(x))
#define WRITE_ONCE(x, v) (*(volatile __typeof__(x) *)&(x) = (v))
#define data_race(x) (x)
#define static_assert _Static_assert
#define BUILD_BUG_ON(x) _Static_assert(!(x), #x)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define DIV_ROUND_UP(a, b) (((a) + (b) - 1) / (b))
#define __stringify_1(x) #x
#define __stringify(x) __stringify_1(x)
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define struct_size(p, member, count) (sizeof(*(p)) + sizeof((p)->member[0]) * (count))
#define min(a, b)                                                                                  \
    ({                                                                                             \
        __typeof__(a) a_ = (a);                                                                    \
        __typeof__(b) b_ = (b);                                                                    \
        a_ < b_ ? a_ : b_;                                                                         \
    })
#define max(a, b)                                                                                  \
    ({                                                                                             \
        __typeof__(a) a_ = (a);                                                                    \
        __typeof__(b) b_ = (b);                                                                    \
        a_ > b_ ? a_ : b_;                                                                         \
    })
#define min_t(type, a, b) min((type)(a), (type)(b))
#define max_t(type, a, b) max((type)(a), (type)(b))
#define min3(a, b, c) min(min(a, b), c)
static inline u32 get_unaligned_le32(const void *at)
{
    u32 value;

    memcpy(&value, at, sizeof(value));
    return value;
}
static inline void put_unaligned_le32(u32 value, void *at)
{
    memcpy(at, &value, sizeof(value));
}
/* The first of BYTES that is not VALUE. */
static inline const void *memchr_inv(const void *at, int value, size_t bytes)
{
    const u8 *p = at;

    for (; bytes; p++, bytes--)
        if (*p != (u8)value)
            return p;
    return NULL;
}
static inline u64 div_u64(u64 a, u32 b)
{
    return a / b;
}
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define IS_ERR_OR_NULL(p) (!(p) || IS_ERR(p))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define ERR_CAST(p) ((void *)(p))
#define PTR_ERR(p) ((int)(intptr_t)(p))

#define KERN_NOTICE ""
#define pr_debug(...) ((void)(0 ? os_log(__VA_ARGS__) : (void)0))
#define pr_err os_log
#define drm_info(dev, ...) ((void)(dev), os_log(__VA_ARGS__))
#define drm_warn drm_info
#define drm_err drm_info
#define printk_ratelimited(...)                                                                    \
    do {                                                                                           \
        static u32 printed_;                                                                       \
        if (printed_ < 8u)                                                                         \
            printed_++, os_log(__VA_ARGS__);                                                       \
    } while (0)
#define dev_warn(dev, ...) drm_info(dev, __VA_ARGS__)
#define dev_warn_ratelimited(dev, ...) ((void)(dev), ({ printk_ratelimited(__VA_ARGS__); }))
#define dev_info_ratelimited dev_warn_ratelimited
#define drm_err_ratelimited dev_warn_ratelimited
#define drm_err_once dev_warn_ratelimited
/* No interval: the log has no room for more than the first BURST. */
#define DEFAULT_RATELIMIT_INTERVAL 0
#define DEFAULT_RATELIMIT_BURST 10
#define DEFINE_RATELIMIT_STATE(name, interval, burst) atomic_t name = {(burst) + (interval)}
#define __ratelimit(state) (atomic_read(state) > 0 && atomic_dec_return(state) >= 0)
#define WARN_ON(x)                                                                                 \
    ({                                                                                             \
        const bool warn_ = (x);                                                                    \
        if (warn_)                                                                                 \
            os_log("warning at %s:%d: %s\n", __FILE__, __LINE__, #x);                              \
        warn_;                                                                                     \
    })
#define WARN_ON_ONCE WARN_ON
#define DUMP_PREFIX_OFFSET 0
#define print_hex_dump(...) ((void)0)
int scnprintf(char *to, size_t room, const char *format, ...);
#define snprintf scnprintf

/* A module that is never unloaded while the device runs, with its parameters' defaults. */
#define THIS_MODULE NULL
#define module_param(name, type, mode) _Static_assert(1, "")
#define MODULE_PARM_DESC(name, text) _Static_assert(1, "")
#define __module_get(m) ((void)0)
#define module_put(m) ((void)0)

/* ---- atomics ---- */
typedef struct {
    int counter;
} atomic_t;
typedef struct {
    s64 counter;
} atomic64_t;
#define ATOMIC64_INIT(v) {(v)}
#define atomic_read(a) READ_ONCE((a)->counter)
#define atomic_add(n, a) ((void)__atomic_add_fetch(&(a)->counter, (n), __ATOMIC_SEQ_CST))
#define atomic_inc(a) atomic_add(1, a)
#define atomic_dec(a) atomic_add(-1, a)
#define atomic_inc_return(a) __atomic_add_fetch(&(a)->counter, 1, __ATOMIC_SEQ_CST)
#define atomic_dec_return(a) __atomic_sub_fetch(&(a)->counter, 1, __ATOMIC_SEQ_CST)
#define atomic64_inc_return(a) __atomic_add_fetch(&(a)->counter, 1, __ATOMIC_SEQ_CST)
#define smp_load_acquire(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define smp_store_release(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
#define mb() __sync_synchronize()
#define rmb mb
#define wmb mb
#define cpu_relax() __builtin_ia32_pause()
#define cmpxchg(p, old, new) __sync_val_compare_and_swap(p, old, new)
#define BITS_PER_LONG 32
#define DECLARE_BITMAP(name, bits) unsigned long name[DIV_ROUND_UP(bits, BITS_PER_LONG)]
#define set_bit(n, map) ((void)__sync_fetch_and_or(&(map)[(n) / 32], 1UL << ((n) % 32)))
#define test_and_clear_bit(n, map)                                                                 \
    (__sync_fetch_and_and(&(map)[(n) / 32], ~(1UL << ((n) % 32))) >> ((n) % 32) & 1UL)
#define test_bit(n, map) (READ_ONCE((map)[(n) / 32]) >> ((n) % 32) & 1UL)
#define bitmap_zero(map, bits) memset(map, 0, DIV_ROUND_UP(bits, 32) * 4)
static inline bool bitmap_empty(const unsigned long *map, u32 bits)
{
    for (u32 i = 0; i < DIV_ROUND_UP(bits, 32); i++)
        if (map[i])
            return false;
    return true;
}
static inline void bitmap_andnot(unsigned long *to, const unsigned long *a, const unsigned long *b,
                                 u32 bits)
{
    for (u32 i = 0; i < DIV_ROUND_UP(bits, 32); i++)
        to[i] = a[i] & ~b[i];
}

struct kref {
    int count;
};
#define kref_init(k) ((void)((k)->count = 1))
#define kref_read(k) READ_ONCE((k)->count)
#define kref_get(k) ((void)__atomic_add_fetch(&(k)->count, 1, __ATOMIC_SEQ_CST))
static inline int kref_put(struct kref *k, void (*release)(struct kref *))
{
    if (__atomic_sub_fetch(&k->count, 1, __ATOMIC_SEQ_CST))
        return 0;
    release(k);
    return 1;
}
bool kref_get_unless_zero(struct kref *k);

/* ---- lists ---- */
struct list_head {
    struct list_head *next, *prev;
};
#define LIST_HEAD_INIT(name) {&(name), &(name)}
#define LIST_HEAD(name) struct list_head name = LIST_HEAD_INIT(name)
#define INIT_LIST_HEAD(l) ((void)((l)->next = (l)->prev = (l)))
#define list_empty(l) (READ_ONCE((l)->next) == (l))
static inline void list_add(struct list_head *n, struct list_head *at)
{
    n->next = at->next, n->prev = at;
    at->next->prev = n, at->next = n;
}
#define list_add_tail(n, at) list_add(n, (at)->prev)
static inline void list_del(struct list_head *n)
{
    n->prev->next = n->next, n->next->prev = n->prev;
}
static inline void list_del_init(struct list_head *n)
{
    list_del(n);
    INIT_LIST_HEAD(n);
}
#define list_entry container_of
#define list_first_entry(l, type, member) list_entry((l)->next, type, member)
#define list_first_entry_or_null(l, type, member)                                                  \
    (list_empty(l) ? NULL : list_first_entry(l, type, member))
#define list_for_each_entry(p, l, member)                                                          \
    for (p = list_entry((l)->next, __typeof__(*p), member); &p->member != (l);                     \
         p = list_entry(p->member.next, __typeof__(*p), member))
struct llist_node {
    struct llist_node *next;
};

/* ---- locks and waits ---- */
typedef struct {
    struct os_spin os;
    unsigned level; /* the holder's, of the calls without flags */
} spinlock_t, raw_spinlock_t;
#define DEFINE_SPINLOCK(name) spinlock_t name
#define DEFINE_RAW_SPINLOCK(name) raw_spinlock_t name
#define spin_lock_init(l) ((void)(*(l) = (spinlock_t){0}))
#define raw_spin_lock_init spin_lock_init
#define spin_lock_irqsave(l, flags) ((void)((flags) = os_spin_lock(&(l)->os)))
#define spin_unlock_irqrestore(l, flags) os_spin_unlock(&(l)->os, (unsigned)(flags))
#define raw_spin_lock_irqsave spin_lock_irqsave
#define raw_spin_unlock_irqrestore spin_unlock_irqrestore
static inline void spin_lock(spinlock_t *l)
{
    const unsigned level = os_spin_lock(&l->os);
    l->level = level;
}
static inline void spin_unlock(spinlock_t *l)
{
    os_spin_unlock(&l->os, l->level);
}

/* Handed to its waiters in the order they came. */
struct kpi_waiter {
    struct os_event event;
    struct kpi_waiter *next;
};
struct mutex {
    spinlock_t lock;
    bool held;
    struct kpi_waiter *first;
};
#define DEFINE_MUTEX(name) struct mutex name
#define mutex_init(m) ((void)(*(m) = (struct mutex){0}))
#define mutex_destroy(m) ((void)(m))
void mutex_lock(struct mutex *m);
void mutex_unlock(struct mutex *m);
#define mutex_lock_interruptible(m) (mutex_lock(m), 0)

typedef struct wait_queue_head {
    spinlock_t lock;
    struct kpi_waiter *first;
} wait_queue_head_t;
#define DECLARE_WAIT_QUEUE_HEAD(name) wait_queue_head_t name
#define init_waitqueue_head(q) ((void)(*(q) = (wait_queue_head_t){0}))
void kpi_wait_begin(wait_queue_head_t *q, struct kpi_waiter *w);
void kpi_wait_end(wait_queue_head_t *q, struct kpi_waiter *w);
void wake_up_all(wait_queue_head_t *q);
#define wake_up wake_up_all

/* A jiffy is a millisecond. */
#define HZ 1000
#define NSEC_PER_USEC 1000L
#define NSEC_PER_MSEC 1000000L
#define NSEC_PER_SEC 1000000000L
#define MAX_SCHEDULE_TIMEOUT LONG_MAX
#define ktime_get_ns os_now
#define ktime_get os_now
#define ktime_to_ns(t) (t)
/* No more than what has passed: a step of the clock may have come just after FROM. */
static inline s64 ktime_us_delta(ktime_t to, ktime_t from)
{
    return to - from > OS_NOW_STEP ? (s64)((to - from - OS_NOW_STEP) / 1000u) : 0;
}
#define time_before(a, b) ((long)((a) - (b)) < 0)
#define jiffies ((unsigned long)(os_now() / 1000000u))
#define msecs_to_jiffies(ms) ((unsigned long)(ms))
/* The jiffies left, at least 1, or 0 when COND is still false after TIMEOUT. */
#define wait_event_timeout(q, cond, timeout)                                                       \
    ({                                                                                             \
        struct kpi_waiter waiter_;                                                                 \
        const long limit_ = (long)(timeout);                                                       \
        const u64 from_ = os_now();                                                                \
        long left_ = limit_;                                                                       \
        bool met_;                                                                                 \
        kpi_wait_begin(&(q), &waiter_);                                                            \
        for (;;) {                                                                                 \
            os_event_reset(&waiter_.event);                                                        \
            met_ = (cond);                                                                         \
            if (met_ || left_ <= 0)                                                                \
                break;                                                                             \
            os_event_wait(&waiter_.event,                                                          \
                          limit_ == MAX_SCHEDULE_TIMEOUT ? OS_FOREVER : (u32)left_);               \
            if (limit_ != MAX_SCHEDULE_TIMEOUT)                                                    \
                left_ = limit_ - (long)((os_now() - from_) / 1000000u);                            \
        }                                                                                          \
        kpi_wait_end(&(q), &waiter_);                                                              \
        met_ ? max(left_, 1L) : 0L;                                                                \
    })
#define wait_event(q, cond) ((void)wait_event_timeout(q, cond, MAX_SCHEDULE_TIMEOUT))
#define wait_event_interruptible_timeout wait_event_timeout
#define udelay os_stall
#define usleep_range(low, high) os_sleep(low)
#define msleep(ms) os_sleep((ms) * 1000u)
#define read_poll_timeout(op, val, cond, sleep_us, timeout_us, before, ...)                        \
    ({                                                                                             \
        const u64 end_ = os_now_fine() + (u64)(timeout_us) * 1000u;                                \
        bool late_ = false;                                                                        \
        if ((before) && (sleep_us))                                                                \
            os_sleep(sleep_us);                                                                    \
        for (;;) {                                                                                 \
            (val) = op(__VA_ARGS__);                                                               \
            if ((cond) || late_)                                                                   \
                break;                                                                             \
            late_ = os_now_fine() > end_;                                                          \
            if (!late_ && (sleep_us))                                                              \
                os_sleep(sleep_us);                                                                \
            cpu_relax();                                                                           \
        }                                                                                          \
        (cond) ? 0 : -ETIMEDOUT;                                                                   \
    })
#define readl_poll_timeout(at, val, cond, sleep_us, timeout_us)                                    \
    read_poll_timeout(readl, val, cond, sleep_us, timeout_us, false, at)
#define readl_poll_timeout_atomic(at, val, cond, delay_us, timeout_us)                             \
    readl_poll_timeout(at, val, cond, 0, timeout_us)

/* Readers are raised, so a callback runs once every raised section of before has ended. */
struct rcu_head {
    struct rcu_head *next;
    void (*func)(struct rcu_head *);
};
void call_rcu(struct rcu_head *head, void (*func)(struct rcu_head *));
void rcu_barrier(void);
/* Both in one block, which has no second pair. */
#define rcu_read_lock() const unsigned rcu_level_ = os_raise()
#define rcu_read_unlock() os_lower(rcu_level_)
#define rcu_dereference(p) smp_load_acquire(&(p))
#define rcu_dereference_protected(p, held) (p)
#define rcu_assign_pointer(p, v) smp_store_release(&(p), v)
#define synchronize_rcu os_raised_sections_end

/* ---- memory: a struct page is the page itself, or with bit 0 set a physical address ---- */
struct page;
#define GFP_KERNEL 0u
#define __GFP_ZERO 0u
#define __GFP_DMA32 0u
#define kzalloc(bytes, gfp) os_alloc(bytes)
#define kmalloc(bytes, gfp) os_alloc(bytes)
static inline void *kcalloc(size_t count, size_t bytes, gfp_t gfp)
{
    (void)gfp;
    return count > SIZE_MAX / bytes ? NULL : os_alloc(count * bytes);
}
#define kvcalloc kcalloc
#define kvmalloc_array kcalloc
#define kmalloc_array kcalloc
#define kvmalloc kmalloc
void kfree(const void *memory);
#define kvfree kfree
#define alloc_page(gfp) ((struct page *)os_alloc(PAGE_SIZE))
#define __free_page(p) os_free(p)
#define page_address(p) ((void *)(p))
/* Only the decoder's state pages have more than one owner, and the hardware uses no more than their
 * first VIDEO_STATE_SNAP_BYTES. So the count of the further owners is the last word of the page. */
#define kpi_page_owners(p) (&((int *)(p))[PAGE_SIZE / sizeof(int) - 1u])
#define get_page(p) ((void)__atomic_add_fetch(kpi_page_owners(p), 1, __ATOMIC_SEQ_CST))
static inline void put_page(struct page *p)
{
    if (!__atomic_fetch_sub(kpi_page_owners(p), 1, __ATOMIC_SEQ_CST))
        __free_page(p);
}
#define kpi_page_at(physical) ((struct page *)(uintptr_t)((physical) | 1u))
static inline u32 page_to_phys(const struct page *p)
{
    return (uintptr_t)p & 1u ? (u32)(uintptr_t)p & ~1u : os_physical(p);
}
#define kmap_local_page page_address
#define kunmap_local(p) ((void)(p))
#define clear_page(p) memset(p, 0, PAGE_SIZE)
#define clflush_cache_range os_flush
#define copy_from_user(to, from, bytes) (memcpy(to, from, bytes), 0ul)
#define u64_to_user_ptr(v) ((void *)(uintptr_t)(v))

/* ---- work queues: one thread each; the works of all share one lock ---- */
struct workqueue_struct;
struct work_struct {
    struct list_head link; /* waiting, or a delayed work's timer */
    void (*func)(struct work_struct *);
    struct workqueue_struct *queue; /* where it waits or last ran */
    u64 due;                        /* of a timer */
    bool waiting, timed, disabled;
};
struct delayed_work {
    struct work_struct work;
};
extern struct workqueue_struct *system_percpu_wq, *system_dfl_wq, *kpi_timeout_wq;
#define WQ_HIGHPRI 0
#define WQ_MEM_RECLAIM 0
#define INIT_WORK(w, f) ((void)(*(w) = (struct work_struct){.func = (f)}))
#define INIT_DELAYED_WORK(w, f) INIT_WORK(&(w)->work, f)
#define to_delayed_work(w) container_of(w, struct delayed_work, work)
struct workqueue_struct *alloc_ordered_workqueue(const char *format, unsigned flags, ...);
void destroy_workqueue(struct workqueue_struct *q);
bool queue_work(struct workqueue_struct *q, struct work_struct *w);
bool mod_delayed_work(struct workqueue_struct *q, struct delayed_work *w, unsigned long delay);
/* As mod, but a timer that runs keeps its time. */
bool queue_delayed_work(struct workqueue_struct *q, struct delayed_work *w, unsigned long delay);
#define schedule_work(w) queue_work(system_percpu_wq, w)
#define schedule_delayed_work(w, delay) queue_delayed_work(system_percpu_wq, w, delay)
bool cancel_work(struct work_struct *w);
bool cancel_work_sync(struct work_struct *w);
#define cancel_delayed_work(w) cancel_work(&(w)->work)
#define cancel_delayed_work_sync(w) cancel_work_sync(&(w)->work)
bool disable_work_sync(struct work_struct *w);
bool enable_work(struct work_struct *w);
void flush_work(struct work_struct *w); /* not while its timer runs */
void flush_workqueue(struct workqueue_struct *q);

/* ---- numbers for pointers ---- */
struct idr {
    void **slot;
    u32 room;
};
#define idr_init(i) ((void)(*(i) = (struct idr){0}))
int idr_alloc(struct idr *i, void *p, int start, int end, gfp_t gfp); /* END 0: no limit */
void *idr_find(const struct idr *i, unsigned long id);
void *idr_remove(struct idr *i, unsigned long id);
void idr_destroy(struct idr *i);
#define idr_for_each_entry(i, entry, id)                                                           \
    for ((id) = 0; (u32)(id) < (i)->room; (id)++)                                                  \
        if (((entry) = (i)->slot[id]) != NULL)

/* ---- address ranges ---- */
struct drm_mm_node {
    u64 start, size;
    struct list_head link; /* by address */
    bool allocated;
};
struct drm_mm {
    u64 start, end;
    struct list_head nodes;
};
enum drm_mm_insert_mode { DRM_MM_INSERT_BEST, DRM_MM_INSERT_LOW };
void drm_mm_init(struct drm_mm *mm, u64 start, u64 size);
int drm_mm_insert_node_in_range(struct drm_mm *mm, struct drm_mm_node *node, u64 size,
                                u64 alignment, unsigned long colour, u64 start, u64 end,
                                enum drm_mm_insert_mode mode);
int drm_mm_reserve_node(struct drm_mm *mm, struct drm_mm_node *node);
void drm_mm_remove_node(struct drm_mm_node *node);
#define drm_mm_node_allocated(n) ((n)->allocated)
#define drm_mm_clean(mm) list_empty(&(mm)->nodes)
#define drm_mm_takedown(mm) ((void)(mm))

/* ---- fences: callbacks run raised, under the fence's lock ---- */
struct dma_fence;
enum { DMA_FENCE_FLAG_SIGNALED_BIT, DMA_FENCE_FLAG_TIMESTAMP_BIT };
struct dma_fence_ops {
    const char *(*get_driver_name)(struct dma_fence *);
    const char *(*get_timeline_name)(struct dma_fence *);
    void (*release)(struct dma_fence *);
};
struct dma_fence {
    spinlock_t *lock;
    const struct dma_fence_ops *ops;
    struct list_head callbacks;
    u64 context, seqno;
    struct kref refcount;
    int error;
    unsigned long flags;
    ktime_t timestamp;
    struct rcu_head rcu;
};
struct dma_fence_cb;
typedef void (*dma_fence_func_t)(struct dma_fence *, struct dma_fence_cb *);
struct dma_fence_cb {
    struct list_head node;
    dma_fence_func_t func;
};
void dma_fence_init(struct dma_fence *f, const struct dma_fence_ops *ops, spinlock_t *lock,
                    u64 context, u64 seqno);
u64 dma_fence_context_alloc(unsigned count);
struct dma_fence *dma_fence_get(struct dma_fence *f);
struct dma_fence *dma_fence_get_rcu(struct dma_fence *f);
void dma_fence_put(struct dma_fence *f);
#define dma_fence_is_signaled(f) ((bool)test_bit(DMA_FENCE_FLAG_SIGNALED_BIT, &(f)->flags))
#define dma_fence_set_error(f, e) ((void)((f)->error = (e)))
int dma_fence_signal(struct dma_fence *f);
int dma_fence_signal_locked(struct dma_fence *f);
int dma_fence_add_callback(struct dma_fence *f, struct dma_fence_cb *cb, dma_fence_func_t func);
bool dma_fence_remove_callback(struct dma_fence *f, struct dma_fence_cb *cb);
#define dma_fence_enable_sw_signaling(f) ((void)(f))
struct dma_fence *dma_fence_get_stub(void);
struct dma_fence_array {
    struct dma_fence base;
};

/* ---- the device, its files and its buffers ---- */
struct device {
    int unused;
};
struct drm_minor {
    void *debugfs_root;
};
struct drm_psb_private {
    struct {
        u32 gatt_pages, stolen_size;
    } gtt;
    u8 __iomem *sgx_reg, *vdc_reg;
    uintptr_t vdc_phys_start; /* see ioremap */
    bool irq_enabled;         /* false: psb_msvdx_irq waits for the handler itself */
    u16 ospm_base, apm_base;  /* Oak Trail's */
    u32 bif_reset_fault_clears;
};
struct drm_file;
/* A report names a client by its process number alone. */
#define TASK_COMM_LEN 16
struct task_struct {
    char comm[TASK_COMM_LEN];
};
#define current ((void *)0)
#define task_tgid_vnr(task) ((void)(task), (pid_t)os_process())
#define pid_nr(pid) (pid)
#define pid_vnr(pid) (pid)
#define find_vpid(pid) (pid)
#define pid_task(pid, type) ((void)(pid), (struct task_struct *)NULL)
#define strscpy(to, from, room) ((void)(to), (void)(from), (void)(room))

struct drm_device {
    struct drm_psb_private *dev_private;
    struct device *dev;
    struct drm_minor *primary;
    struct mutex filelist_mutex;
    struct list_head filelist;
};
struct drm_file {
    u64 client_id;
    void *driver_priv;
    struct list_head lhead;
    pid_t pid;
};
#define drm_dev_enter(dev, idx) ((void)(dev), *(idx) = 0, true)
#define drm_dev_exit(idx) ((void)(idx))
#define to_drm_psb_private(d) ((d)->dev_private)

struct dma_resv {
    struct ww_acquire_ctx *owner;
    struct dma_resv_entry {
        struct dma_fence *fence;
        bool write;
    } *entry;
    u32 count, room;
};
enum dma_resv_usage { DMA_RESV_USAGE_WRITE, DMA_RESV_USAGE_READ };
struct ww_acquire_ctx {
    u32 held;
};
struct drm_gem_object {
    struct kref refcount;
    size_t size;
    struct dma_resv *resv, own;
};
/* One lock stands for every buffer's reservation. */
int drm_gem_lock_reservations(struct drm_gem_object **obj, int count, struct ww_acquire_ctx *c);
void drm_gem_unlock_reservations(struct drm_gem_object **obj, int count, struct ww_acquire_ctx *c);
int dma_resv_reserve_fences(struct dma_resv *r, unsigned count);
void dma_resv_add_fence(struct dma_resv *r, struct dma_fence *f, enum dma_resv_usage usage);
void dma_resv_fini(struct dma_resv *r);

/* A job's in-syncobj is its RUN command's gate, its out-syncobj a word of the status page. */
struct drm_syncobj;
struct drm_syncobj *drm_syncobj_find(struct drm_file *file, u32 handle);
int drm_syncobj_find_fence(struct drm_file *file, u32 handle, u64 point, u64 flags,
                           struct dma_fence **fence);
void drm_syncobj_replace_fence(struct drm_syncobj *s, struct dma_fence *f);
void drm_syncobj_put(struct drm_syncobj *s);

/* ---- the GPU scheduler of Linux 6.18: one thread runs run_job and free_job ---- */
struct drm_gpu_scheduler;
struct drm_sched_job;
struct drm_sched_fence {
    struct dma_fence scheduled, finished;
    struct dma_fence *parent;
    struct drm_gpu_scheduler *sched;
    spinlock_t lock;
};
struct spsc_queue {
    struct list_head jobs;
    int count;
};
#define spsc_queue_count(q) READ_ONCE((q)->count)
struct drm_sched_entity {
    struct list_head list; /* in the scheduler */
    struct drm_gpu_scheduler *sched;
    struct spsc_queue job_queue;
    u64 fence_context;
    atomic_t fence_seq;
    struct dma_fence *dependency; /* what its first job waits for */
    struct dma_fence_cb cb;
};
struct xarray {
    struct dma_fence **slot;
    u32 count, room;
};
#define xa_for_each(xa, idx, entry)                                                                \
    for ((idx) = 0; (idx) < (xa)->count && ((entry) = (xa)->slot[idx], true); (idx)++)
struct drm_sched_job {
    struct list_head list; /* running or finished */
    struct list_head queued;
    u64 push; /* the order among entities */
    struct drm_gpu_scheduler *sched;
    struct drm_sched_fence *s_fence;
    struct drm_sched_entity *entity;
    struct dma_fence_cb done_cb;
    struct xarray dependencies;
    u32 last_dependency;
    struct dma_fence *gate; /* the fence of kpi_gate_ops among its dependencies */
};
enum drm_gpu_sched_stat { DRM_GPU_SCHED_STAT_RESET, DRM_GPU_SCHED_STAT_NO_HANG };
enum drm_sched_priority { DRM_SCHED_PRIORITY_NORMAL, DRM_SCHED_PRIORITY_COUNT };
struct drm_sched_backend_ops {
    struct dma_fence *(*run_job)(struct drm_sched_job *);
    enum drm_gpu_sched_stat (*timedout_job)(struct drm_sched_job *);
    void (*free_job)(struct drm_sched_job *);
};
struct drm_sched_init_args {
    const struct drm_sched_backend_ops *ops;
    struct workqueue_struct *submit_wq;
    u32 num_rqs, credit_limit;
    long timeout;
    const char *name;
    struct device *dev;
};
struct drm_gpu_scheduler {
    const struct drm_sched_backend_ops *ops;
    struct workqueue_struct *submit_wq;
    u32 credit_limit;
    atomic_t credit_count;
    long timeout;
    bool ready;
    spinlock_t entity_lock; /* entities, their queues and dependency */
    struct list_head entities;
    wait_queue_head_t job_scheduled; /* a queue lost a job */
    spinlock_t job_list_lock;
    struct list_head pending_list;
    struct work_struct work_run_job, work_free_job;
    struct delayed_work work_tdr;
};
int drm_sched_init(struct drm_gpu_scheduler *s, const struct drm_sched_init_args *args);
void drm_sched_fini(struct drm_gpu_scheduler *s);
void drm_sched_wqueue_start(struct drm_gpu_scheduler *s);
/* A running job's time counts again from now. */
void drm_sched_resume_timeout(struct drm_gpu_scheduler *s, unsigned long remaining);
int drm_sched_entity_init(struct drm_sched_entity *e, enum drm_sched_priority priority,
                          struct drm_gpu_scheduler **list, unsigned count, atomic_t *guilty);
void drm_sched_entity_destroy(struct drm_sched_entity *e); /* its queue is empty */
#define drm_sched_job_init(job, entity, credits, owner, client)                                    \
    ((void)(owner), kpi_sched_job_init(job, entity))
int kpi_sched_job_init(struct drm_sched_job *job, struct drm_sched_entity *e);
/* Takes FENCE's reference in every case. A fence of kpi_gate_ops is the job's gate, not one of the
 * dependencies that the engine reads: the RUN command is no other context's work. The job runs
 * once it is signalled, and with its error. */
extern const struct dma_fence_ops kpi_gate_ops;
int drm_sched_job_add_dependency(struct drm_sched_job *job, struct dma_fence *fence);
int drm_sched_job_add_implicit_dependencies(struct drm_sched_job *job, struct drm_gem_object *obj,
                                            bool write);
void drm_sched_job_arm(struct drm_sched_job *job);
void drm_sched_entity_push_job(struct drm_sched_job *job);
void drm_sched_job_cleanup(struct drm_sched_job *job);

/* ---- reports ---- */
struct seq_file {
    void *private;
    char line[1024];
};
void seq_printf(struct seq_file *m, const char *format, ...);
#define seq_puts(m, text) seq_printf(m, "%s", text)
struct inode {
    void *i_private;
};
struct file {
    int (*show)(struct seq_file *, void *);
    void *data;
};
struct file_operations {
    int (*open)(struct inode *, struct file *);
    void *owner, *read, *llseek, *release; /* all four are seq_file's own */
};
#define seq_read NULL
#define seq_lseek NULL
#define single_release NULL
static inline int single_open(struct file *file, int (*show)(struct seq_file *, void *), void *data)
{
    file->show = show, file->data = data;
    return 0;
}
#define DEFINE_SHOW_ATTRIBUTE(name)                                                                \
    static int name##_open(struct inode *inode, struct file *file)                                 \
    {                                                                                              \
        return single_open(file, name##_show, inode->i_private);                                   \
    }                                                                                              \
    static const struct file_operations name##_fops = {.open = name##_open}
void debugfs_create_file(const char *name, int mode, void *parent, void *data,
                         const struct file_operations *fops);
void kpi_reports(void); /* writes every file to the log */

/* ---- what one board without a power island has nothing for ---- */
struct pm_qos_request {
    int unused;
};
#define PM_QOS_DEFAULT_VALUE (-1)
#define cpu_latency_qos_add_request(r, v) ((void)(r))
#define cpu_latency_qos_update_request(r, v) ((void)(r))
#define cpu_latency_qos_remove_request(r) ((void)(r))
#define NR_CPUS 32
#define nr_cpu_ids 32u
#define cpuhp_tasks_frozen false
#define pm_suspend_target_state 0
#define PM_SUSPEND_MEM 3
enum cpuhp_state { CPUHP_AP_ONLINE_DYN };
#define cpuhp_setup_state_nocalls_cpuslocked(state, name, up, down)                                \
    ((void)(up), (void)(down), -ENODEV)
#define cpuhp_remove_state_nocalls(state) ((void)(state))
#define cpus_read_lock() ((void)0)
#define cpus_read_unlock() ((void)0)
static const unsigned long kpi_cpus[1] = {~0ul};
#define cpu_present_mask kpi_cpus
#define cpu_online_mask kpi_cpus
#define cpumask_bits(m) (m)

/* The threads behind the above; stop only once nothing uses them. */
bool kpi_start(void);
void kpi_stop(void);
#endif
