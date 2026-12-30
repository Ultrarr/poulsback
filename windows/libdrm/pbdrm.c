// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
// SPDX-License-Identifier: MIT
/* The DRM device of pbdrm.h: descriptors, sync objects and implicit sync live here, in one process;
 * buffers, contexts and jobs are the miniport's. One lock guards all of it and is never held in a
 * wait for a job of this process. */
#include "pbdrm_posix.h"
#include "pbdrm.h"
#include "poll.h"
#include "sys/ioctl.h"
#include "sys/mman.h"
#include "xf86drm.h"
#include "drm-uapi/dma-buf.h"
#include "drm-uapi/sync_file.h"
#include <poulsback_bo_uapi.h>
#include <poulsback_exec_uapi.h>
#include <poulsback_video_uapi.h>
#include <poulsback_wddm.h>
#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#undef open
#undef close

#define FD_BASE 0x10000 /* above the C runtime's descriptors */
#define FDS 4096u
#define CODE_CHUNK 32768u
#define LINUX_EOPNOTSUPP 95
/* Two waiters can meet at one event, and the other may take this one's wake-up. */
#define WAKE_MS 10u
/* How long the Linux driver waits for a buffer's room, POULSBACK_BO_NO_WAIT aside. */
#define ROOM_MS 2000u
/* Windows drops the commands it has queued when it resets the GPU, and tells no one: their jobs
 * never end. Who looks at a running job this long after the last command asks the device whether
 * it still takes any. */
#define PROBE_MS 250u
/* Windows ends a command that hangs after about two seconds; no queue holds this many. */
#define LOST_MS 30000u

struct device;
/* The outcome of one job: a word of the status page. */
struct fence {
    struct device *device;
    unsigned refs, word;
    bool video; /* the decoder's, not the SGX's */
};
struct use {
    struct fence *fence;
    bool write;
};
struct buffer {
    uint64_t size, gpu_va;
    uint32_t flags, bo_class;
    unsigned allocation, refs; /* its handle's and its descriptors' */
    bool open;                 /* the handle has not been closed */
    void *map;
    unsigned locks;
    struct use *uses;
    unsigned use_count, use_room;
};
struct device {
    struct pbdrm_kernel *kernel;
    unsigned refs; /* of descriptors and fences */
    HANDLE event;
    const volatile LONG *status;
    unsigned words, features;
    uint64_t probe;       /* when a wait may ask next */
    bool lost;            /* takes no more jobs, and those that run count as failed */
    struct fence **owner; /* by word; a freed fence's running job keeps ABANDONED here */
    unsigned next_word;
    struct buffer **buffers; /* by handle */
    unsigned buffer_room;
    struct fence **syncobjs; /* by handle - 1; NO_FENCE and SIGNALED: made, without a job */
    unsigned syncobj_room;
};
static struct fence no_fence, signaled, abandoned;
#define NO_FENCE (&no_fence)
#define SIGNALED (&signaled)
#define ABANDONED (&abandoned)

/* A sync file: the fences of one or more jobs. */
struct sync {
    unsigned count;
    struct fence *fences[];
};
static struct descriptor {
    enum { FREE, RESERVED, DEVICE, BUFFER, SYNC } kind;
    struct device *device;
    uint32_t handle;
    struct sync *sync;
} descriptors[FDS];

static unsigned locked; /* views of allocations that mmap gave out */
static SRWLOCK lock = SRWLOCK_INIT;
static void enter(void)
{
    AcquireSRWLockExclusive(&lock);
}
static int leave(int ret)
{
    ReleaseSRWLockExclusive(&lock);
    return ret;
}
/* The calls' own way to fail. */
static int answer(int ret)
{
    if (ret >= 0)
        return ret;
    errno = -ret;
    return -1;
}

/* ---- the miniport ---- */
static size_t aligned(size_t bytes)
{
    return (bytes + 7u) & ~(size_t)7u;
}
struct part {
    const void *data;
    size_t bytes;
};
/* Sends OP with DATA, which gets the answer, and the arrays after it; at[i] is where the miniport
 * finds PARTS[i], and FIX writes it into the sent copy of DATA. */
static int request(struct device *d, unsigned op, void *data, size_t bytes,
                   const struct part *parts, unsigned count,
                   void (*fix)(void *data, const uint32_t *at))
{
    uint32_t at[3];
    size_t size = sizeof(struct pbwddm_escape) + aligned(bytes);
    for (unsigned i = 0; i < count; i++)
        at[i] = (uint32_t)size, size += aligned(parts[i].bytes);
    struct pbwddm_escape *e = calloc(1, size);
    if (!e)
        return -ENOMEM;
    *e = (struct pbwddm_escape){
        .magic = PBWDDM_MAGIC, .version = PBWDDM_VERSION, .op = op, .size = (unsigned)size};
    memcpy(e + 1, data, bytes);
    for (unsigned i = 0; i < count; i++)
        memcpy((char *)e + at[i], parts[i].data, parts[i].bytes);
    if (fix)
        fix(e + 1, at);
    int ret = -ENODEV;
    if (d->kernel->escape && d->kernel->escape(d->kernel, e)) {
        ret = e->result == -LINUX_EOPNOTSUPP ? -EOPNOTSUPP : e->result;
        memcpy(data, e + 1, bytes);
    }
    free(e);
    return ret;
}

