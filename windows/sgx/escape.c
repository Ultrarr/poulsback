// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* Clients, their requests and their jobs. A request becomes the Linux driver's ioctl. A job is that
 * ioctl's two sync objects at once: its gate, which the job waits for and a packet opens, is the
 * one that goes in, and what the job's end does is the one that comes out. */
#include "client.h"
#include "poulsback_engine.h"
#include "poulsback_errsite.h"
#include "poulsback_exec_uapi.h"
#include "poulsback_file.h"
#include "poulsback_video.h"
#include "poulsback_video_uapi.h"

#define STATUS_WORDS ((u32)(PAGE_SIZE / 4u))
#define FEATURES                                                                                   \
    (POULSBACK_BO_FEATURE_NOSTORE_SPLIT | POULSBACK_BO_FEATURE_CODE_WRITE |                        \
     POULSBACK_BO_FEATURE_2D_TURN | POULSBACK_BO_FEATURE_2D_OVER)

struct sgx_status {
    struct kref refs; /* the client's and its jobs' */
    struct os_pages *page;
    s32 *words;
    void *event;
    struct rcu_head rcu;
};

struct sgx_job {
    struct kref refs; /* whoever may run it, the gate's fence, the end's callback */
    struct dma_fence gate;
    spinlock_t gate_lock;
    int waits; /* what keeps the gate shut */
    struct dma_fence *finished;
    struct dma_fence_cb end;
    struct sgx_status *status;
    u32 word, number; /* its count among the client's */
    bool ran;
    void (*done)(void *context);
    void *context;
    /* Buffers over surfaces, which the job holds until its end. */
    u32 shared;
    struct {
        struct drm_gem_object *obj;
        bool write;
    } use[POULSBACK_SUBMIT_MAX_BOS];
    struct job_wait {
        struct dma_fence_cb cb;
        struct sgx_job *job;
        struct dma_fence *fence;
        struct job_wait *next;
    } *wait; /* one for each fence of another job that was running */
};

static atomic_t running; /* jobs that a packet started and that have not ended */
static DECLARE_WAIT_QUEUE_HEAD(ended);

/* ---- jobs ---- */
static void status_free(struct rcu_head *rcu)
{
    struct sgx_status *s = container_of(rcu, struct sgx_status, rcu);

    if (s->event)
        os_user_event_put(s->event);
    if (s->page)
        os_pages_free(s->page);
    kfree(s);
}

static void status_release(struct kref *k)
{
    struct sgx_status *s = container_of(k, struct sgx_status, refs);

    call_rcu(&s->rcu, status_free);
}

static void job_release(struct kref *k)
{
    struct sgx_job *job = container_of(k, struct sgx_job, refs);
    struct job_wait *w = job->wait, *next;

    for (; w; w = next) {
        next = w->next;
        dma_fence_put(w->fence);
        kfree(w);
    }
    dma_fence_put(job->finished);
    kref_put(&job->status->refs, status_release);
    kfree(job);
}

static void job_put(struct sgx_job *job)
{
    kref_put(&job->refs, job_release);
}

static void gate_release(struct dma_fence *f)
{
    job_put(container_of(f, struct sgx_job, gate));
}
const struct dma_fence_ops kpi_gate_ops = {.release = gate_release};

static void job_end(struct dma_fence *f, struct dma_fence_cb *cb)
{
    struct sgx_job *job = container_of(cb, struct sgx_job, end);
    struct sgx_status *s = job->status;

    smp_store_release(&s->words[job->word], f->error ? f->error : 1);
    if (s->event)
        os_user_event_set(s->event);
    if (job->ran) {
        atomic_dec(&running);
        wake_up_all(&ended);
        job->done(job->context);
    }
    job_put(job);
}

/* One reason less for the gate to be shut. */
static void job_step(struct sgx_job *job)
{
    /* Once open, the job may end before this returns. */
    kref_get(&job->refs);
    if (!__atomic_sub_fetch(&job->waits, 1, __ATOMIC_SEQ_CST))
        dma_fence_signal(&job->gate);
    job_put(job);
}

