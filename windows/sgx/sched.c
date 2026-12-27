// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* Fences, reservations and the GPU scheduler with the rules of Linux 6.18. */
#include "include/kpi.h"

/* ---- fences ---- */
static atomic64_t fence_contexts;
static spinlock_t stub_lock;

u64 dma_fence_context_alloc(unsigned count)
{
    return (u64)__atomic_fetch_add(&fence_contexts.counter, count, __ATOMIC_SEQ_CST) + 1u;
}

void dma_fence_init(struct dma_fence *f, const struct dma_fence_ops *ops, spinlock_t *lock,
                    u64 context, u64 seqno)
{
    *f = (struct dma_fence){.lock = lock, .ops = ops, .context = context, .seqno = seqno};
    INIT_LIST_HEAD(&f->callbacks);
    kref_init(&f->refcount);
}

struct dma_fence *dma_fence_get(struct dma_fence *f)
{
    if (f)
        kref_get(&f->refcount);
    return f;
}

struct dma_fence *dma_fence_get_rcu(struct dma_fence *f)
{
    return kref_get_unless_zero(&f->refcount) ? f : NULL;
}

static void fence_release(struct kref *k)
{
    struct dma_fence *f = container_of(k, struct dma_fence, refcount);

    f->ops->release(f);
}

void dma_fence_put(struct dma_fence *f)
{
    if (f)
        kref_put(&f->refcount, fence_release);
}

int dma_fence_signal_locked(struct dma_fence *f)
{
    if (dma_fence_is_signaled(f))
        return -EINVAL;
    f->timestamp = os_now();
    set_bit(DMA_FENCE_FLAG_TIMESTAMP_BIT, &f->flags);
    set_bit(DMA_FENCE_FLAG_SIGNALED_BIT, &f->flags);
    while (!list_empty(&f->callbacks)) {
        struct dma_fence_cb *cb = list_first_entry(&f->callbacks, struct dma_fence_cb, node);

        list_del_init(&cb->node);
        cb->func(f, cb);
    }
    return 0;
}

int dma_fence_signal(struct dma_fence *f)
{
    unsigned long flags;
    int ret;

    spin_lock_irqsave(f->lock, flags);
    ret = dma_fence_signal_locked(f);
    spin_unlock_irqrestore(f->lock, flags);
    return ret;
}

int dma_fence_add_callback(struct dma_fence *f, struct dma_fence_cb *cb, dma_fence_func_t func)
{
    unsigned long flags;
    bool late;

    cb->func = func;
    INIT_LIST_HEAD(&cb->node);
    spin_lock_irqsave(f->lock, flags);
    late = dma_fence_is_signaled(f);
    if (!late)
        list_add_tail(&cb->node, &f->callbacks);
    spin_unlock_irqrestore(f->lock, flags);
    return late ? -ENOENT : 0;
}

bool dma_fence_remove_callback(struct dma_fence *f, struct dma_fence_cb *cb)
{
    unsigned long flags;
    bool waited;

    spin_lock_irqsave(f->lock, flags);
    waited = !list_empty(&cb->node);
    if (waited)
        list_del_init(&cb->node);
    spin_unlock_irqrestore(f->lock, flags);
    return waited;
}

static void stub_release(struct dma_fence *f)
{
    kfree(f);
}
static const struct dma_fence_ops stub_ops = {.release = stub_release};

struct dma_fence *dma_fence_get_stub(void)
{
    struct dma_fence *f = kzalloc(sizeof(*f), GFP_KERNEL);

    if (!f)
        return ERR_PTR(-ENOMEM);
    dma_fence_init(f, &stub_ops, &stub_lock, dma_fence_context_alloc(1), 1);
    dma_fence_signal(f);
    return f;
}

/* ---- reservations ---- */
static DEFINE_MUTEX(resv_lock);

int drm_gem_lock_reservations(struct drm_gem_object **obj, int count, struct ww_acquire_ctx *c)
{
    mutex_lock(&resv_lock);
    c->held = 0;
    for (int i = 0; i < count; i++) {
        if (obj[i]->resv->owner == c) {
            drm_gem_unlock_reservations(obj, i, c);
            return -EALREADY;
        }
        obj[i]->resv->owner = c;
    }
    return 0;
}