/* ---- fences ---- */
/* 0 while the job runs, then 1 or a negative errno. */
static int fence_status(const struct fence *f)
{
    const int status = f->device->status[f->word];
    return status || !f->device->lost ? status : -EIO;
}
static void device_put(struct device *d)
{
    if (--d->refs)
        return;
    CloseHandle(d->event);
    free(d->buffers);
    free(d->syncobjs);
    free(d->owner);
    free(d);
}
static void fence_put(struct fence *f)
{
    if (!f || f == NO_FENCE || f == SIGNALED || --f->refs)
        return;
    struct device *d = f->device;
    d->owner[f->word] = fence_status(f) ? NULL : ABANDONED;
    free(f);
    device_put(d);
}
static struct fence *fence_get(struct fence *f)
{
    f->refs++;
    return f;
}
/* NULL with the errno in *RET; -EAGAIN when every word has a running job. */
static struct fence *fence_new(struct device *d, int *ret)
{
    unsigned word = 0;
    for (unsigned i = 0; !word && i < d->words - 1; i++) {
        const unsigned w = 1 + (d->next_word + i) % (d->words - 1);
        if (!d->owner[w] || (d->owner[w] == ABANDONED && d->status[w]))
            word = w;
    }
    struct fence *f = word ? malloc(sizeof(*f)) : NULL;
    if (!f) {
        *ret = word ? -ENOMEM : -EAGAIN;
        return NULL;
    }
    *f = (struct fence){.device = d, .refs = 1, .word = word};
    d->next_word = word;
    d->owner[word] = f;
    d->refs++;
    return f;
}
static struct sync *sync_new(unsigned count)
{
    return calloc(1, sizeof(struct sync) + count * sizeof(struct fence *));
}
static void sync_free(struct sync *s)
{
    for (unsigned i = 0; s && i < s->count; i++)
        fence_put(s->fences[i]);
    free(s);
}
static int sync_status(const struct sync *s)
{
    int all = 1;
    for (unsigned i = 0; i < s->count; i++) {
        const int status = fence_status(s->fences[i]);
        if (!status)
            return 0;
        if (status < 0 && all == 1)
            all = status;
    }
    return all;
}
static uint64_t now_ms(void)
{
    return GetTickCount64();
}
/* Under the lock. */
static void probe(struct device *d, uint64_t waited)
{
    const struct pbwddm_command none = {.magic = PBWDDM_MAGIC,
                                        .version = PBWDDM_VERSION,
                                        .op = PBWDDM_COMMAND_NONE,
                                        .size = sizeof(none)};
    if (d->lost || now_ms() < d->probe)
        return;
    const int ret = d->kernel->run(d->kernel, &none, NULL, NULL, 0);
    d->probe = now_ms() + PROBE_MS;
    d->lost = (ret && ret != -ENOMEM) || waited >= LOST_MS;
}
struct wait {
    uint64_t start, deadline;
};
static struct wait wait_until(uint64_t deadline)
{
    return (struct wait){now_ms(), deadline};
}
/* Waits a little for a job of D, without the lock. False: past the deadline. */
static bool wait_more(struct wait *w, struct device *d)
{
    const uint64_t now = now_ms();
    enter();
    probe(d, now - w->start);
    leave(0);
    if (now >= w->deadline)
        return false;
    const uint64_t left = w->deadline - now;
    WaitForSingleObject(d->event, left < WAKE_MS ? (DWORD)left : WAKE_MS);
    return true;
}
/* Waits for S, which the caller holds, without the lock. */
static int sync_wait_for(const struct sync *s, uint64_t deadline)
{
    struct wait w = wait_until(deadline);
    while (!sync_status(s))
        if (!wait_more(&w, s->fences[0]->device))
            return -ETIME;
    return 0;
}

/* ---- descriptors ---- */
static struct descriptor *descriptor(int fd)
{
    const unsigned i = (unsigned)(fd - FD_BASE);
    return fd >= FD_BASE && i < FDS && descriptors[i].kind != FREE ? &descriptors[i] : NULL;
}
static struct device *device_of(int fd)
{
    struct descriptor *d = descriptor(fd);
    return d && d->kind == DEVICE ? d->device : NULL;
}
/* Takes over CONTENT's references. */
static int descriptor_new(struct descriptor content)
{
    for (unsigned i = 0; i < FDS; i++)
        if (descriptors[i].kind == FREE) {
            descriptors[i] = content;
            if (content.device)
                content.device->refs++;
            return FD_BASE + (int)i;
        }
    return -EMFILE;
}
int pbdrm_is_device(int fd)
{
    enter();
    return leave(device_of(fd) != NULL);
}