static void job_waited(struct dma_fence *f, struct dma_fence_cb *cb)
{
    (void)f;
    job_step(container_of(cb, struct job_wait, cb)->job);
}

static struct sgx_job *job_new(struct sgx_client *c, u32 word)
{
    struct sgx_job *job = kzalloc(sizeof(*job), GFP_KERNEL);

    if (!job)
        return NULL;
    kref_init(&job->refs);
    kref_get(&job->refs); /* the gate's */
    dma_fence_init(&job->gate, &kpi_gate_ops, &job->gate_lock, dma_fence_context_alloc(1), 1);
    job->waits = 1;
    job->status = c->status;
    kref_get(&c->status->refs);
    job->word = word;
    c->status->words[word] = 0;
    return job;
}

/* A new job in the table, where the ioctl finds it. Nobody can take it yet. */
static struct sgx_job *job_open(struct sgx_client *c, u32 word, u32 *number)
{
    struct sgx_job *job = job_new(c, word);
    int ret;

    if (!job)
        return NULL;
    mutex_lock(&c->lock);
    ret = idr_alloc(&c->jobs, job, 1, 0, GFP_KERNEL);
    mutex_unlock(&c->lock);
    if (ret < 0) {
        dma_fence_put(&job->gate);
        job_put(job);
        return NULL;
    }
    *number = (u32)ret;
    return job;
}

/* Out of the table again: the ioctl refused the job, or no packet will run it. */
static void job_close(struct sgx_client *c, struct sgx_job *job, u32 number)
{
    mutex_lock(&c->lock);
    idr_remove(&c->jobs, number);
    mutex_unlock(&c->lock);
    dma_fence_put(&job->gate);
    job_put(job);
}

/* The two sync objects of a submission, both by the job's number. */
struct drm_syncobj *drm_syncobj_find(struct drm_file *file, u32 handle)
{
    struct sgx_client *c = to_client(file);
    struct sgx_job *job;

    mutex_lock(&c->lock);
    job = idr_find(&c->jobs, handle);
    if (job)
        kref_get(&job->refs);
    mutex_unlock(&c->lock);
    return (struct drm_syncobj *)job;
}

int drm_syncobj_find_fence(struct drm_file *file, u32 handle, u64 point, u64 flags,
                           struct dma_fence **fence)
{
    struct sgx_job *job = (struct sgx_job *)drm_syncobj_find(file, handle);

    (void)point, (void)flags;
    if (!job)
        return -ENOENT;
    *fence = dma_fence_get(&job->gate);
    job_put(job);
    return 0;
}

void drm_syncobj_replace_fence(struct drm_syncobj *s, struct dma_fence *f)
{
    struct sgx_job *job = (struct sgx_job *)s;

    kref_get(&job->refs);
    job->finished = dma_fence_get(f);
    /* A picture waits for no gate, so it may have ended before this. */
    if (dma_fence_add_callback(f, &job->end, job_end))
        job_end(f, &job->end);
}

void drm_syncobj_put(struct drm_syncobj *s)
{
    job_put((struct sgx_job *)s);
}

/* Only if it is no later than UNTIL. */
static struct sgx_job *take(struct sgx_client *c, u32 number, const u32 *until)
{
    struct sgx_job *job;

    mutex_lock(&c->lock);
    job = idr_find(&c->jobs, number);
    /* not while its SUBMIT is at work */
    if (job && job->context == c && (!until || (s32)(*until - job->number) >= 0))
        idr_remove(&c->jobs, number);
    else
        job = NULL;
    mutex_unlock(&c->lock);
    return job;
}

struct sgx_job *sgx_job_take(struct sgx_client *c, unsigned number)
{
    return take(c, number, NULL);
}

void sgx_job_drop(struct sgx_job *job)
{
    dma_fence_set_error(&job->gate, -ECANCELED);
    job_step(job);
    job_put(job);
}

