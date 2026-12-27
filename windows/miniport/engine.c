/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The software engine: one thread that runs the packets of submitted DMA buffers in order. It is
 * the only node Windows sees, so aperture changes, copies and fences keep one order. Jobs of the SGX
 * start there and end later; a copy or a change of their pages waits for them. */
#include "miniport.h"

struct pb_notify {
    struct pb_adapter *pb;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA data;
};

/* DxgkCbNotifyInterrupt wants the device's interrupt level. */
static BOOLEAN NTAPI notify_locked(PVOID context)
{
    struct pb_notify *n = context;

    n->pb->dxgk.DxgkCbNotifyInterrupt(n->pb->dxgk.DeviceHandle, &n->data);
    n->pb->dxgk.DxgkCbQueueDpc(n->pb->dxgk.DeviceHandle);
    return TRUE;
}

static void notify(struct pb_adapter *pb, const struct pb_job *job)
{
    struct pb_notify n = {.pb = pb};
    BOOLEAN done;
    NTSTATUS status;

    if (job->packet) {
        pb->completed_fence = job->fence;
        n.data.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
        n.data.DmaCompleted.SubmissionFenceId = job->fence;
    } else {
        n.data.InterruptType = DXGK_INTERRUPT_DMA_PREEMPTED;
        n.data.DmaPreempted.PreemptionFenceId = job->fence;
        n.data.DmaPreempted.LastCompletedFenceId = pb->completed_fence;
    }
    status =
        pb->dxgk.DxgkCbSynchronizeExecution(pb->dxgk.DeviceHandle, notify_locked, &n, 0, &done);
    if (!NT_SUCCESS(status))
        pb_log("fence %lu not reported, 0x%08lx\n", job->fence, status);
}

/* ---- Memory behind the aperture ---- */

/* BYTES at an aperture offset, through the pages themselves: the aperture is uncached, and a write
 * through it does not reach a cached copy of the page. */
static UCHAR *window_map(struct pb_adapter *pb, struct pb_window *w, ULONG address, ULONG bytes,
                         BOOLEAN cached)
{
    ULONG first = address >> PAGE_SHIFT, offset = address & (PAGE_SIZE - 1);
    ULONG pages = (offset + bytes + PAGE_SIZE - 1) >> PAGE_SHIFT;
    UCHAR *va;

    MmInitializeMdl(w->mdl, NULL, (SIZE_T)pages << PAGE_SHIFT);
    w->mdl->MdlFlags |= MDL_PAGES_LOCKED;
    for (ULONG i = 0; i < pages; i++)
        MmGetMdlPfnArray(w->mdl)[i] = pb->pfn[first + i];
    va = MmMapLockedPagesWithReservedMapping(w->va, PB_TAG, w->mdl,
                                             cached ? MmCached : MmWriteCombined);
    return va ? va + offset : NULL;
}

static void window_unmap(struct pb_window *w)
{
    MmUnmapReservedMapping(w->va, PB_TAG, w->mdl);
}

/* Rows of a surface that fit one window, wherever the first starts in its page. */
static LONG window_rows(ULONG pitch)
{
    return (PB_WINDOW_PAGES - 1) * PAGE_SIZE / pitch;
}

/* The source pixel under destination pixel AT, by the nearest-point rule. */
static LONG source_at(LONG at, LONG dst0, LONG dst1, LONG src0, LONG src1)
{
    return dst1 - dst0 == src1 - src0 ? src0 + (at - dst0)
                                      : src0 + (at - dst0) * (src1 - src0) / (dst1 - dst0);
}

static void fill_words(ULONG *to, ULONG value, ULONG count)
{
    while (count--)
        *to++ = value;
}

