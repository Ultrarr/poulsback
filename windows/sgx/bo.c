// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* Buffers, in place of kernel/gem/poulsback_bo.c. Each belongs to one client, so it has one
 * mapping; what clients share is a surface under a buffer of each. */
#include "client.h"
#include "poulsback_bo.h"
#include "poulsback_bo_use.h"
#include "poulsback_code_check.h"
#include "poulsback_colour.h"
#include "poulsback_errsite.h"
#include "poulsback_file.h"
#include "poulsback_video.h"
#include "poulsback_vm_layout.h"
#include "vm.h"

/* The backing of buffers and scenes: 256 MiB, at most a third of the memory. */
#define TOTAL_BYTES (256ull << 20)
/* How long a scene waits for the storage of jobs that end: the engine's job timeout. */
#define RECLAIM_MS 2000u
/* Between the lines of the log that a new buffer writes. */
#define REPORT_NS (60000ull * NSEC_PER_MSEC)

struct sgx_buffer {
    struct drm_gem_object base; /* references: the handle and the jobs */
    struct os_pages *pages;     /* its own, or NULL over a surface */
    struct sgx_surface *surface;
    struct list_head on_surface;
    struct poulsback_vm *vm; /* the jobs of the mapping and the client hold it */
    struct drm_mm_node node;
    struct mutex lock; /* the mapping's use */
    struct poulsback_bo_use use;
    u32 flags, vm_class;
    void *view; /* in the client's process, until the handle closes */
    u32 kept;   /* references that a lost job or a mapping of its space never drops */
    struct list_head on_kept;
};
struct sgx_surface {
    u32 count;
    bool cached, placed;
    struct dma_resv resv;
    struct list_head buffers;
    struct page *page[]; /* each the void page while not placed */
};
#define to_buffer(obj) container_of(obj, struct sgx_buffer, base)

static DEFINE_MUTEX(account_lock);
static u64 used_bytes, peak_bytes;
static u64 reported_at; /* os_now */
static u32 uncharges, refusals;
/* Buffers with kept references whose own pages the core may still read. */
static LIST_HEAD(kept_buffers);
static u64 kept_bytes;
static DECLARE_WAIT_QUEUE_HEAD(released);
/* Surfaces, their buffers and the jobs that run on them. */
static DEFINE_MUTEX(surfaces_lock);
/* What a surface shows while it has no pages: zeros, or what a stray job left there. */
static struct page *void_page;

/* ---- storage ---- */
static bool charge(u64 bytes, u32 *seen)
{
    const u64 limit = min(TOTAL_BYTES, div_u64(os_memory(), 3));
    bool fits;

    mutex_lock(&account_lock);
    *seen = uncharges;
    fits = used_bytes + bytes <= limit;
    if (fits) {
        used_bytes += bytes;
        peak_bytes = max(peak_bytes, used_bytes);
    }
    mutex_unlock(&account_lock);
    return fits;
}

int poulsback_bo_charge(u64 bytes)
{
    const u64 end = os_now() + (u64)RECLAIM_MS * NSEC_PER_MSEC;
    u32 seen;

    while (!charge(bytes, &seen)) {
        const u64 now = os_now();

        if (now >= end || poulsback_vm_frozen() ||
            !wait_event_timeout(released, READ_ONCE(uncharges) != seen || poulsback_vm_frozen(),
                                div_u64(end - now, NSEC_PER_MSEC) + 1u)) {
            mutex_lock(&account_lock);
            refusals++;
            mutex_unlock(&account_lock);
            return POULSBACK_ERRSITE(-ENOSPC);
        }
    }
    return 0;
}

void poulsback_bo_uncharge(u64 bytes)
{
    mutex_lock(&account_lock);
    used_bytes -= bytes;
    uncharges++;
    mutex_unlock(&account_lock);
    wake_up_all(&released);
}

/* The wait above does not ask who holds the storage. */
void poulsback_bo_scene_jobs_only(u64 bytes, bool only)
{
    (void)bytes, (void)only;
}

void poulsback_bo_freeze(void)
{
    poulsback_vm_freeze();
    wake_up_all(&released);
}