/* ---- buffers ---- */
static struct buffer *buffer(struct device *d, uint32_t handle)
{
    return handle < d->buffer_room ? d->buffers[handle] : NULL;
}
static void buffer_put(struct device *d, uint32_t handle)
{
    struct buffer *b = d->buffers[handle];
    if (--b->refs)
        return;
    for (unsigned i = 0; i < b->use_count; i++)
        fence_put(b->uses[i].fence);
    if (b->locks)
        locked -= b->locks, d->kernel->unlock(d->kernel, b->allocation);
    struct pbwddm_bo close_request = {.handle = handle};
    request(d, PBWDDM_ESCAPE_BO_CLOSE, &close_request, sizeof(close_request), NULL, 0, NULL);
    d->buffers[handle] = NULL;
    free(b->uses);
    free(b);
}
static int buffer_add(struct device *d, uint32_t handle, struct buffer form)
{
    struct buffer *b = malloc(sizeof(*b));
    if (b && handle >= d->buffer_room) {
        const unsigned room = handle + 256u;
        struct buffer **grown = realloc(d->buffers, room * sizeof(*grown));
        if (grown) {
            memset(grown + d->buffer_room, 0, (room - d->buffer_room) * sizeof(*grown));
            d->buffers = grown;
            d->buffer_room = room;
        }
    }
    if (!b || handle >= d->buffer_room) {
        struct pbwddm_bo close_request = {.handle = handle};
        request(d, PBWDDM_ESCAPE_BO_CLOSE, &close_request, sizeof(close_request), NULL, 0, NULL);
        free(b);
        return -ENOMEM;
    }
    *b = form;
    b->refs = 1;
    b->open = true;
    d->buffers[handle] = b;
    return 0;
}
/* A descriptor of buffer HANDLE. */
static int buffer_descriptor(struct device *d, uint32_t handle, int *fd)
{
    struct buffer *b = buffer(d, handle);
    const int made =
        b ? descriptor_new((struct descriptor){.kind = BUFFER, .device = d, .handle = handle})
          : -ENOENT;
    if (made < 0)
        return made;
    b->refs++, *fd = made;
    return 0;
}
/* The offsets that mmap gets back are the handles, in pages. */
static uint64_t map_offset(uint32_t handle)
{
    return (uint64_t)handle << 12;
}
static struct use *buffer_uses(struct buffer *b)
{
    unsigned kept = 0;
    for (unsigned i = 0; i < b->use_count; i++)
        if (fence_status(b->uses[i].fence))
            fence_put(b->uses[i].fence);
        else
            b->uses[kept++] = b->uses[i];
    b->use_count = kept;
    return b->uses;
}
/* Room for one more use, made before the job runs. */
static bool buffer_reserve(struct buffer *b)
{
    buffer_uses(b);
    if (b->use_count < b->use_room)
        return true;
    struct use *grown = realloc(b->uses, (b->use_room + 8u) * sizeof(*grown));
    if (!grown)
        return false;
    b->uses = grown;
    b->use_room += 8u;
    return true;
}
/* The jobs whose use of B excludes an access; NULL without memory. */
static struct sync *buffer_sync(struct buffer *b, bool write)
{
    buffer_uses(b);
    struct sync *s = sync_new(b->use_count);
    for (unsigned i = 0; s && i < b->use_count; i++)
        if (write || b->uses[i].write)
            s->fences[s->count++] = fence_get(b->uses[i].fence);
    return s;
}
/* Any running job of D. */
static struct sync *device_sync(struct device *d)
{
    struct sync *s = sync_new(1);
    for (unsigned w = 1; s && !s->count && w < d->words; w++)
        if (d->owner[w] && d->owner[w] != ABANDONED && !d->status[w])
            s->fences[s->count++] = fence_get(d->owner[w]);
    return s;
}
static int bo_create(struct device *d, struct poulsback_bo_create *form)
{
    if (form->flags & POULSBACK_BO_VIEW_2D)
        return -EINVAL; /* no feature bit offers it */
    const uint64_t deadline = now_ms() + ROOM_MS;
    for (;;) {
        struct poulsback_bo_create c = *form;
        int ret = request(d, PBWDDM_ESCAPE_BO_CREATE, &c, sizeof(c), NULL, 0, NULL);
        if (!ret) {
            c.mmap_offset = map_offset(c.handle);
            ret = buffer_add(d, c.handle,
                             (struct buffer){.size = c.size,
                                             .gpu_va = c.gpu_va,
                                             .flags = c.flags & ~POULSBACK_BO_NO_WAIT,
                                             .bo_class = c.bo_class});
            if (!ret)
                *form = c;
            return ret;
        }
        if (ret != -ENOSPC || (form->flags & POULSBACK_BO_NO_WAIT) || now_ms() >= deadline)
            return ret;
        /* the jobs that end give their closed buffers back */
        struct sync *s = device_sync(d);
        if (!s || !s->count) {
            free(s);
            return ret;
        }
        leave(0);
        sync_wait_for(s, deadline);
        enter();
        sync_free(s);
    }
}
static int bo_info(struct device *d, struct poulsback_bo_info *info)
{
    const struct buffer *b = buffer(d, info->handle);
    if (!b)
        return -ENOENT;
    info->flags = b->flags, info->bo_class = b->bo_class;
    info->size = b->size, info->gpu_va = b->gpu_va, info->mmap_offset = map_offset(info->handle);
    info->features = d->features & ~POULSBACK_BO_FEATURE_2D_VIEW;
    return 0;
}
static void code_fix(void *data, const uint32_t *at)
{
    ((struct poulsback_bo_code_write *)data)->data = at[0];
}
static int code_write(struct device *d, struct poulsback_bo_code_write *all)
{
    for (uint64_t done = 0; done < all->size;) {
        const uint64_t left = all->size - done;
        struct poulsback_bo_code_write w = *all;
        const struct part code = {(const char *)(uintptr_t)all->data + done,
                                  left < CODE_CHUNK ? (size_t)left : CODE_CHUNK};
        w.offset += done, w.size = code.bytes;
        const int ret = request(d, PBWDDM_ESCAPE_CODE_WRITE, &w, sizeof(w), &code, 1, code_fix);
        if (ret) {
            all->refused_offset = w.refused_offset, all->refused_word = w.refused_word;
            return ret;
        }
        done += code.bytes;
    }
    return 0;
}

