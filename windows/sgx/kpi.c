// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
#include "include/kpi.h"

/* ---- memory and text ---- */
void kfree(const void *memory)
{
    if (memory && !IS_ERR(memory))
        os_free((void *)memory);
}

bool kref_get_unless_zero(struct kref *k)
{
    int count = READ_ONCE(k->count);

    while (count && !__atomic_compare_exchange_n(&k->count, &count, count + 1, false,
                                                 __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
        ;
    return count != 0;
}

int scnprintf(char *to, size_t room, const char *format, ...)
{
    va_list args;
    int written;

    va_start(args, format);
    written = os_format(to, room, format, args);
    va_end(args);
    return written;
}

/* ---- waits ---- */
void mutex_lock(struct mutex *m)
{
    struct kpi_waiter waiter = {.next = NULL}, **last;
    unsigned long flags;

    spin_lock_irqsave(&m->lock, flags);
    if (!m->held) {
        m->held = true;
        spin_unlock_irqrestore(&m->lock, flags);
        return;
    }
    os_event_init(&waiter.event, false);
    for (last = &m->first; *last; last = &(*last)->next)
        ;
    *last = &waiter;
    spin_unlock_irqrestore(&m->lock, flags);
    os_event_wait(&waiter.event, OS_FOREVER);
    /* The one that gave it is done with the event once the lock is free. */
    spin_lock_irqsave(&m->lock, flags);
    spin_unlock_irqrestore(&m->lock, flags);
}

void mutex_unlock(struct mutex *m)
{
    unsigned long flags;

    spin_lock_irqsave(&m->lock, flags);
    if (m->first) {
        struct kpi_waiter *next = m->first;

        m->first = next->next;
        os_event_set(&next->event);
    } else {
        m->held = false;
    }
    spin_unlock_irqrestore(&m->lock, flags);
}

void kpi_wait_begin(wait_queue_head_t *q, struct kpi_waiter *w)
{
    unsigned long flags;

    os_event_init(&w->event, false);
    spin_lock_irqsave(&q->lock, flags);
    w->next = q->first;
    q->first = w;
    spin_unlock_irqrestore(&q->lock, flags);
}

void kpi_wait_end(wait_queue_head_t *q, struct kpi_waiter *w)
{
    struct kpi_waiter **at;
    unsigned long flags;

    spin_lock_irqsave(&q->lock, flags);
    for (at = &q->first; *at != w; at = &(*at)->next)
        ;
    *at = w->next;
    spin_unlock_irqrestore(&q->lock, flags);
}

void wake_up_all(wait_queue_head_t *q)
{
    unsigned long flags;

    spin_lock_irqsave(&q->lock, flags);
    for (struct kpi_waiter *w = q->first; w; w = w->next)
        os_event_set(&w->event);
    spin_unlock_irqrestore(&q->lock, flags);
}

/* ---- work queues ---- */
struct workqueue_struct {
    struct list_head works, timers;
    struct work_struct *running;
    struct os_event event;
    struct os_thread *thread;
    bool stop;
};
struct workqueue_struct *system_percpu_wq, *system_dfl_wq, *kpi_timeout_wq;
static struct workqueue_struct *rcu_wq;
static struct {
    const char *name;
    struct inode inode;
    const struct file_operations *fops;
} report[8];
static u32 reports;

static DEFINE_SPINLOCK(work_lock); /* every queue and every work */
static DECLARE_WAIT_QUEUE_HEAD(work_done);

static void queue_run(void *context)
{
    struct workqueue_struct *q = context;
    unsigned long flags;

    spin_lock_irqsave(&work_lock, flags);
    while (!q->stop) {
        struct work_struct *w;
        const u64 now = os_now();
        u64 due = U64_MAX;

        for (struct list_head *at = q->timers.next, *next; at != &q->timers; at = next) {
            w = list_entry(at, struct work_struct, link);
            next = at->next;
            if (w->due > now) {
                due = min(due, w->due);
                continue;
            }
            list_del(&w->link);
            w->timed = false, w->waiting = true;
            list_add_tail(&w->link, &q->works);
        }
        w = list_first_entry_or_null(&q->works, struct work_struct, link);
        if (!w) {
            spin_unlock_irqrestore(&work_lock, flags);
            os_event_wait(&q->event, due == U64_MAX
                                         ? OS_FOREVER
                                         : (u32)min((due - now) / 1000000u + 1u, (u64)3600000u));
            spin_lock_irqsave(&work_lock, flags);
            continue;
        }
        list_del(&w->link);
        w->waiting = false;
        q->running = w;
        spin_unlock_irqrestore(&work_lock, flags);
        w->func(w);
        spin_lock_irqsave(&work_lock, flags);
        q->running = NULL;
        wake_up_all(&work_done);
    }
    spin_unlock_irqrestore(&work_lock, flags);
}

struct workqueue_struct *alloc_ordered_workqueue(const char *format, unsigned flags, ...)
{
    struct workqueue_struct *q = os_alloc(sizeof(*q));

    (void)format, (void)flags;
    if (!q)
        return NULL;
    INIT_LIST_HEAD(&q->works);
    INIT_LIST_HEAD(&q->timers);
    os_event_init(&q->event, true);
    q->thread = os_thread_start(queue_run, q);
    if (!q->thread) {
        os_free(q);
        return NULL;
    }
    return q;
}

void destroy_workqueue(struct workqueue_struct *q)
{
    unsigned long flags;

    flush_workqueue(q);
    spin_lock_irqsave(&work_lock, flags);
    q->stop = true;
    os_event_set(&q->event);
    spin_unlock_irqrestore(&work_lock, flags);
    os_thread_join(q->thread);
    os_free(q);
}

static bool work_remove_locked(struct work_struct *w)
{
    if (!w->waiting && !w->timed)
        return false;
    list_del(&w->link);
    w->waiting = w->timed = false;
    return true;
}

static void work_add_locked(struct workqueue_struct *q, struct work_struct *w, unsigned long delay)
{
    w->queue = q;
    w->waiting = !delay, w->timed = delay;
    /* DELAY is the least: the engine takes a TA for idle after 10 ms. */
    w->due = os_now() + (u64)delay * NSEC_PER_MSEC + OS_NOW_STEP;
    list_add_tail(&w->link, delay ? &q->timers : &q->works);
    os_event_set(&q->event);
}

static bool work_queue(struct workqueue_struct *q, struct work_struct *w, unsigned long delay,
                       bool again)
{
    unsigned long flags;
    bool waited;

    spin_lock_irqsave(&work_lock, flags);
    waited = w->waiting || w->timed;
    if (!w->disabled && (!waited || again)) {
        work_remove_locked(w);
        work_add_locked(q, w, delay);
    }
    spin_unlock_irqrestore(&work_lock, flags);
    return waited;
}

bool queue_work(struct workqueue_struct *q, struct work_struct *w)
{
    return !work_queue(q, w, 0, false);
}

bool queue_delayed_work(struct workqueue_struct *q, struct delayed_work *w, unsigned long delay)
{
    return !work_queue(q, &w->work, delay, false);
}

bool mod_delayed_work(struct workqueue_struct *q, struct delayed_work *w, unsigned long delay)
{
    return work_queue(q, &w->work, delay, true);
}

bool cancel_work(struct work_struct *w)
{
    unsigned long flags;
    bool waited;

    spin_lock_irqsave(&work_lock, flags);
    waited = work_remove_locked(w);
    spin_unlock_irqrestore(&work_lock, flags);
    return waited;
}

static bool work_idle(const struct work_struct *w)
{
    unsigned long flags;
    bool idle;

    spin_lock_irqsave(&work_lock, flags);
    idle = !w->waiting && !(w->queue && w->queue->running == w);
    spin_unlock_irqrestore(&work_lock, flags);
    return idle;
}

void flush_work(struct work_struct *w)
{
    wait_event(work_done, work_idle(w));
}

bool cancel_work_sync(struct work_struct *w)
{
    const bool waited = cancel_work(w);

    /* A run under way may queue it again. */
    while (!work_idle(w)) {
        flush_work(w);
        cancel_work(w);
    }
    return waited;
}

bool disable_work_sync(struct work_struct *w)
{
    unsigned long flags;

    spin_lock_irqsave(&work_lock, flags);
    w->disabled = true;
    spin_unlock_irqrestore(&work_lock, flags);
    return cancel_work_sync(w);
}

bool enable_work(struct work_struct *w)
{
    unsigned long flags;

    spin_lock_irqsave(&work_lock, flags);
    w->disabled = false;
    spin_unlock_irqrestore(&work_lock, flags);
    return true;
}

static void mark_run(struct work_struct *w)
{
    (void)w;
}

void flush_workqueue(struct workqueue_struct *q)
{
    struct work_struct mark;

    INIT_WORK(&mark, mark_run);
    queue_work(q, &mark);
    flush_work(&mark);
}

/* ---- RCU ---- */
static struct rcu_head *rcu_first;

static void rcu_run(struct work_struct *w)
{
    struct rcu_head *list = __atomic_exchange_n(&rcu_first, NULL, __ATOMIC_SEQ_CST), *next;

    (void)w;
    os_raised_sections_end();
    for (; list; list = next) {
        next = list->next;
        list->func(list);
    }
}
static struct work_struct rcu_work = {.func = rcu_run};

void call_rcu(struct rcu_head *head, void (*func)(struct rcu_head *))
{
    head->func = func;
    head->next = READ_ONCE(rcu_first);
    while (!__atomic_compare_exchange_n(&rcu_first, &head->next, head, false, __ATOMIC_SEQ_CST,
                                        __ATOMIC_SEQ_CST))
        ;
    queue_work(rcu_wq, &rcu_work);
}

void rcu_barrier(void)
{
    flush_work(&rcu_work);
}

bool kpi_start(void)
{
    system_percpu_wq = alloc_ordered_workqueue("percpu", 0);
    system_dfl_wq = alloc_ordered_workqueue("dfl", 0);
    kpi_timeout_wq = alloc_ordered_workqueue("timeout", 0);
    rcu_wq = alloc_ordered_workqueue("rcu", 0);
    if (system_percpu_wq && system_dfl_wq && kpi_timeout_wq && rcu_wq)
        return true;
    kpi_stop();
    return false;
}

void kpi_stop(void)
{
    struct workqueue_struct **const all[] = {&system_percpu_wq, &system_dfl_wq, &kpi_timeout_wq,
                                             &rcu_wq};

    for (u32 i = 0; i < ARRAY_SIZE(all); i++) {
        if (*all[i])
            destroy_workqueue(*all[i]);
        *all[i] = NULL;
    }
    reports = 0; /* of an engine that is gone */
}

/* ---- numbers for pointers ---- */
int idr_alloc(struct idr *i, void *p, int start, int end, gfp_t gfp)
{
    u32 id = start;

    (void)gfp;
    while (id < i->room && i->slot[id])
        id++;
    if (end > 0 && id >= (u32)end)
        return -ENOSPC;
    if (id >= i->room) {
        const u32 room = max(id + 1u, i->room * 2u);
        void **slot = kcalloc(room, sizeof(*slot), GFP_KERNEL);

        if (!slot)
            return -ENOMEM;
        if (i->room)
            memcpy(slot, i->slot, i->room * sizeof(*slot));
        kfree(i->slot);
        i->slot = slot, i->room = room;
    }
    i->slot[id] = p;
    return (int)id;
}

void *idr_find(const struct idr *i, unsigned long id)
{
    return id < i->room ? i->slot[id] : NULL;
}

void *idr_remove(struct idr *i, unsigned long id)
{
    void *p = idr_find(i, id);

    if (p)
        i->slot[id] = NULL;
    return p;
}

void idr_destroy(struct idr *i)
{
    kfree(i->slot);
    idr_init(i);
}

/* ---- address ranges ---- */
void drm_mm_init(struct drm_mm *mm, u64 start, u64 size)
{
    mm->start = start, mm->end = start + size;
    INIT_LIST_HEAD(&mm->nodes);
}

int drm_mm_insert_node_in_range(struct drm_mm *mm, struct drm_mm_node *node, u64 size,
                                u64 alignment, unsigned long colour, u64 start, u64 end,
                                enum drm_mm_insert_mode mode)
{
    struct list_head *before = NULL, *at = &mm->nodes;
    u64 hole = max(mm->start, start), best = U64_MAX, where = 0;

    (void)colour;
    end = min(end, mm->end);
    alignment = max(alignment, (u64)1u);
    if (!size)
        return -EINVAL;
    /* Each hole ends at the node after it, or at the range's end. */
    for (;;) {
        struct drm_mm_node *next;
        u64 from = (hole + alignment - 1u) / alignment * alignment, to = end;

        at = at->next;
        next = at == &mm->nodes ? NULL : list_entry(at, struct drm_mm_node, link);
        if (next)
            to = min(end, next->start);
        if (from <= to && to - from >= size && to - hole < best) {
            best = to - hole, where = from, before = at;
            if (mode == DRM_MM_INSERT_LOW)
                break;
        }
        if (!next || next->start >= end)
            break;
        hole = max(hole, next->start + next->size);
    }
    if (!before)
        return -ENOSPC;
    node->start = where, node->size = size, node->allocated = true;
    list_add_tail(&node->link, before);
    return 0;
}

int drm_mm_reserve_node(struct drm_mm *mm, struct drm_mm_node *node)
{
    const u64 start = node->start;

    return drm_mm_insert_node_in_range(mm, node, node->size, 1, 0, start, start + node->size,
                                       DRM_MM_INSERT_LOW);
}

void drm_mm_remove_node(struct drm_mm_node *node)
{
    list_del(&node->link);
    node->allocated = false;
}

/* ---- reports ---- */

void debugfs_create_file(const char *name, int mode, void *parent, void *data,
                         const struct file_operations *fops)
{
    (void)mode, (void)parent;
    if (reports < ARRAY_SIZE(report)) {
        report[reports].name = name;
        report[reports].inode.i_private = data;
        report[reports++].fops = fops;
    }
}

/* Lines go to the log whole. */
void seq_printf(struct seq_file *m, const char *format, ...)
{
    const size_t used = strlen(m->line);
    char *line = m->line, *end;
    va_list args;

    va_start(args, format);
    os_format(m->line + used, sizeof(m->line) - used, format, args);
    va_end(args);
    while ((end = strchr(line, '\n')) != NULL) {
        *end = 0;
        os_log("%s\n", line);
        line = end + 1;
    }
    memmove(m->line, line, strlen(line) + 1u);
}

void kpi_reports(void)
{
    struct seq_file *m = kzalloc(sizeof(*m), GFP_KERNEL);

    for (u32 i = 0; m && i < reports; i++) {
        struct file file = {0};

        os_log("%s:\n", report[i].name);
        report[i].fops->open(&report[i].inode, &file);
        m->private = file.data;
        file.show(m, NULL);
    }
    kfree(m);
}