u64 poulsback_bo_held_bytes(void)
{
    u64 bytes;

    mutex_lock(&account_lock);
    bytes = kept_bytes;
    mutex_unlock(&account_lock);
    return bytes;
}

struct page **poulsback_colour_alloc_pages(enum poulsback_colour_class cls, u32 count, gfp_t gfp)
{
    struct page **pages = kcalloc(count, sizeof(struct page *), gfp);

    (void)cls;
    for (u32 i = 0; pages && i < count; i++) {
        pages[i] = alloc_page(gfp);
        if (!pages[i]) {
            poulsback_colour_free_pages(pages, i);
            return NULL;
        }
    }
    return pages;
}

void poulsback_colour_free_pages(struct page **pages, u32 count)
{
    while (count)
        __free_page(pages[--count]);
    kfree(pages);
}

/* ---- buffers ---- */
/* One of the references, the caller's or a new one, stays for good. */
static void keep(struct sgx_buffer *b)
{
    mutex_lock(&account_lock);
    if (!b->kept++ && b->pages) {
        kept_bytes += b->base.size;
        list_add_tail(&b->on_kept, &kept_buffers);
    }
    mutex_unlock(&account_lock);
}

/* Takes one off the list that has only kept references, or NULL. */
static struct sgx_buffer *kept_take(void)
{
    struct sgx_buffer *b, *found = NULL;

    mutex_lock(&account_lock);
    list_for_each_entry(b, &kept_buffers, on_kept)
    {
        if (kref_read(&b->base.refcount) == b->kept) {
            found = b;
            list_del(&b->on_kept);
            kept_bytes -= b->base.size;
            break;
        }
    }
    mutex_unlock(&account_lock);
    return found;
}

/* The buffer itself stays: the held space has its mapping, and a lost job names it. */
bool sgx_buffers_let_go(void)
{
    struct sgx_buffer *b;
    bool any = false;

    while ((b = kept_take()) != NULL) {
        /* Asked after the buffer was kept, so of the loss that kept it. */
        if (poulsback_video_held(&sgx_device) || !sgx_lets_go()) {
            mutex_lock(&account_lock);
            list_add_tail(&b->on_kept, &kept_buffers);
            kept_bytes += b->base.size;
            mutex_unlock(&account_lock);
            break;
        }
        os_pages_free(b->pages);
        b->pages = NULL;
        poulsback_bo_uncharge(b->base.size);
        any = true;
    }
    return any;
}

void sgx_memory_report(const char *when)
{
    u32 maps, spaces;
    u64 used, kept, peak, bytes;

    poulsback_vm_kept(&maps, &bytes, &spaces);
    mutex_lock(&account_lock);
    used = used_bytes, kept = kept_bytes, peak = peak_bytes;
    reported_at = os_now();
    mutex_unlock(&account_lock);
    drm_info(&sgx_device,
             "memory at %s: %u KiB used, %u KiB of it kept for lost jobs, peak %u KiB, %u refused, "
             "%u mappings kept\n",
             when, (u32)(used >> 10), (u32)(kept >> 10), (u32)(peak >> 10), refusals, maps);
}

/* With B->lock, the mapping having lost its last user. A failure keeps the buffer for good. */
static void unmap(struct sgx_buffer *b)
{
    if (poulsback_vm_unmap(b->vm, &b->node))
        return;
    b->use.kept = 1;
    kref_get(&b->base.refcount);
    keep(b);
}

static void buffer_free(struct kref *k)
{
    struct sgx_buffer *b = to_buffer(container_of(k, struct drm_gem_object, refcount));

    if (b->surface) {
        mutex_lock(&surfaces_lock);
        list_del(&b->on_surface);
        mutex_unlock(&surfaces_lock);
    }
    if (b->pages) {
        os_pages_free(b->pages);
        poulsback_bo_uncharge(b->base.size);
    }
    dma_resv_fini(&b->base.own);
    kfree(b);
}

static struct sgx_buffer *buffer_new(struct sgx_client *c, u64 size, u32 vm_class, u32 flags)
{
    struct sgx_buffer *b = kzalloc(sizeof(*b), GFP_KERNEL);