void *pbdrm_map(int fd, size_t size, uint64_t offset)
{
    int ret = -EBADF;
    void *map = MAP_FAILED;
    enter();
    struct device *d = device_of(fd);
    const uint32_t handle = (uint32_t)(offset >> 12);
    struct buffer *b = d ? buffer(d, handle) : NULL;
    if (b) {
        ret = size > b->size ? -EINVAL : 0;
        if (!ret && b->allocation && !b->locks)
            b->map = d->kernel->lock(d->kernel, b->allocation);
        else if (!ret && !b->map) {
            struct pbwddm_bo m = {.handle = handle};
            ret = request(d, PBWDDM_ESCAPE_BO_MAP, &m, sizeof(m), NULL, 0, NULL);
            b->map = (void *)(uintptr_t)m.address;
        }
        if (!ret && !b->map)
            ret = -ENOMEM;
        if (!ret)
            map = b->map, b->locks += b->allocation != 0, locked += b->allocation != 0;
    }
    leave(0);
    if (ret)
        errno = -ret;
    return map;
}
/* The miniport's mapping stays until the buffer goes, so that the next mmap costs nothing. */
int pbdrm_unmap(void *address, size_t size)
{
    (void)size;
    enter();
    for (unsigned i = 0; locked && i < FDS; i++) {
        struct device *d = descriptors[i].kind == DEVICE ? descriptors[i].device : NULL;
        for (unsigned h = 0; d && h < d->buffer_room; h++) {
            struct buffer *b = d->buffers[h];
            if (!b || !b->locks || b->map != address)
                continue;
            locked--;
            if (!--b->locks) {
                d->kernel->unlock(d->kernel, b->allocation);
                b->map = NULL;
            }
            return leave(0);
        }
    }
    return leave(0);
}

/* ---- jobs ---- */
static struct fence **syncobj(struct device *d, uint32_t handle)
{
    return handle && handle <= d->syncobj_room && d->syncobjs[handle - 1] ? &d->syncobjs[handle - 1]
                                                                          : NULL;
}
static int syncobj_create(struct device *d, bool ended, uint32_t *handle)
{
    unsigned i = 0;
    while (i < d->syncobj_room && d->syncobjs[i])
        i++;
    if (i == d->syncobj_room) {
        struct fence **grown = realloc(d->syncobjs, (i + 64u) * sizeof(*grown));
        if (!grown)
            return -ENOMEM;
        memset(grown + i, 0, 64u * sizeof(*grown));
        d->syncobjs = grown;
        d->syncobj_room = i + 64u;
    }
    d->syncobjs[i] = ended ? SIGNALED : NO_FENCE;
    *handle = i + 1;
    return 0;
}
static void submit_fix(void *data, const uint32_t *at)
{
    struct poulsback_submit *s = data;
    s->bos = at[0], s->ta_regs = at[1], s->raster_regs = at[2];
}
static void submit_2d_fix(void *data, const uint32_t *at)
{
    struct poulsback_submit_2d *s = data;
    s->bos = at[0], s->surfaces = at[1], s->ops = at[2];
}
/* dxgkrnl orders the SGX's jobs and the decoder's unit its own, but nothing one after the other: a
 * job first waits for the other engine's on its buffers. Without the lock while it waits. */
static int engine_wait(struct device *d, bool video, const struct poulsback_submit_bo *bos,
                       const bool *written, unsigned count)
{
    struct sync *s = sync_new(1);
    if (!s)
        return -ENOMEM;
    for (unsigned i = 0, u = 0; i < count;) {
        const struct buffer *b = buffer(d, bos[i].handle);
        if (!b || u >= b->use_count) {
            i++, u = 0;
            continue;
        }
        const struct use use = b->uses[u++];
        if (use.fence->video == video || !(use.write || written[i]) || fence_status(use.fence))
            continue;
        s->fences[0] = fence_get(use.fence), s->count = 1;
        leave(0);
        sync_wait_for(s, UINT64_MAX);
        enter();
        fence_put(s->fences[0]), s->count = 0;
        u = 0; /* the uses may be others now */
    }
    sync_free(s);
    return 0;
}
static void video_fix(void *data, const uint32_t *at)
{
    ((struct poulsback_video_submit *)data)->bos = at[0];
}
/* Has the miniport check JOB and then runs it. ALLOCATIONS name the shared surfaces among its
 * buffers. A job that could not be started is taken back, so nothing is queued on an error. A
 * picture for the video decoder names none, and its check starts it. */