/* The job waits for F. */
static int job_wait_for(struct sgx_job *job, struct dma_fence *f)
{
    struct job_wait *w = kzalloc(sizeof(*w), GFP_KERNEL);

    if (!w)
        return -ENOMEM;
    w->job = job;
    w->fence = dma_fence_get(f);
    w->next = job->wait;
    job->wait = w;
    __atomic_add_fetch(&job->waits, 1, __ATOMIC_SEQ_CST);
    if (dma_fence_add_callback(f, &w->cb, job_waited))
        job_step(job);
    return 0;
}

/* With the surfaces' lock: behind the jobs before it that a use of OBJ conflicts with. */
static int job_order(struct sgx_job *job, struct dma_resv *r, bool write)
{
    int ret = 0;

    if (!r)
        return POULSBACK_REFUSE(-EFAULT);
    for (u32 i = 0; i < r->count && !ret; i++)
        if ((write || r->entry[i].write) && !dma_fence_is_signaled(r->entry[i].fence) &&
            r->entry[i].fence->context != job->finished->context)
            ret = job_wait_for(job, r->entry[i].fence);
    if (!ret)
        ret = dma_resv_reserve_fences(r, 1);
    if (!ret)
        dma_resv_add_fence(r, job->finished, write ? DMA_RESV_USAGE_WRITE : DMA_RESV_USAGE_READ);
    return ret;
}

void sgx_job_run(struct sgx_job *job, struct sgx_surface *const *surfaces, uint32_t count,
                 void (*done)(void *context), void *context)
{
    int ret = sgx_halted() ? -EIO : 0;

    job->done = done;
    job->context = context;
    job->ran = true;
    atomic_inc(&running);
    sgx_surfaces_lock();
    for (u32 i = 0; i < job->shared && !ret; i++)
        ret = job_order(job, sgx_buffer_resv(job->use[i].obj, surfaces, count), job->use[i].write);
    sgx_surfaces_unlock();
    if (ret)
        dma_fence_set_error(&job->gate, ret);
    job_step(job);
    job_put(job);
}

bool sgx_wait(uint32_t ms)
{
    return wait_event_timeout(ended, !atomic_read(&running), ms) != 0;
}

/* ---- requests ---- */
/* The array of COUNT items of EACH bytes at *OFFSET of the request, whose address goes there. */
static bool array_at(struct pbwddm_escape *e, u64 *offset, u32 count, u32 each)
{
    if (count > PAGE_SIZE || (*offset & 7u) || *offset < sizeof(*e) || *offset > e->size ||
        (u64)count * each > e->size - *offset)
        return false;
    *offset += (uintptr_t)e;
    return true;
}

static void job_uses(struct sgx_client *c, struct sgx_job *job, u32 handle, bool write)
{
    struct drm_gem_object *obj = sgx_buffer_find(c, handle);

    if (obj && sgx_buffer_shared(obj)) {
        job->use[job->shared].obj = obj;
        job->use[job->shared++].write = write;
    }
}

/* After the ioctl took it: every handle, index and count in it is checked, and the job, whose gate
 * is shut, holds its buffers. */
static void submit_uses(struct sgx_client *c, struct sgx_job *job, const struct poulsback_submit *s)
{
    const struct poulsback_submit_bo *bo = u64_to_user_ptr(s->bos);

    for (u32 i = 0; i < s->bo_count; i++)
        job_uses(c, job, bo[i].handle, bo[i].flags & POULSBACK_SUBMIT_BO_WRITE);
}

static void submit_2d_uses(struct sgx_client *c, struct sgx_job *job,
                           const struct poulsback_submit_2d *s)
{
    const struct poulsback_submit_bo *bo = u64_to_user_ptr(s->bos);
    const struct poulsback_2d_surface *surface = u64_to_user_ptr(s->surfaces);
    const struct poulsback_2d_op *op = u64_to_user_ptr(s->ops);
    bool write[POULSBACK_2D_MAX_BOS] = {false};

    for (u32 i = 0; i < s->op_count; i++)
        write[surface[op[i].dst].bo] = true;
    for (u32 i = 0; i < s->bo_count; i++)
        job_uses(c, job, bo[i].handle, write[i]);
}