    if (!b)
        return NULL;
    kref_init(&b->base.refcount);
    b->base.size = (size_t)size;
    b->base.resv = &b->base.own;
    b->vm = poulsback_file_vm(&c->file);
    b->vm_class = vm_class;
    b->flags = flags;
    return b;
}

/* Maps PAGES and gives the buffer its handle; else the buffer is gone and *RET says why. */
static u32 buffer_publish(struct sgx_client *c, struct sgx_buffer *b, struct page **pages,
                          u64 alignment, int *ret)
{
    const bool snooped = !(b->flags & POULSBACK_BO_CPU_WC);

    *ret = poulsback_vm_map(b->vm, b->vm_class, alignment, pages, (u32)(b->base.size >> PAGE_SHIFT),
                            snooped, &b->node);
    if (*ret) {
        if (drm_mm_node_allocated(&b->node))
            keep(b); /* half a map that could not be undone */
        else
            kref_put(&b->base.refcount, buffer_free);
        return 0;
    }
    b->use.handles = 1;
    mutex_lock(&c->lock);
    *ret = idr_alloc(&c->buffers, b, 1, 0, GFP_KERNEL);
    mutex_unlock(&c->lock);
    if (*ret > 0) {
        const u32 handle = (u32)*ret;

        *ret = 0;
        return handle;
    }
    unmap(b);
    kref_put(&b->base.refcount, buffer_free);
    return 0;
}

int sgx_buffer_create(struct sgx_client *c, struct poulsback_bo_create *args)
{
    struct sgx_buffer *b;
    struct page **pages;
    u64 size, alignment;
    u32 seen, count;
    int ret;

    if (args->abi != POULSBACK_BO_ABI ||
        (args->flags & ~(POULSBACK_BO_CPU_WC | POULSBACK_BO_SCANOUT | POULSBACK_BO_NO_WAIT)) ||
        args->handle || args->gpu_va || args->mmap_offset ||
        !poulsback_reserved_clear(args->reserved, ARRAY_SIZE(args->reserved)))
        return POULSBACK_REFUSE(-EINVAL);
    switch (poulsback_vm_check_bo(args->bo_class, args->size, &size, &alignment)) {
    case POULSBACK_VM_OK:
        break;
    case POULSBACK_VM_TOO_BIG:
        return POULSBACK_REFUSE(-E2BIG);
    default:
        return POULSBACK_REFUSE(-EINVAL);
    }
    /* Whether the instruction fetch snoops is not measured; the display does not. */
    if (!(args->flags & POULSBACK_BO_CPU_WC) &&
        (args->bo_class == POULSBACK_VM_CODE || (args->flags & POULSBACK_BO_SCANOUT)))
        return POULSBACK_REFUSE(-EINVAL);
    if (poulsback_vm_held(poulsback_file_vm(&c->file)))
        return POULSBACK_ERRSITE(-EIO);
    if (!charge(size, &seen) && !(sgx_buffers_let_go() && charge(size, &seen))) {
        mutex_lock(&account_lock);
        refusals++;
        mutex_unlock(&account_lock);
        return POULSBACK_REFUSE(-ENOSPC); /* the user-mode side waits */
    }
    b = buffer_new(c, size, args->bo_class, args->flags & ~POULSBACK_BO_NO_WAIT);
    if (!b) {
        poulsback_bo_uncharge(size);
        return -ENOMEM;
    }
    count = (u32)(size >> PAGE_SHIFT);
    b->pages = os_pages_alloc(count, b->flags & POULSBACK_BO_CPU_WC);
    pages = b->pages ? kcalloc(count, sizeof(struct page *), GFP_KERNEL) : NULL;
    if (!pages) {
        if (!b->pages)
            poulsback_bo_uncharge(size);
        kref_put(&b->base.refcount, buffer_free);
        return -ENOMEM;
    }
    for (u32 i = 0; i < count; i++)
        pages[i] = kpi_page_at(os_pages_physical(b->pages, i));
    args->handle = buffer_publish(c, b, pages, alignment, &ret);
    kfree(pages);
    if (!ret) {
        args->gpu_va = b->node.start;
        args->size = size;
        if (os_now() - READ_ONCE(reported_at) >= REPORT_NS)
            sgx_memory_report("a new buffer");
    }
    return ret;
}