static int submit(struct device *d, unsigned op, void *job, size_t bytes, uint32_t *out_syncobj,
                  const struct part parts[3], void (*fix)(void *, const uint32_t *),
                  const struct poulsback_submit_bo *bos, const bool *written, unsigned count)
{
    unsigned allocations[POULSBACK_SUBMIT_MAX_BOS];
    bool stores[POULSBACK_SUBMIT_MAX_BOS];
    const bool video = op == PBWDDM_ESCAPE_VIDEO_SUBMIT;
    unsigned surfaces = 0;
    int ret = engine_wait(d, video, bos, written, count);
    if (ret)
        return ret;
    struct fence **out = syncobj(d, *out_syncobj);
    if (!out)
        return -ENOENT;
    if (d->lost)
        return -EIO;
    for (unsigned i = 0; i < count; i++) {
        struct buffer *b = buffer(d, bos[i].handle);
        if (!b)
            return -ENOENT;
        if (video && b->allocation)
            return -EINVAL;
        if (!buffer_reserve(b))
            return -ENOMEM;
        if (b->allocation)
            stores[surfaces] = written[i], allocations[surfaces++] = b->allocation;
    }
    struct fence *f = fence_new(d, &ret);
    if (!f)
        return ret;
    f->video = video;
    /* the miniport writes its command word over the job's structure */
    struct {
        union {
            struct poulsback_submit draw;
            struct poulsback_submit_2d copy;
            struct poulsback_video_submit picture;
        };
        struct pbwddm_command run;
    } r = {0};
    _Static_assert(offsetof(__typeof__(r), run) == PBWDDM_SUBMIT_BYTES, "the interface's place");
    memcpy(&r, job, bytes);
    *(uint32_t *)((char *)&r + ((char *)out_syncobj - (char *)job)) = f->word;
    /* No other command of D may come between the two: an empty one ends the jobs submitted before
     * it that no RUN took (sgx_jobs_forgotten). */
    ret = request(d, op, &r, video ? bytes : sizeof(r), parts, video ? 1 : 3, fix);
    if (!ret && !video && (ret = d->kernel->run(d->kernel, &r.run, allocations, stores, surfaces)))
        request(d, PBWDDM_ESCAPE_CANCEL, &r.run, sizeof(r.run), NULL, 0, NULL);
    if (ret) {
        d->owner[f->word] = NULL; /* no job will ever write there */
        free(f);
        d->refs--;
        return ret;
    }
    for (unsigned i = 0; i < count; i++) {
        struct buffer *b = buffer(d, bos[i].handle);
        b->uses[b->use_count++] = (struct use){fence_get(f), written[i]};
    }
    fence_put(*out);
    *out = f;
    d->probe = now_ms() + PROBE_MS;
    return 0;
}
static int submit_3d(struct device *d, struct poulsback_submit *s)
{
    const struct poulsback_submit_bo *bos = (void *)(uintptr_t)s->bos;
    bool written[POULSBACK_SUBMIT_MAX_BOS];
    if (s->in_syncobj || s->bo_count > POULSBACK_SUBMIT_MAX_BOS ||
        s->ta_reg_count > POULSBACK_SUBMIT_MAX_REGS ||
        s->raster_reg_count > POULSBACK_SUBMIT_MAX_REGS)
        return -EINVAL;
    for (unsigned i = 0; i < s->bo_count; i++)
        written[i] = bos[i].flags & POULSBACK_SUBMIT_BO_WRITE;
    const struct part parts[3] = {
        {bos, s->bo_count * sizeof(*bos)},
        {(void *)(uintptr_t)s->ta_regs, s->ta_reg_count * sizeof(struct poulsback_submit_reg)},
        {(void *)(uintptr_t)s->raster_regs,
         s->raster_reg_count * sizeof(struct poulsback_submit_reg)}};
    return submit(d, PBWDDM_ESCAPE_SUBMIT, s, sizeof(*s), &s->out_syncobj, parts, submit_fix, bos,
                  written, s->bo_count);
}
static int submit_2d(struct device *d, struct poulsback_submit_2d *s)
{
    const struct poulsback_submit_bo *bos = (void *)(uintptr_t)s->bos;
    const struct poulsback_2d_surface *surfaces = (void *)(uintptr_t)s->surfaces;
    const struct poulsback_2d_op *ops = (void *)(uintptr_t)s->ops;
    bool written[POULSBACK_SUBMIT_MAX_BOS] = {0};
    if (s->in_syncobj || s->bo_count > POULSBACK_2D_MAX_BOS ||
        s->surface_count > POULSBACK_2D_MAX_SURFACES || s->op_count > POULSBACK_2D_MAX_OPS)
        return -EINVAL;
    for (unsigned i = 0; i < s->op_count; i++) {
        if (ops[i].dst >= s->surface_count || surfaces[ops[i].dst].bo >= s->bo_count)
            return -EINVAL;
        written[surfaces[ops[i].dst].bo] = true;
    }
    const struct part parts[3] = {{bos, s->bo_count * sizeof(*bos)},
                                  {surfaces, s->surface_count * sizeof(*surfaces)},
                                  {ops, s->op_count * sizeof(*ops)}};
    return submit(d, PBWDDM_ESCAPE_SUBMIT_2D, s, sizeof(*s), &s->out_syncobj, parts, submit_2d_fix,
                  bos, written, s->bo_count);
}
static int submit_video(struct device *d, struct poulsback_video_submit *s)
{
    const struct poulsback_submit_bo *bos = (void *)(uintptr_t)s->bos;
    bool written[POULSBACK_SUBMIT_MAX_BOS];
    if (s->in_syncobj || s->bo_count > POULSBACK_SUBMIT_MAX_BOS)
        return -EINVAL;
    for (unsigned i = 0; i < s->bo_count; i++)
        written[i] = bos[i].flags & POULSBACK_VIDEO_BO_WRITE;
    const struct part parts[3] = {{bos, s->bo_count * sizeof(*bos)}};
    return submit(d, PBWDDM_ESCAPE_VIDEO_SUBMIT, s, sizeof(*s), &s->out_syncobj, parts, video_fix,
                  bos, written, s->bo_count);
}
_Static_assert(sizeof(struct poulsback_video_bo) == sizeof(struct poulsback_submit_bo) &&
                   offsetof(struct poulsback_video_bo, flags) ==
                       offsetof(struct poulsback_submit_bo, flags),
               "one form of a job's buffers");