void drm_gem_unlock_reservations(struct drm_gem_object **obj, int count, struct ww_acquire_ctx *c)
{
    (void)c;
    for (int i = 0; i < count; i++)
        obj[i]->resv->owner = NULL;
    mutex_unlock(&resv_lock);
}

static void resv_drop_signalled(struct dma_resv *r)
{
    u32 kept = 0;

    for (u32 i = 0; i < r->count; i++) {
        if (dma_fence_is_signaled(r->entry[i].fence))
            dma_fence_put(r->entry[i].fence);
        else
            r->entry[kept++] = r->entry[i];
    }
    r->count = kept;
}

int dma_resv_reserve_fences(struct dma_resv *r, unsigned count)
{
    struct dma_resv_entry *entry;

    resv_drop_signalled(r);
    if (r->count + count <= r->room)
        return 0;
    entry = kcalloc(r->count + count + 3u, sizeof(*entry), GFP_KERNEL);
    if (!entry)
        return -ENOMEM;
    if (r->count)
        memcpy(entry, r->entry, r->count * sizeof(*entry));
    kfree(r->entry);
    r->entry = entry;
    r->room = r->count + count + 3u;
    return 0;
}

void dma_resv_add_fence(struct dma_resv *r, struct dma_fence *f, enum dma_resv_usage usage)
{
    const bool write = usage == DMA_RESV_USAGE_WRITE;
    u32 i;

    /* A later fence of a context stands for its earlier ones, but not a read for a write. */
    for (i = 0; i < r->count; i++)
        if (r->entry[i].fence->context == f->context && (write || !r->entry[i].write))
            break;
    if (i < r->count)
        dma_fence_put(r->entry[i].fence);
    else
        r->count++;
    r->entry[i].fence = dma_fence_get(f);
    r->entry[i].write = write;
}

void dma_resv_fini(struct dma_resv *r)
{
    for (u32 i = 0; i < r->count; i++)
        dma_fence_put(r->entry[i].fence);
    kfree(r->entry);
}

/* ---- the fences of a job: one allocation, which the finished one's last put frees ---- */
static void sched_fence_free(struct rcu_head *rcu)
{
    kfree(container_of(rcu, struct drm_sched_fence, scheduled.rcu));
}

static void scheduled_release(struct dma_fence *f)
{
    struct drm_sched_fence *s = container_of(f, struct drm_sched_fence, scheduled);

    dma_fence_put(s->parent);
    call_rcu(&f->rcu, sched_fence_free);
}

static void finished_release(struct dma_fence *f)
{
    dma_fence_put(&container_of(f, struct drm_sched_fence, finished)->scheduled);
}
static const struct dma_fence_ops scheduled_ops = {.release = scheduled_release};
static const struct dma_fence_ops finished_ops = {.release = finished_release};

/* ---- the scheduler ---- */
static void run_queue(struct drm_gpu_scheduler *s)
{
    queue_work(s->submit_wq, &s->work_run_job);
}

static void free_queue(struct drm_gpu_scheduler *s)
{
    queue_work(s->submit_wq, &s->work_free_job);
}

/* The engine's two seconds are also those after which Windows resets the driver, and then the desktop
 * goes on without Aero. So the engine finds the loss first, with time for its recovery. */
#define JOB_MS 1500u

static void timeout_start_locked(struct drm_gpu_scheduler *s)
{
    if (s->timeout != MAX_SCHEDULE_TIMEOUT && !list_empty(&s->pending_list))
        mod_delayed_work(kpi_timeout_wq, &s->work_tdr, min(s->timeout, msecs_to_jiffies(JOB_MS)));
}

void drm_sched_resume_timeout(struct drm_gpu_scheduler *s, unsigned long remaining)
{
    spin_lock(&s->job_list_lock);
    if (list_empty(&s->pending_list))
        cancel_delayed_work(&s->work_tdr);
    else
        mod_delayed_work(kpi_timeout_wq, &s->work_tdr, min(remaining, msecs_to_jiffies(JOB_MS)));
    spin_unlock(&s->job_list_lock);
}