/* The table's entry goes, or NULL. */
static struct sgx_buffer *buffer_take(struct sgx_client *c, u32 handle)
{
    struct sgx_buffer *b;

    mutex_lock(&c->lock);
    b = idr_remove(&c->buffers, handle);
    mutex_unlock(&c->lock);
    return b;
}

static void buffer_close(struct sgx_buffer *b)
{
    if (b->view)
        os_pages_unmap(b->pages, b->view);
    mutex_lock(&b->lock);
    if (poulsback_bo_use_close(&b->use))
        unmap(b);
    mutex_unlock(&b->lock);
    kref_put(&b->base.refcount, buffer_free);
}

int sgx_buffer_close(struct sgx_client *c, u32 handle)
{
    struct sgx_buffer *b = buffer_take(c, handle);

    if (!b)
        return POULSBACK_REFUSE(-ENOENT);
    buffer_close(b);
    return 0;
}

void sgx_buffers_close(struct sgx_client *c)
{
    for (u32 i = 0; i < c->buffers.room; i++) {
        struct sgx_buffer *b = buffer_take(c, i);

        if (b)
            buffer_close(b);
    }
    idr_destroy(&c->buffers);
}

/* With a reference, or NULL. */
static struct sgx_buffer *buffer_get(struct sgx_client *c, u32 handle)
{
    struct sgx_buffer *b;

    mutex_lock(&c->lock);
    b = idr_find(&c->buffers, handle);
    if (b)
        kref_get(&b->base.refcount);
    mutex_unlock(&c->lock);
    return b;
}

int sgx_buffer_map(struct sgx_client *c, struct pbwddm_bo *args)
{
    struct sgx_buffer *b;
    int ret = 0;

    /* Under the table's lock, so that a close finds the view. */
    mutex_lock(&c->lock);
    b = idr_find(&c->buffers, args->handle);
    if (!b)
        ret = POULSBACK_REFUSE(-ENOENT);
    else if (!b->pages || b->vm_class == POULSBACK_VM_CODE)
        ret = POULSBACK_REFUSE(-EINVAL);
    else if (!b->view && !(b->view = os_pages_map(b->pages)))
        ret = -ENOMEM;
    if (!ret)
        args->address = (u32)(uintptr_t)b->view;
    mutex_unlock(&c->lock);
    return ret;
}

int sgx_buffer_code_write(struct sgx_client *c, struct poulsback_bo_code_write *args)
{
    struct sgx_buffer *b;
    const u32 *words = (const u32 *)(uintptr_t)args->data;
    u32 count, bad;
    int ret = 0;

    if (args->abi != POULSBACK_BO_ABI || args->refused_offset || args->refused_word ||
        args->reserved || !args->size ||
        ((args->offset | args->size) & (POULSBACK_CODE_INSTRUCTION - 1)))
        return POULSBACK_REFUSE(-EINVAL);
    b = buffer_get(c, args->handle);
    if (!b)
        return POULSBACK_REFUSE(-ENOENT);
    count = (u32)(args->size / 4u);
    bad = poulsback_code_check(words, count / 2u);
    if (b->vm_class != POULSBACK_VM_CODE || args->offset > b->base.size ||
        args->size > b->base.size - args->offset) {
        ret = POULSBACK_REFUSE(-EINVAL);
    } else if (poulsback_vm_held(b->vm)) {
        ret = POULSBACK_ERRSITE(-EIO);
    } else if (bad < count / 2u) {
        args->refused_offset = args->offset + bad * POULSBACK_CODE_INSTRUCTION;
        args->refused_word = words[2u * bad + 1u];
        ret = POULSBACK_REFUSE(-EINVAL);
    } else {
        u32 *to = os_pages_kernel(b->pages);

        if (!to)
            ret = -ENOMEM;
        /* Whole words: the core may be fetching here, and never sees an unchecked high word. */
        for (u32 i = 0; !ret && i < count; i++)
            WRITE_ONCE(to[args->offset / 4u + i], words[i]);
        wmb();
    }
    kref_put(&b->base.refcount, buffer_free);
    return ret;
}