/* ---- the calls ---- */
static int syncobj_wait(struct device *d, const struct drm_syncobj_wait *w)
{
    const uint32_t *handles = (void *)(uintptr_t)w->handles;
    struct sync *s = sync_new(w->count_handles);
    if (!s)
        return -ENOMEM;
    for (unsigned i = 0; i < w->count_handles; i++) {
        struct fence **f = syncobj(d, handles[i]);
        if (!f || *f == NO_FENCE) {
            sync_free(s);
            return f ? -EINVAL : -ENOENT;
        }
        if (*f != SIGNALED)
            s->fences[s->count++] = fence_get(*f);
    }
    /* absolute, by the callers' CLOCK_MONOTONIC; one that is over asks for the state */
    uint64_t deadline = w->timeout_nsec == INT64_MAX ? UINT64_MAX : 0;
    if (w->timeout_nsec > 0 && !deadline) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        const int64_t left = w->timeout_nsec - (now.tv_sec * INT64_C(1000000000) + now.tv_nsec);
        deadline = left > 0 ? now_ms() + (uint64_t)(left + 999999) / 1000000u : 0;
    }
    leave(0);
    const int ret = sync_wait_for(s, deadline);
    enter();
    sync_free(s);
    return ret;
}
static int device_call(struct device *d, unsigned long call, void *data)
{
    switch (call) {
    case DRM_IOCTL_PB_BO_CREATE:
        return bo_create(d, data);
    case DRM_IOCTL_PB_BO_INFO:
        return bo_info(d, data);
    case DRM_IOCTL_PB_BO_CODE_WRITE:
        return code_write(d, data);
    case DRM_IOCTL_GEM_CLOSE: {
        const uint32_t handle = ((const struct drm_gem_close *)data)->handle;
        struct buffer *b = buffer(d, handle);
        if (!b || !b->open)
            return -EINVAL;
        b->open = false;
        buffer_put(d, handle);
        return 0;
    }
    case DRM_IOCTL_PB_CONTEXT_CREATE:
        return request(d, PBWDDM_ESCAPE_CONTEXT, data, sizeof(struct poulsback_context_create),
                       NULL, 0, NULL);
    case DRM_IOCTL_PB_CONTEXT_DESTROY:
        return request(d, PBWDDM_ESCAPE_CONTEXT_END, data, sizeof(struct poulsback_context_destroy),
                       NULL, 0, NULL);
    case DRM_IOCTL_PB_SUBMIT:
        return submit_3d(d, data);
    case DRM_IOCTL_PB_SUBMIT_2D:
        return submit_2d(d, data);
    case DRM_IOCTL_PB_DISPLAY_INFO: /* the display is the miniport's: no mode to match */
        return 0;
    case DRM_IOCTL_SYNCOBJ_CREATE:
        return syncobj_create(
            d, ((struct drm_syncobj_create *)data)->flags & DRM_SYNCOBJ_CREATE_SIGNALED,
            &((struct drm_syncobj_create *)data)->handle);
    case DRM_IOCTL_SYNCOBJ_DESTROY: {
        struct fence **f = syncobj(d, ((const struct drm_syncobj_destroy *)data)->handle);
        if (!f)
            return -EINVAL;
        fence_put(*f);
        *f = NULL;
        return 0;
    }
    case DRM_IOCTL_SYNCOBJ_WAIT:
        return syncobj_wait(d, data);
    case DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD: {
        struct drm_syncobj_handle *h = data;
        struct fence **f = syncobj(d, h->handle);
        struct sync *s = f && *f != NO_FENCE ? sync_new(1) : NULL;
        if (!s)
            return f ? -EINVAL : -ENOENT;
        if (*f != SIGNALED)
            s->fences[s->count++] = fence_get(*f);
        const int fd = descriptor_new((struct descriptor){.kind = SYNC, .sync = s});
        if (fd < 0)
            sync_free(s);
        else
            h->fd = fd;
        return fd < 0 ? fd : 0;
    }
    case DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE: { /* a sync file of one job into a sync object */
        const struct drm_syncobj_handle *h = data;
        struct fence **f = syncobj(d, h->handle);
        const struct descriptor *at = descriptor(h->fd);
        if (!f || !at || at->kind != SYNC || at->sync->count > 1)
            return f ? -EINVAL : -ENOENT;
        struct fence *old = *f;
        *f = at->sync->count ? fence_get(at->sync->fences[0]) : SIGNALED;
        fence_put(old);
        return 0;
    }
    case DRM_IOCTL_PRIME_HANDLE_TO_FD:
        return buffer_descriptor(d, ((struct drm_prime_handle *)data)->handle,
                                 &((struct drm_prime_handle *)data)->fd);
    case DRM_IOCTL_PB_VIDEO_INFO:
        return request(d, PBWDDM_ESCAPE_VIDEO_INFO, data, sizeof(struct poulsback_video_info), NULL,
                       0, NULL);
    case DRM_IOCTL_PB_VIDEO_SUBMIT:
        return submit_video(d, data);
    default:
        return -ENOTTY;
    }
}
static int buffer_call(const struct descriptor *at, unsigned long call, void *data)
{
    struct buffer *b = buffer(at->device, at->handle);
    if (call == DMA_BUF_IOCTL_EXPORT_SYNC_FILE) {
        struct dma_buf_export_sync_file *x = data;
        struct sync *s = buffer_sync(b, x->flags & DMA_BUF_SYNC_WRITE);
        if (!s)
            return -ENOMEM;
        const int fd = descriptor_new((struct descriptor){.kind = SYNC, .sync = s});
        if (fd < 0)
            sync_free(s);
        else
            x->fd = fd;
        return fd < 0 ? fd : 0;
    }
    if (call == DMA_BUF_IOCTL_SYNC) {
        const uint64_t flags = ((const struct dma_buf_sync *)data)->flags;
        struct sync *s =
            flags & DMA_BUF_SYNC_END ? NULL : buffer_sync(b, flags & DMA_BUF_SYNC_WRITE);
        if (!s)
            return flags & DMA_BUF_SYNC_END ? 0 : -ENOMEM;
        leave(0);
        const int ret = sync_wait_for(s, UINT64_MAX);
        enter();
        sync_free(s);
        return ret;
    }
    return -ENOTTY;
}
int pbdrm_ioctl(int fd, unsigned long call, void *data)
{
    int ret = -EBADF;
    enter();
    const struct descriptor *at = descriptor(fd);
    if (at && at->kind == DEVICE)
        ret = device_call(at->device, call, data);
    else if (at && at->kind == BUFFER)
        ret = buffer_call(at, call, data);
    else if (at && at->kind == SYNC && call == SYNC_IOC_FILE_INFO) {
        if (!sync_status(at->sync))
            probe(at->sync->fences[0]->device, 0); /* a client that only polls never waits */
        ret = 0, *(struct sync_file_info *)data =
                     (struct sync_file_info){.status = sync_status(at->sync),
                                             .num_fences = at->sync->count ? at->sync->count : 1u};
    }
    leave(0);
    return answer(ret);
}
int drmIoctl(int fd, unsigned long call, void *data)
{
    return pbdrm_ioctl(fd, call, data);
}
int pbdrm_poll(struct pollfd *fds, unsigned count, int timeout_ms)
{
    struct wait w = wait_until(timeout_ms < 0 ? UINT64_MAX : now_ms() + (unsigned)timeout_ms);
    for (;;) {
        int ready = 0;
        struct device *running = NULL;
        enter();
        for (unsigned i = 0; i < count; i++) {
            const struct descriptor *at = descriptor(fds[i].fd);
            fds[i].revents = !at || at->kind != SYNC ? POLLNVAL
                             : sync_status(at->sync) ? POLLIN
                                                     : 0;
            ready += fds[i].revents != 0;
            if (!fds[i].revents)
                running = at->sync->fences[0]->device;
        }
        leave(0);
        if (ready || !running || !wait_more(&w, running))
            return ready;
    }
}
int pbdrm_open(const char *path, int flags, ...)
{
    int fd;
    if (!strcmp(path, "/dev/null")) {
        enter();
        return answer(leave(descriptor_new((struct descriptor){.kind = RESERVED})));
    }
    /* Another file of the device would be another address space; the driver's screen is the only
     * user of this one, so it shares it. */
    if (sscanf(path, "/proc/self/fd/%d", &fd) == 1)
        return pbdrm_duplicate(fd, F_DUPFD_CLOEXEC, 0);
    va_list arguments;
    va_start(arguments, flags);
    const int mode = flags & O_CREAT ? va_arg(arguments, int) : 0;
    va_end(arguments);
    return _open(path, flags, mode & (_S_IREAD | _S_IWRITE));
}
int pbdrm_close(int fd)
{
    if (fd < FD_BASE)
        return _close(fd);
    enter();
    struct descriptor *at = descriptor(fd);
    if (!at)
        return answer(leave(-EBADF));
    const struct descriptor old = *at;
    at->kind = FREE;
    if (old.kind == SYNC)
        sync_free(old.sync);
    if (old.kind == BUFFER)
        buffer_put(old.device, old.handle);
    if (old.device)
        device_put(old.device);
    return leave(0);
}
int pbdrm_duplicate(int fd, int command, int from)
{
    (void)from;
    if (command != F_DUPFD_CLOEXEC)
        return answer(-EINVAL);
    enter();
    const struct descriptor *at = descriptor(fd);
    if (!at)
        return answer(leave(-EBADF));
    struct descriptor copy = *at;
    if (at->kind == SYNC) {
        copy.sync = sync_new(at->sync->count);
        if (!copy.sync)
            return answer(leave(-ENOMEM));
        for (unsigned i = 0; i < at->sync->count; i++)
            copy.sync->fences[copy.sync->count++] = fence_get(at->sync->fences[i]);
    }
    const int copied = descriptor_new(copy);
    if (copied < 0 && copy.kind == SYNC)
        sync_free(copy.sync);
    else if (copied >= 0 && copy.kind == BUFFER)
        buffer(copy.device, copy.handle)->refs++;
    return answer(leave(copied));
}
int drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags, int *prime)
{
    int ret = -EBADF;
    (void)flags;
    enter();
    struct device *d = device_of(fd);
    if (d)
        ret = buffer_descriptor(d, handle, prime);
    return answer(leave(ret));
}
/* A buffer has one handle in a file: an open one's comes back, a closed one's opens again. */
int drmPrimeFDToHandle(int fd, int prime, uint32_t *handle)
{
    int ret = -EBADF;
    enter();
    struct device *d = device_of(fd);
    const struct descriptor *at = descriptor(prime);
    if (d && at && at->kind == BUFFER) {
        struct buffer *b = buffer(d, at->handle);
        ret = at->device == d ? 0 : -EINVAL;
        if (!ret && !b->open)
            b->open = true, b->refs++;
        if (!ret)
            *handle = at->handle;
    }
    return answer(leave(ret));
}
drmVersionPtr drmGetVersion(int fd)
{
    static char name[] = "poulsback";
    static drmVersion version = {sizeof(name) - 1, name};
    return pbdrm_is_device(fd) ? &version : NULL;
}
void drmFreeVersion(drmVersionPtr version)
{
    (void)version;
}
int drmGetNodeTypeFromFd(int fd)
{
    return pbdrm_is_device(fd) ? DRM_NODE_RENDER : -1;
}
int drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *out)
{
    struct found {
        drmDevice device;
        drmPciBusInfo bus;
        drmPciDeviceInfo info;
    } *f = calloc(1, sizeof(*f));
    int ret = f ? -EBADF : -ENOMEM;
    (void)flags;
    enter();
    const struct device *d = f ? device_of(fd) : NULL;
    if (d) {
        f->bus.dev = 2; /* the Poulsbo graphics function, 00:02.0 */
        f->info = (drmPciDeviceInfo){0x8086, d->kernel->pci_device};
        f->device =
            (drmDevice){.bustype = DRM_BUS_PCI, .businfo.pci = &f->bus, .deviceinfo.pci = &f->info};
        *out = &f->device;
        ret = 0;
    }
    leave(0);
    if (ret)
        free(f);
    return ret;
}
void drmFreeDevice(drmDevicePtr *device)
{
    free(*device);
    *device = NULL;
}