static NTSTATUS copy_rect(struct pb_adapter *pb, const struct pb_packet *p, RECT r)
{
    const RECT *dr = &p->copy.dst_rect, *sr = &p->copy.src_rect;
    const struct pb_surface *dst = &p->copy.dst, *src = &p->copy.src;
    BOOLEAN fill = p->op == PB_OP_FILL;
    ULONG width = r.right - r.left;
    LONG sx = 0, sx1 = 0;

    if (!fill) {
        sx = source_at(r.left, dr->left, dr->right, sr->left, sr->right);
        sx1 = source_at(r.right - 1, dr->left, dr->right, sr->left, sr->right) + 1;
    }
    while (r.top < r.bottom) {
        LONG rows = min(r.bottom - r.top, window_rows(dst->pitch)), sy = 0, sy1;
        const UCHAR *from = NULL;
        UCHAR *to;

        if (!fill) {
            sy = source_at(r.top, dr->top, dr->bottom, sr->top, sr->bottom);
            for (;; rows = (rows + 1) / 2) { /* one source row fits always */
                sy1 = source_at(r.top + rows - 1, dr->top, dr->bottom, sr->top, sr->bottom) + 1;
                if (sy1 - sy <= window_rows(src->pitch))
                    break;
            }
            from = window_map(pb, &pb->window[1], src->address + sy * src->pitch + sx * 4,
                              (sy1 - sy - 1) * src->pitch + (sx1 - sx) * 4, src->cached);
            if (!from)
                return STATUS_INSUFFICIENT_RESOURCES;
        }
        to = window_map(pb, &pb->window[0], dst->address + r.top * dst->pitch + r.left * 4,
                        (rows - 1) * dst->pitch + width * 4, dst->cached);
        if (!to) {
            if (from)
                window_unmap(&pb->window[1]);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        for (LONG y = 0; y < rows; y++) {
            ULONG *out = (ULONG *)(to + y * dst->pitch);
            const ULONG *in;

            if (fill) {
                fill_words(out, p->copy.color, width);
                continue;
            }
            in = (const ULONG *)(from +
                                 (source_at(r.top + y, dr->top, dr->bottom, sr->top, sr->bottom) -
                                  sy) *
                                     src->pitch);
            if (dr->right - dr->left == sr->right - sr->left) {
                RtlCopyMemory(out, in, width * 4);
                continue;
            }
            for (ULONG x = 0; x < width; x++)
                out[x] = in[source_at(r.left + x, dr->left, dr->right, sr->left, sr->right) - sx];
        }
        window_unmap(&pb->window[0]);
        if (from)
            window_unmap(&pb->window[1]);
        r.top += rows;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS pattern(struct pb_adapter *pb, ULONG address, ULONG size, ULONG value)
{
    while (size) {
        ULONG n = min(size, (PB_WINDOW_PAGES - 1) * PAGE_SIZE);
        UCHAR *to = window_map(pb, &pb->window[0], address, n, FALSE);

        if (!to)
            return STATUS_INSUFFICIENT_RESOURCES;
        fill_words((ULONG *)to, value, n / 4);
        window_unmap(&pb->window[0]);
        address += n;
        size -= n;
    }
    return STATUS_SUCCESS;
}

static void run(struct pb_adapter *pb, const struct pb_packet *p)
{
    NTSTATUS status = STATUS_SUCCESS;
    ULONG forgotten;

    switch (p->op) {
    case PB_OP_NONE:
        forgotten = p->run.client ? sgx_jobs_forgotten(p->run.client, p->run.job) : 0;
        if (forgotten)
            pb_log("Windows forgot %lu jobs of a client\n", forgotten);
        break;
    case PB_OP_COPY:
    case PB_OP_FILL:
        pb_engine_drain(pb);
        /* A surface that is not resident has no address; Windows repeats the present. */
        if (!p->copy.dst.address || (p->op == PB_OP_COPY && !p->copy.src.address))
            break;
        for (ULONG i = 0; i < p->copy.count && NT_SUCCESS(status); i++)
            status = copy_rect(pb, p, p->copy.rects[i]);
        break;
    case PB_OP_MAP:
        pb_sgx_unplace(pb, p->pages.first, p->pages.count);
        pb_gtt_store(pb, p->pages.first, p->pages.count, p->pages.pfn);
        break;
    case PB_OP_UNMAP:
        pb_sgx_unplace(pb, p->pages.first, p->pages.count);
        pb_gtt_store(pb, p->pages.first, p->pages.count, NULL);
        break;
    case PB_OP_PATTERN:
        pb_engine_drain(pb);
        status = pattern(pb, p->pattern.address, p->pattern.size, p->pattern.pattern);
        break;
    }
    KeMemoryBarrier(); /* write-combined pixels reach memory before the fence is reported */
    if (!NT_SUCCESS(status))
        pb_log("packet %lu failed, 0x%08lx\n", p->op, status);
}

/* ---- The queue ---- */

/* The next job, or NULL. */
static struct pb_job *pop(struct pb_adapter *pb)
{
    struct pb_job *job = NULL;
    KIRQL irql;

    KeAcquireSpinLock(&pb->lock, &irql);
    if (pb->tail != pb->head && !pb->hung) {
        job = &pb->ring[pb->tail % PB_RING];
        if (pb->test_hang && !--pb->test_hang) {
            pb->hung = TRUE;
            pb_log("test: the engine stops at fence %lu\n", job->fence);
            job = NULL;
        } else {
            pb->tail++;
            KeClearEvent(&pb->idle);
        }
    }
    KeReleaseSpinLock(&pb->lock, irql);
    return job;
}

/* Reports the jobs that have ended, up to the first that has not. */
static void report(struct pb_adapter *pb)
{
    KIRQL irql;

    while (pb->reported != pb->tail && pb->ring[pb->reported % PB_RING].done) {
        const struct pb_job *job = &pb->ring[pb->reported % PB_RING];

        /* Windows learns of a loss for good only by a timeout. Until it resets the driver, the job
         * that met the loss has not ended for it. Without that the desktop waits for programs that
         * keep their lost devices. */
        if (!job->dropped && !pb->sgx_told && job->packet && job->packet->op == PB_OP_RUN &&
            pb_sgx_gone(pb))
            return;
        if (!job->dropped)
            notify(pb, job);
        KeAcquireSpinLock(&pb->lock, &irql);
        if (++pb->reported == pb->tail)
            KeSetEvent(&pb->idle, IO_NO_INCREMENT, FALSE);
        KeReleaseSpinLock(&pb->lock, irql);
    }
}

void pb_engine_done(struct pb_job *job)
{
    struct pb_adapter *pb = job->pb;

    KeMemoryBarrier();
    job->done = TRUE;
    KeSetEvent(&pb->wake, IO_NO_INCREMENT, FALSE);
}

/* The job that asks has not ended itself. Those behind it may have, by a timeout. */
void pb_engine_drain(struct pb_adapter *pb)
{
    for (;;) {
        report(pb);
        if (&pb->ring[pb->reported % PB_RING] == pb->current)
            return;
        KeWaitForSingleObject(&pb->wake, Executive, KernelMode, FALSE, NULL);
    }
}

static void NTAPI engine_thread(PVOID context)
{
    struct pb_adapter *pb = context;
    struct pb_job *job;

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    for (;;) {
        KeWaitForSingleObject(&pb->wake, Executive, KernelMode, FALSE, NULL);
        report(pb);
        while ((job = pop(pb)) != NULL) {
            pb->current = job;
            if (job->packet && job->packet->op == PB_OP_RUN) {
                pb_sgx_run(pb, job->packet, job);
            } else {
                for (const struct pb_packet *p = job->packet; p; p = p->next)
                    run(pb, p);
                job->done = TRUE;
            }
            report(pb);
        }
        if (pb->exit)
            PsTerminateSystemThread(STATUS_SUCCESS);
    }
}

NTSTATUS pb_engine_push(struct pb_adapter *pb, struct pb_packet *packet, ULONG fence)
{
    NTSTATUS status = STATUS_SUCCESS;
    KIRQL irql;

    KeAcquireSpinLock(&pb->lock, &irql);
    if (pb->head - pb->reported < PB_RING) {
        pb->ring[pb->head++ % PB_RING] =
            (struct pb_job){.pb = pb, .packet = packet, .fence = fence};
    } else {
        status = STATUS_DEVICE_BUSY;
    }
    KeReleaseSpinLock(&pb->lock, irql);
    if (NT_SUCCESS(status))
        KeSetEvent(&pb->wake, IO_NO_INCREMENT, FALSE);
    else
        pb_log("the queue is full at fence %lu\n", fence);
    return status;
}

BOOLEAN pb_engine_reset(struct pb_adapter *pb)
{
    /* The SGX ends a job without progress after 1.5 seconds, and then those behind it. */
    LARGE_INTEGER limit = {.QuadPart = -10000000ll * 20};
    ULONG first, end;
    KIRQL irql;

    pb->sgx_told = TRUE;
    KeAcquireSpinLock(&pb->lock, &irql);
    first = pb->tail;
    end = pb->tail = pb->head;
    if (first != end)
        KeClearEvent(&pb->idle);
    pb->hung = FALSE;
    KeReleaseSpinLock(&pb->lock, irql);
    if (pb->sgx)
        sgx_jobs_drop();
    for (; first != end; first++) {
        struct pb_job *job = &pb->ring[first % PB_RING];

        job->dropped = TRUE;
        pb_engine_done(job);
    }
    /* The job that runs ends by itself, or has and is reported now. */
    KeSetEvent(&pb->wake, IO_NO_INCREMENT, FALSE);
    return KeWaitForSingleObject(&pb->idle, Executive, KernelMode, FALSE, &limit) == STATUS_SUCCESS;
}

NTSTATUS pb_engine_start(struct pb_adapter *pb)
{
    OBJECT_ATTRIBUTES attributes;
    NTSTATUS status;
    HANDLE handle;

    KeInitializeSpinLock(&pb->lock);
    KeInitializeEvent(&pb->wake, SynchronizationEvent, FALSE);
    KeInitializeEvent(&pb->idle, NotificationEvent, TRUE);
    pb->head = pb->tail = pb->reported = 0;
    pb->hung = pb->exit = FALSE;
    for (ULONG i = 0; i < ARRAYSIZE(pb->window); i++) {
        struct pb_window *w = &pb->window[i];

        w->va = MmAllocateMappingAddress(PB_WINDOW_PAGES * PAGE_SIZE, PB_TAG);
        w->mdl = ExAllocatePoolWithTag(NonPagedPool,
                                       sizeof(MDL) + PB_WINDOW_PAGES * sizeof(PFN_NUMBER), PB_TAG);
        if (!w->va || !w->mdl) {
            pb_engine_stop(pb);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    InitializeObjectAttributes(&attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    status = PsCreateSystemThread(&handle, THREAD_ALL_ACCESS, &attributes, NULL, NULL,
                                  engine_thread, pb);
    if (NT_SUCCESS(status)) {
        (void)ObReferenceObjectByHandle(handle, THREAD_ALL_ACCESS, NULL, KernelMode, &pb->thread,
                                        NULL); /* cannot fail for a handle just made */
        ZwClose(handle);
    } else {
        pb_engine_stop(pb);
    }
    return status;
}

void pb_engine_stop(struct pb_adapter *pb)
{
    if (pb->thread) {
        pb_engine_reset(pb);
        pb->exit = TRUE;
        KeSetEvent(&pb->wake, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(pb->thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(pb->thread);
        pb->thread = NULL;
    }
    for (ULONG i = 0; i < ARRAYSIZE(pb->window); i++) {
        struct pb_window *w = &pb->window[i];

        if (w->va)
            MmFreeMappingAddress(w->va, PB_TAG);
        if (w->mdl)
            ExFreePoolWithTag(w->mdl, PB_TAG);
        w->va = w->mdl = NULL;
    }
}