struct drm_gem_object *sgx_buffer_find(struct sgx_client *c, u32 handle)
{
    struct sgx_buffer *b;

    mutex_lock(&c->lock);
    b = idr_find(&c->buffers, handle);
    mutex_unlock(&c->lock);
    return b ? &b->base : NULL;
}

/* ---- the engine's calls ---- */
int poulsback_bo_resolve(struct drm_file *file, u32 handle, struct drm_gem_object **obj, u64 *va,
                         u64 *size)
{
    struct sgx_buffer *b = buffer_get(to_client(file), handle);

    if (!b)
        return POULSBACK_REFUSE(-ENOENT);
    mutex_lock(&b->lock);
    b->use.jobs++;
    mutex_unlock(&b->lock);
    *obj = &b->base;
    *va = b->node.start;
    *size = b->base.size;
    return 0;
}

void poulsback_bo_release(struct drm_gem_object *obj, struct poulsback_vm *vm)
{
    struct sgx_buffer *b = to_buffer(obj);

    (void)vm;
    mutex_lock(&b->lock);
    if (poulsback_bo_use_release(&b->use))
        unmap(b);
    mutex_unlock(&b->lock);
    kref_put(&obj->refcount, buffer_free);
}

void poulsback_bo_retain(struct drm_gem_object *obj)
{
    struct sgx_buffer *b = to_buffer(obj);

    mutex_lock(&b->lock);
    keep(b);
    mutex_unlock(&b->lock);
}

/* Also makes the view that poulsback_bo_write_u32 stores through, which asks after this. */
bool poulsback_bo_cpu_wb(struct drm_gem_object *obj)
{
    struct sgx_buffer *b = to_buffer(obj);

    return b->pages && !(b->flags & POULSBACK_BO_CPU_WC) && os_pages_kernel(b->pages);
}

void poulsback_bo_write_u32(struct drm_gem_object *obj, u64 offset, u32 value)
{
    WRITE_ONCE(((u32 *)os_pages_kernel(to_buffer(obj)->pages))[offset / 4u], value);
}

int poulsback_bo_read(struct drm_gem_object *obj, u64 offset, void *to, size_t bytes)
{
    const struct sgx_buffer *b = to_buffer(obj);
    const u8 *from;

    if (!b->pages || offset > obj->size || bytes > obj->size - offset)
        return POULSBACK_REFUSE(-EINVAL);
    from = os_pages_kernel(b->pages);
    if (!from)
        return -ENOMEM;
    memcpy(to, from + offset, bytes);
    return 0;
}

void poulsback_bo_file_usage(struct drm_file *file, u64 *bytes, u32 *objects, u32 *pinned_pages)
{
    struct sgx_client *c = to_client(file);
    struct sgx_buffer *b;
    u32 handle;

    *bytes = 0, *objects = 0, *pinned_pages = 0;
    mutex_lock(&c->lock);
    idr_for_each_entry(&c->buffers, b, handle)
    {
        if (!b->pages)
            continue;
        *bytes += b->base.size;
        ++*objects;
    }
    mutex_unlock(&c->lock);
}

/* ---- surfaces ---- */
void sgx_surfaces_lock(void)
{
    mutex_lock(&surfaces_lock);
}

void sgx_surfaces_unlock(void)
{
    mutex_unlock(&surfaces_lock);
}

bool sgx_buffer_shared(const struct drm_gem_object *obj)
{
    return !to_buffer(obj)->pages;
}

struct dma_resv *sgx_buffer_resv(const struct drm_gem_object *obj,
                                 struct sgx_surface *const *surfaces, u32 count)
{
    struct sgx_surface *s = to_buffer(obj)->surface;

    for (u32 i = 0; s && s->placed && i < count; i++)
        if (surfaces[i] == s)
            return &s->resv;
    return NULL;
}