int pbdrm_device(struct pbdrm_kernel *kernel)
{
    struct device *d = calloc(1, sizeof(*d));
    if (!d)
        return -ENOMEM;
    d->kernel = kernel;
    d->event = CreateEventW(NULL, FALSE, FALSE, NULL);
    struct pbwddm_open o = {.event = (unsigned)(uintptr_t)d->event};
    int ret = !d->event        ? -ENOMEM
              : kernel->escape ? request(d, PBWDDM_ESCAPE_OPEN, &o, sizeof(o), NULL, 0, NULL)
                               : 0;
    if (!ret) {
        d->status = (const volatile LONG *)(uintptr_t)o.status;
        d->words = o.words;
        d->features = o.features;
        d->owner = calloc(o.words + 1u, sizeof(*d->owner));
        ret = d->owner ? 0 : -ENOMEM;
    }
    if (!ret) {
        enter();
        ret = leave(descriptor_new((struct descriptor){.kind = DEVICE, .device = d}));
    }
    if (ret < 0) {
        if (d->event)
            CloseHandle(d->event);
        free(d->owner);
        free(d);
    }
    return ret;
}
int pbdrm_surface(int fd, unsigned allocation)
{
    int ret = -EBADF;
    enter();
    struct device *d = device_of(fd);
    struct pbwddm_bo s = {.allocation = allocation};
    if (d)
        ret = request(d, PBWDDM_ESCAPE_SURFACE, &s, sizeof(s), NULL, 0, NULL);
    if (!ret)
        ret = buffer_add(d, s.handle,
                         (struct buffer){.size = s.size,
                                         .gpu_va = s.gpu_va,
                                         .flags = POULSBACK_BO_CPU_WC,
                                         .bo_class = s.bo_class,
                                         .allocation = allocation});
    if (!ret) { /* the descriptor alone holds it */
        ret = descriptor_new((struct descriptor){.kind = BUFFER, .device = d, .handle = s.handle});
        buffer(d, s.handle)->open = false;
        if (ret < 0)
            buffer_put(d, s.handle);
    }
    return leave(ret);
}