static void job_done(struct drm_sched_job *job, int error)
{
    struct drm_sched_fence *f = job->s_fence;
    struct drm_gpu_scheduler *s = f->sched;

    atomic_dec(&s->credit_count);
    /* JOB may go as soon as its fence is signalled and free_job runs. */
    dma_fence_get(&f->finished);
    if (error && !f->finished.error) /* the gate's says more than run_job's answer to it */
        dma_fence_set_error(&f->finished, error);
    dma_fence_signal(&f->finished);
    dma_fence_put(&f->finished);
    free_queue(s);
}

static void job_done_cb(struct dma_fence *f, struct dma_fence_cb *cb)
{
    job_done(container_of(cb, struct drm_sched_job, done_cb), f->error);
}

static void entity_wake(struct dma_fence *f, struct dma_fence_cb *cb)
{
    struct drm_sched_entity *e = container_of(cb, struct drm_sched_entity, cb);
    struct drm_gpu_scheduler *s = e->sched;

    /* The entity's queue has a job, so it stays until the next run. */
    smp_store_release(&e->dependency, NULL);
    dma_fence_put(f);
    run_queue(s);
}

/* Whether the entity now waits for F, whose reference it takes. */
static bool entity_waits(struct drm_sched_entity *e, struct dma_fence *f)
{
    if (f->context == e->fence_context || f->context == e->fence_context + 1u) {
        dma_fence_put(f); /* its own jobs run in order */
        return false;
    }
    /* The same ring runs in order too: a wait for the start is enough. */
    if (!f->error && f->ops == &finished_ops) {
        struct drm_sched_fence *s_fence = container_of(f, struct drm_sched_fence, finished);

        if (s_fence->sched == e->sched) {
            dma_fence_get(&s_fence->scheduled);
            dma_fence_put(f);
            f = &s_fence->scheduled;
        }
    }
    e->dependency = f;
    if (!dma_fence_add_callback(f, &e->cb, entity_wake))
        return true;
    e->dependency = NULL;
    dma_fence_put(f);
    return false;
}

/* The entity whose first job is the oldest of those that wait for nothing known. */
static struct drm_sched_job *job_select(struct drm_gpu_scheduler *s)
{
    struct drm_sched_job *first = NULL;
    struct drm_sched_entity *e;

    spin_lock(&s->entity_lock);
    list_for_each_entry(e, &s->entities, list)
    {
        struct drm_sched_job *job =
            list_first_entry_or_null(&e->job_queue.jobs, struct drm_sched_job, queued);

        if (job && !smp_load_acquire(&e->dependency) && (!first || job->push < first->push))
            first = job;
    }
    spin_unlock(&s->entity_lock);
    return first;
}

static void run_job_work(struct work_struct *w)
{
    struct drm_gpu_scheduler *s = container_of(w, struct drm_gpu_scheduler, work_run_job);
    struct drm_sched_entity *e;
    struct drm_sched_job *job;
    struct drm_sched_fence *s_fence;
    struct dma_fence *fence;

    if ((u32)atomic_read(&s->credit_count) >= s->credit_limit)
        return;
    job = job_select(s);
    if (!job)
        return;
    e = job->entity;
    while (job->last_dependency < job->dependencies.count) {
        /* The job keeps its reference for the engine to read. */
        fence = dma_fence_get(job->dependencies.slot[job->last_dependency++]);
        if (entity_waits(e, fence))
            goto next;
    }
    if (job->gate && !dma_fence_is_signaled(job->gate) && entity_waits(e, dma_fence_get(job->gate)))
        goto next;
    s_fence = job->s_fence;
    if (job->gate && job->gate->error)
        dma_fence_set_error(&s_fence->finished, job->gate->error);
    spin_lock(&s->entity_lock);
    list_del_init(&job->queued);
    e->job_queue.count--;
    job->entity = NULL;
    spin_unlock(&s->entity_lock);
    wake_up_all(&s->job_scheduled);

    atomic_inc(&s->credit_count);
    spin_lock(&s->job_list_lock);
    list_add_tail(&job->list, &s->pending_list);
    timeout_start_locked(s);
    spin_unlock(&s->job_list_lock);
    dma_fence_get(&s_fence->finished);
    fence = s->ops->run_job(job);
    if (!IS_ERR_OR_NULL(fence))
        s_fence->parent = dma_fence_get(fence);
    dma_fence_signal(&s_fence->scheduled);
    if (!IS_ERR_OR_NULL(fence)) {
        if (dma_fence_add_callback(fence, &job->done_cb, job_done_cb))
            job_done(job, fence->error);
        dma_fence_put(fence);
    } else {
        job_done(job, fence ? PTR_ERR(fence) : 0);
    }
    dma_fence_put(&s_fence->finished);
next:
    run_queue(s);
}