struct sgx_surface *sgx_surface_create(uint32_t pages, bool cached)
{
    struct sgx_surface *s = NULL;

    mutex_lock(&surfaces_lock);
    if (!void_page) {
        void_page = alloc_page(GFP_KERNEL);
        if (void_page)
            clflush_cache_range(page_address(void_page), PAGE_SIZE);
    }
    if (void_page && pages)
        s = kzalloc(struct_size(s, page, pages), GFP_KERNEL);
    mutex_unlock(&surfaces_lock);
    if (!s)
        return NULL;
    s->count = pages;
    s->cached = cached;
    INIT_LIST_HEAD(&s->buffers);
    for (u32 i = 0; i < pages; i++)
        s->page[i] = void_page;
    return s;
}

void sgx_surfaces_end(void)
{
    if (void_page)
        __free_page(void_page);
    void_page = NULL;
}

void sgx_surface_destroy(struct sgx_surface *s)
{
    struct sgx_buffer *b;

    if (!s)
        return;
    /* A client may keep its buffer longer than the allocation: it then shows the void. */
    sgx_surface_place(s, NULL);
    mutex_lock(&surfaces_lock);
    while ((b = list_first_entry_or_null(&s->buffers, struct sgx_buffer, on_surface)) != NULL) {
        list_del_init(&b->on_surface);
        b->surface = NULL;
    }
    mutex_unlock(&surfaces_lock);
    dma_resv_fini(&s->resv);
    kfree(s);
}

bool sgx_surface_place(struct sgx_surface *s, const uint32_t *physical)
{
    struct sgx_buffer *b;
    bool changed = false, held = false, ok = true;

    mutex_lock(&surfaces_lock);
    for (u32 i = 0; i < s->count; i++) {
        struct page *p = physical ? kpi_page_at(physical[i]) : void_page;

        changed |= s->page[i] != p;
        s->page[i] = p;
    }
    s->placed = physical != NULL;
    if (changed)
        list_for_each_entry(b, &s->buffers, on_surface)
        {
            mutex_lock(&b->lock);
            /* unmapped when the handle and the jobs are gone */
            if (drm_mm_node_allocated(&b->node) &&
                !sgx_vm_replace(b->vm, &b->node, s->page, s->cached)) {
                /* The tables of a lost job's space keep the old pages. */
                if (poulsback_vm_held(b->vm))
                    held = true;
                else
                    ok = false;
            }
            mutex_unlock(&b->lock);
        }
    mutex_unlock(&surfaces_lock);
    return ok && (!held || sgx_lets_go());
}

int sgx_buffer_surface(struct sgx_client *c, struct pbwddm_bo *args, struct sgx_surface *s)
{
    const u32 flags = s && s->cached ? 0 : POULSBACK_BO_CPU_WC;
    struct sgx_buffer *b;
    u64 size, alignment;
    u32 handle;
    int ret;

    if (!s)
        return POULSBACK_REFUSE(-ENOENT);
    /* The class that both the 2D core and the 3D pipeline reach. */
    if (poulsback_vm_check_bo(POULSBACK_VM_2D, (u64)s->count << PAGE_SHIFT, &size, &alignment) !=
        POULSBACK_VM_OK)
        return POULSBACK_REFUSE(-EINVAL);
    if (poulsback_vm_held(poulsback_file_vm(&c->file)))
        return POULSBACK_ERRSITE(-EIO);
    b = buffer_new(c, size, POULSBACK_VM_2D, flags);
    if (!b)
        return -ENOMEM;
    INIT_LIST_HEAD(&b->on_surface);
    /* Over the map, so that a place finds the buffer or the buffer its pages. */
    mutex_lock(&surfaces_lock);
    handle = buffer_publish(c, b, s->page, alignment, &ret);
    if (!ret) {
        b->surface = s;
        list_add_tail(&b->on_surface, &s->buffers);
        args->handle = handle;
        args->bo_class = POULSBACK_BO_CLASS_2D;
        args->size = size;
        args->gpu_va = b->node.start;
    }
    mutex_unlock(&surfaces_lock);
    return ret;
}