static int submit(struct sgx_client *c, struct pbwddm_escape *e)
{
    struct pbwddm_command *run = (void *)((char *)(e + 1) + PBWDDM_SUBMIT_BYTES);
    struct poulsback_submit *draw = (void *)(e + 1);
    struct poulsback_submit_2d *copy = (void *)(e + 1);
    const bool twod = e->op == PBWDDM_ESCAPE_SUBMIT_2D;
    u32 *in = twod ? &copy->in_syncobj : &draw->in_syncobj;
    u32 *out = twod ? &copy->out_syncobj : &draw->out_syncobj;
    struct sgx_job *job;
    u32 number;
    int ret;

    if (*in || !*out || *out >= STATUS_WORDS)
        return POULSBACK_REFUSE(-EINVAL);
    if (twod ? !array_at(e, &copy->bos, copy->bo_count, sizeof(struct poulsback_submit_bo)) ||
                   !array_at(e, &copy->surfaces, copy->surface_count,
                             sizeof(struct poulsback_2d_surface)) ||
                   !array_at(e, &copy->ops, copy->op_count, sizeof(struct poulsback_2d_op))
             : !array_at(e, &draw->bos, draw->bo_count, sizeof(struct poulsback_submit_bo)) ||
                   !array_at(e, &draw->ta_regs, draw->ta_reg_count,
                             sizeof(struct poulsback_submit_reg)) ||
                   !array_at(e, &draw->raster_regs, draw->raster_reg_count,
                             sizeof(struct poulsback_submit_reg)))
        return POULSBACK_REFUSE(-EINVAL);
    job = job_open(c, *out, &number);
    if (!job)
        return -ENOMEM;
    *in = *out = number;
    ret = twod ? poulsback_submit_2d_ioctl(&sgx_device, copy, &c->file)
               : poulsback_submit_ioctl(&sgx_device, draw, &c->file);
    if (ret) {
        job_close(c, job, number);
        return ret;
    }
    if (twod)
        submit_2d_uses(c, job, copy);
    else
        submit_uses(c, job, draw);
    dma_fence_put(&job->gate); /* the scheduler has its own */
    mutex_lock(&c->lock);
    job->number = ++c->submitted;
    job->context = c; /* may now be taken */
    mutex_unlock(&c->lock);
    *run = (struct pbwddm_command){.magic = PBWDDM_MAGIC,
                                   .version = PBWDDM_VERSION,
                                   .op = PBWDDM_COMMAND_RUN,
                                   .size = sizeof(*run),
                                   .job = number};
    return 0;
}

/* A picture waits for no packet: it is with the decoder's scheduler when this returns. */
static int video_submit(struct sgx_client *c, struct pbwddm_escape *e,
                        struct poulsback_video_submit *args)
{
    struct sgx_job *job;
    u32 number;
    int ret;

    if (args->in_syncobj || !args->out_syncobj || args->out_syncobj >= STATUS_WORDS ||
        !array_at(e, &args->bos, args->bo_count, sizeof(struct poulsback_video_bo)))
        return POULSBACK_REFUSE(-EINVAL);
    job = job_open(c, args->out_syncobj, &number);
    if (!job)
        return -ENOMEM;
    args->out_syncobj = number;
    ret = poulsback_video_submit_ioctl(&sgx_device, args, &c->file);
    job_close(c, job, number);
    return ret;
}

static int cancel(struct sgx_client *c, const struct pbwddm_command *run)
{
    struct sgx_job *job = sgx_job_take(c, run->job);

    if (!job)
        return POULSBACK_REFUSE(-ENOENT);
    sgx_job_drop(job);
    return 0;
}