static void free_job_work(struct work_struct *w)
{
    struct drm_gpu_scheduler *s = container_of(w, struct drm_gpu_scheduler, work_free_job);
    struct drm_sched_job *job;

    spin_lock(&s->job_list_lock);
    job = list_first_entry_or_null(&s->pending_list, struct drm_sched_job, list);
    if (job && dma_fence_is_signaled(&job->s_fence->finished)) {
        list_del_init(&job->list);
        cancel_delayed_work(&s->work_tdr);
        timeout_start_locked(s);
    } else {
        job = NULL;
    }
    spin_unlock(&s->job_list_lock);
    if (job) {
        s->ops->free_job(job);
        free_queue(s);
    }
    run_queue(s);
}

static void timeout_work(struct work_struct *w)
{
    struct drm_gpu_scheduler *s = container_of(w, struct drm_gpu_scheduler, work_tdr.work);
    struct drm_sched_job *job;

    spin_lock(&s->job_list_lock);
    job = list_first_entry_or_null(&s->pending_list, struct drm_sched_job, list);
    if (job)
        list_del_init(&job->list); /* so that free_job_work does not free it */
    spin_unlock(&s->job_list_lock);
    if (!job)
        return;
    if (s->ops->timedout_job(job) == DRM_GPU_SCHED_STAT_NO_HANG) {
        spin_lock(&s->job_list_lock);
        list_add(&job->list, &s->pending_list);
        spin_unlock(&s->job_list_lock);
        free_queue(s); /* it may have ended while it was off the list */
    }
    spin_lock(&s->job_list_lock);
    timeout_start_locked(s);
    spin_unlock(&s->job_list_lock);
}

int drm_sched_init(struct drm_gpu_scheduler *s, const struct drm_sched_init_args *args)
{
    *s = (struct drm_gpu_scheduler){.ops = args->ops,
                                    .submit_wq = args->submit_wq,
                                    .credit_limit = args->credit_limit,
                                    .timeout = args->timeout,
                                    .ready = true};
    INIT_LIST_HEAD(&s->entities);
    INIT_LIST_HEAD(&s->pending_list);
    INIT_WORK(&s->work_run_job, run_job_work);
    INIT_WORK(&s->work_free_job, free_job_work);
    INIT_DELAYED_WORK(&s->work_tdr, timeout_work);
    return 0;
}

void drm_sched_fini(struct drm_gpu_scheduler *s)
{
    disable_work_sync(&s->work_run_job);
    disable_work_sync(&s->work_free_job);
    cancel_delayed_work_sync(&s->work_tdr);
    s->ready = false;
}

void drm_sched_wqueue_start(struct drm_gpu_scheduler *s)
{
    run_queue(s);
    free_queue(s);
}

int drm_sched_entity_init(struct drm_sched_entity *e, enum drm_sched_priority priority,
                          struct drm_gpu_scheduler **list, unsigned count, atomic_t *guilty)
{
    struct drm_gpu_scheduler *s = list[0];

    (void)priority, (void)count, (void)guilty;
    *e = (struct drm_sched_entity){.sched = s, .fence_context = dma_fence_context_alloc(2)};
    INIT_LIST_HEAD(&e->job_queue.jobs);
    spin_lock(&s->entity_lock);
    list_add_tail(&e->list, &s->entities);
    spin_unlock(&s->entity_lock);
    return 0;
}

void drm_sched_entity_destroy(struct drm_sched_entity *e)
{
    struct drm_gpu_scheduler *s = e->sched;

    if (!s)
        return;
    wait_event(s->job_scheduled, !spsc_queue_count(&e->job_queue));
    spin_lock(&s->entity_lock);
    list_del(&e->list);
    spin_unlock(&s->entity_lock);
    e->sched = NULL;
}

int kpi_sched_job_init(struct drm_sched_job *job, struct drm_sched_entity *e)
{
    if (!e->sched)
        return -ENOENT;
    *job = (struct drm_sched_job){.entity = e};
    INIT_LIST_HEAD(&job->list);
    INIT_LIST_HEAD(&job->queued);
    job->s_fence = kzalloc(sizeof(*job->s_fence), GFP_KERNEL);
    return job->s_fence ? 0 : -ENOMEM;
}

int drm_sched_job_add_dependency(struct drm_sched_job *job, struct dma_fence *fence)
{
    struct xarray *all = &job->dependencies;

    if (!fence)
        return 0;
    if (fence->ops == &kpi_gate_ops) {
        dma_fence_put(job->gate);
        job->gate = fence;
        return 0;
    }
    /* The later fence of a context is enough. */
    for (u32 i = 0; i < all->count; i++) {
        struct dma_fence *old = all->slot[i];

        if (old->context != fence->context)
            continue;
        if (fence->seqno > old->seqno)
            all->slot[i] = fence;
        dma_fence_put(all->slot[i] == fence ? old : fence);
        return 0;
    }
    if (all->count == all->room) {
        const u32 room = all->room ? all->room * 2u : 4u;
        struct dma_fence **slot = kcalloc(room, sizeof(struct dma_fence *), GFP_KERNEL);

        if (!slot) {
            dma_fence_put(fence);
            return -ENOMEM;
        }
        if (all->count)
            memcpy(slot, all->slot, all->count * sizeof(struct dma_fence *));
        kfree(all->slot);
        all->slot = slot, all->room = room;
    }
    all->slot[all->count++] = fence;
    return 0;
}

int drm_sched_job_add_implicit_dependencies(struct drm_sched_job *job, struct drm_gem_object *obj,
                                            bool write)
{
    const struct dma_resv *r = obj->resv;
    int ret = 0;

    for (u32 i = 0; i < r->count && !ret; i++)
        if (write || r->entry[i].write)
            ret = drm_sched_job_add_dependency(job, dma_fence_get(r->entry[i].fence));
    return ret;
}

void drm_sched_job_arm(struct drm_sched_job *job)
{
    struct drm_sched_entity *e = job->entity;
    struct drm_sched_fence *f = job->s_fence;
    const u32 seqno = (u32)atomic_inc_return(&e->fence_seq);

    job->sched = f->sched = e->sched;
    dma_fence_init(&f->scheduled, &scheduled_ops, &f->lock, e->fence_context, seqno);
    dma_fence_init(&f->finished, &finished_ops, &f->lock, e->fence_context + 1u, seqno);
}

void drm_sched_entity_push_job(struct drm_sched_job *job)
{
    static u64 pushes; /* under the lock of either scheduler: only the order in one counts */
    struct drm_sched_entity *e = job->entity;
    struct drm_gpu_scheduler *s = e->sched;

    spin_lock(&s->entity_lock);
    job->push = (u64)__atomic_add_fetch(&pushes, 1u, __ATOMIC_SEQ_CST);
    list_add_tail(&job->queued, &e->job_queue.jobs);
    e->job_queue.count++;
    spin_unlock(&s->entity_lock);
    run_queue(s);
}

void drm_sched_job_cleanup(struct drm_sched_job *job)
{
    if (job->sched)
        dma_fence_put(&job->s_fence->finished);
    else
        kfree(job->s_fence); /* never armed */
    job->s_fence = NULL;
    for (u32 i = 0; i < job->dependencies.count; i++)
        dma_fence_put(job->dependencies.slot[i]);
    kfree(job->dependencies.slot);
    dma_fence_put(job->gate);
    job->gate = NULL;
}