static int client_open(struct sgx_client *c, struct pbwddm_open *args)
{
    struct sgx_status *s;
    int ret;

    s = kzalloc(sizeof(*s), GFP_KERNEL);
    if (!s)
        return -ENOMEM;
    kref_init(&s->refs);
    s->event = os_user_event(args->event);
    s->page = os_pages_alloc(1, false);
    s->words = s->page ? os_pages_kernel(s->page) : NULL;
    ret = !s->event ? -EINVAL : !s->words ? -ENOMEM : poulsback_file_open(&sgx_device, &c->file);
    if (!ret) {
        c->status_view = os_pages_map(s->page);
        if (!c->status_view) {
            poulsback_file_close(&sgx_device, &c->file);
            ret = -ENOMEM;
        }
    }
    if (ret) {
        kref_put(&s->refs, status_release);
        return ret;
    }
    c->status = s;
    args->status = (u32)(uintptr_t)c->status_view;
    args->words = STATUS_WORDS;
    args->features = FEATURES;
    return 0;
}

static const u32 request_bytes[] = {
    [PBWDDM_ESCAPE_OPEN] = sizeof(struct pbwddm_open),
    [PBWDDM_ESCAPE_BO_CREATE] = sizeof(struct poulsback_bo_create),
    [PBWDDM_ESCAPE_BO_CLOSE] = sizeof(struct pbwddm_bo),
    [PBWDDM_ESCAPE_BO_MAP] = sizeof(struct pbwddm_bo),
    [PBWDDM_ESCAPE_CODE_WRITE] = sizeof(struct poulsback_bo_code_write),
    [PBWDDM_ESCAPE_CONTEXT] = sizeof(struct poulsback_context_create),
    [PBWDDM_ESCAPE_CONTEXT_END] = sizeof(struct poulsback_context_destroy),
    [PBWDDM_ESCAPE_SUBMIT] = PBWDDM_SUBMIT_BYTES + sizeof(struct pbwddm_command),
    [PBWDDM_ESCAPE_SUBMIT_2D] = PBWDDM_SUBMIT_BYTES + sizeof(struct pbwddm_command),
    [PBWDDM_ESCAPE_CANCEL] = sizeof(struct pbwddm_command),
    [PBWDDM_ESCAPE_SURFACE] = sizeof(struct pbwddm_bo),
    [PBWDDM_ESCAPE_VIDEO_INFO] = sizeof(struct poulsback_video_info),
    [PBWDDM_ESCAPE_VIDEO_SUBMIT] = sizeof(struct poulsback_video_submit),
};
static_assert(sizeof(struct poulsback_submit) <= PBWDDM_SUBMIT_BYTES &&
                  sizeof(struct poulsback_submit_2d) <= PBWDDM_SUBMIT_BYTES,
              "the command's place");

static int code_write(struct sgx_client *c, struct pbwddm_escape *e,
                      struct poulsback_bo_code_write *args)
{
    /* whole pages of code at a time are the user-mode side's business */
    if (args->size > e->size || !array_at(e, &args->data, (u32)args->size / 8u, 8u))
        return POULSBACK_REFUSE(-EINVAL);
    return sgx_buffer_code_write(c, args);
}

bool sgx_escape(struct sgx_client *c, void *data, size_t bytes,
                struct sgx_surface *(*find)(void *context, unsigned allocation), void *context)
{
    struct pbwddm_escape *e = data;
    void *args = e + 1;

    if (bytes < sizeof(*e) || e->magic != PBWDDM_MAGIC || e->version != PBWDDM_VERSION ||
        e->size > bytes || e->op >= ARRAY_SIZE(request_bytes) || !request_bytes[e->op] ||
        e->size < sizeof(*e) + request_bytes[e->op])
        return false;
    if (e->op == PBWDDM_ESCAPE_OPEN) {
        mutex_lock(&c->lock);
        e->result = c->status ? -EINVAL : client_open(c, args);
        mutex_unlock(&c->lock);
        if (!e->result) { /* sgx_jobs_drop takes the list's lock first */
            mutex_lock(&sgx_device.filelist_mutex);
            list_add_tail(&c->file.lhead, &sgx_device.filelist);
            mutex_unlock(&sgx_device.filelist_mutex);
        }
        return true;
    }
    mutex_lock(&c->lock);
    e->result = c->status ? 0 : -EINVAL;
    mutex_unlock(&c->lock);
    if (e->result)
        return true;
    switch (e->op) {
    case PBWDDM_ESCAPE_BO_CREATE:
        e->result = sgx_buffer_create(c, args);
        break;
    case PBWDDM_ESCAPE_BO_CLOSE:
        e->result = sgx_buffer_close(c, ((struct pbwddm_bo *)args)->handle);
        break;
    case PBWDDM_ESCAPE_BO_MAP:
        e->result = sgx_buffer_map(c, args);
        break;
    case PBWDDM_ESCAPE_CODE_WRITE:
        e->result = code_write(c, e, args);
        break;
    case PBWDDM_ESCAPE_CONTEXT:
        e->result = poulsback_context_create_ioctl(&sgx_device, args, &c->file);
        break;
    case PBWDDM_ESCAPE_CONTEXT_END:
        e->result = poulsback_context_destroy_ioctl(&sgx_device, args, &c->file);
        break;
    case PBWDDM_ESCAPE_SUBMIT:
    case PBWDDM_ESCAPE_SUBMIT_2D:
        e->result = submit(c, e);
        break;
    case PBWDDM_ESCAPE_CANCEL:
        e->result = cancel(c, args);
        break;
    case PBWDDM_ESCAPE_SURFACE:
        e->result =
            sgx_buffer_surface(c, args, find(context, ((struct pbwddm_bo *)args)->allocation));
        break;
    case PBWDDM_ESCAPE_VIDEO_INFO:
        e->result = poulsback_video_info_ioctl(&sgx_device, args, &c->file);
        break;
    case PBWDDM_ESCAPE_VIDEO_SUBMIT:
        e->result = video_submit(c, e, args);
        break;
    }
    return true;
}

struct sgx_client *sgx_client_create(void)
{
    struct sgx_client *c = kzalloc(sizeof(*c), GFP_KERNEL);

    if (!c)
        return NULL;
    mutex_init(&c->lock);
    idr_init(&c->buffers);
    idr_init(&c->jobs);
    c->file.pid = (pid_t)os_process();
    return c;
}

static u32 jobs_drop(struct sgx_client *c, const u32 *until)
{
    u32 dropped = 0;

    for (u32 i = 0; i < READ_ONCE(c->jobs.room); i++) {
        struct sgx_job *job = take(c, i, until);

        if (!job)
            continue;
        sgx_job_drop(job);
        dropped++;
    }
    return dropped;
}

void sgx_jobs_drop(void)
{
    struct drm_file *file;

    mutex_lock(&sgx_device.filelist_mutex);
    list_for_each_entry(file, &sgx_device.filelist, lhead) jobs_drop(to_client(file), NULL);
    mutex_unlock(&sgx_device.filelist_mutex);
}

uint32_t sgx_jobs_mark(struct sgx_client *c)
{
    return READ_ONCE(c->submitted);
}

uint32_t sgx_jobs_forgotten(struct sgx_client *c, uint32_t mark)
{
    return jobs_drop(c, &mark);
}

void sgx_client_destroy(struct sgx_client *c)
{
    if (c->status) {
        jobs_drop(c, NULL);
        mutex_lock(&sgx_device.filelist_mutex);
        list_del(&c->file.lhead);
        mutex_unlock(&sgx_device.filelist_mutex);
        sgx_buffers_close(c);
        poulsback_file_close(&sgx_device, &c->file);
        sgx_buffers_let_go();
        sgx_memory_report("a client's end");
        os_pages_unmap(c->status->page, c->status_view);
        kref_put(&c->status->refs, status_release);
    }
    idr_destroy(&c->jobs);
    kfree(c);
}
