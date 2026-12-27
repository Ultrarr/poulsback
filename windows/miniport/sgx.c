/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The SGX engine (../sgx) behind the miniport: its interrupt, the user-mode driver's requests and
 * jobs, and the pages of the allocations that the jobs use. */
#include "miniport.h"

#define ESCAPE_MAX (4u << 20)

void pb_sgx_start(struct pb_adapter *pb)
{
    ExInitializeFastMutex(&pb->placed_lock);
    InitializeListHead(&pb->placed);
    pb->sgx = sgx_start((void *)pb->mmio);
    pb_log("the SGX %s\n", pb->sgx ? "is ready" : "stays off");
    if (pb->sgx)
        pb_display_irq(pb, PB_IRQ_SGX, TRUE);
}

void pb_sgx_stop(struct pb_adapter *pb)
{
    if (!pb->sgx)
        return;
    sgx_report();
    if (!sgx_stop())
        pb_log("the SGX was lost: it stays off until the machine restarts\n");
    pb->sgx = FALSE;
    pb_display_irq(pb, PB_IRQ_SGX, FALSE);
}

/* Windows has let every job end. */
void pb_sgx_power(struct pb_adapter *pb, BOOLEAN on)
{
    if (pb->sgx)
        (on ? sgx_wake : sgx_sleep)();
}

/* The source stays off until the DPC has served the core, which holds its line up to then. */
BOOLEAN pb_sgx_interrupt(struct pb_adapter *pb)
{
    if (!pb_display_irq_take(pb, PB_IRQ_SGX))
        return FALSE;
    pb_display_irq(pb, PB_IRQ_SGX, FALSE);
    InterlockedExchange(&pb->sgx_event, 1);
    pb->dxgk.DxgkCbQueueDpc(pb->dxgk.DeviceHandle);
    return TRUE;
}

void pb_sgx_dpc(struct pb_adapter *pb)
{
    if (!InterlockedExchange(&pb->sgx_event, 0))
        return;
    sgx_service();
    pb_display_irq(pb, PB_IRQ_SGX, TRUE);
}

/* ---- Requests ---- */

static struct sgx_surface *find_surface(void *context, unsigned handle)
{
    struct pb_adapter *pb = context;
    DXGKARGCB_GETHANDLEDATA get = {.hObject = handle, .Type = DXGK_HANDLE_ALLOCATION};
    const struct pb_allocation *a = pb->dxgk.DxgkCbGetHandleData(&get);

    return a ? a->surface : NULL;
}

/* The engine reads a request more than once, so it gets a copy that no other thread can change. */
NTSTATUS APIENTRY pb_escape(const HANDLE adapter, const DXGKARG_ESCAPE *args)
{
    struct pb_device *device = args->hDevice;
    NTSTATUS status = STATUS_SUCCESS;
    void *copy;

    if (!device || !device->client)
        return STATUS_NOT_SUPPORTED;
    if (args->PrivateDriverDataSize < sizeof(struct pbwddm_escape) ||
        args->PrivateDriverDataSize > ESCAPE_MAX)
        return STATUS_INVALID_PARAMETER;
    copy = ExAllocatePoolWithTag(NonPagedPool, args->PrivateDriverDataSize, PB_TAG);
    if (!copy)
        return STATUS_NO_MEMORY;
    __try {
        RtlCopyMemory(copy, args->pPrivateDriverData, args->PrivateDriverDataSize);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        status = STATUS_INVALID_USER_BUFFER;
    }
    if (NT_SUCCESS(status) &&
        !sgx_escape(device->client, copy, args->PrivateDriverDataSize, find_surface, adapter))
        status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status)) {
        __try {
            RtlCopyMemory(args->pPrivateDriverData, copy, args->PrivateDriverDataSize);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            status = STATUS_INVALID_USER_BUFFER;
        }
    }
    ExFreePoolWithTag(copy, PB_TAG);
    return status;
}

/* ---- Pages: the engine's thread places a surface when a job needs it ---- */

/* The core must not read pages that Windows gives to others: one that may still do so is stopped. */
static void take_away(struct pb_allocation *a)
{
    RemoveEntryList(&a->link);
    a->placed = 0;
    if (!sgx_surface_place(a->surface, NULL))
        sgx_halt();
}

/* Before COUNT pages of the aperture from FIRST change. */
void pb_sgx_unplace(struct pb_adapter *pb, ULONG first, ULONG count)
{
    BOOLEAN waited = FALSE;

    if (!pb->sgx)
        return;
    ExAcquireFastMutex(&pb->placed_lock);
    for (LIST_ENTRY *at = pb->placed.Flink, *next; at != &pb->placed; at = next) {
        struct pb_allocation *a = CONTAINING_RECORD(at, struct pb_allocation, link);
        ULONG start = a->placed >> PAGE_SHIFT;

        next = at->Flink;
        if (start >= first + count || first >= start + (a->desc.size >> PAGE_SHIFT))
            continue;
        if (!waited)
            pb_engine_drain(pb);
        waited = TRUE;
        take_away(a);
    }
    ExReleaseFastMutex(&pb->placed_lock);
}

static BOOLEAN place(struct pb_adapter *pb, struct pb_allocation *a, ULONG address)
{
    ULONG pages = a->desc.size >> PAGE_SHIFT;
    uint32_t *physical;
    BOOLEAN placed = FALSE;

    physical = ExAllocatePoolWithTag(NonPagedPool, pages * sizeof(ULONG), PB_TAG);
    if (!physical)
        return FALSE;
    for (ULONG i = 0; i < pages; i++)
        physical[i] = pb->pfn[(address >> PAGE_SHIFT) + i] << PAGE_SHIFT;
    ExAcquireFastMutex(&pb->placed_lock);
    if (a->placed) {
        pb_engine_drain(pb);
        take_away(a);
    }
    if (sgx_surface_place(a->surface, physical)) {
        a->placed = address;
        InsertTailList(&pb->placed, &a->link);
        placed = TRUE;
    }
    ExReleaseFastMutex(&pb->placed_lock);
    ExFreePoolWithTag(physical, PB_TAG);
    return placed;
}

NTSTATUS pb_sgx_surface_create(struct pb_adapter *pb, struct pb_allocation *a)
{
    a->placed = 0;
    a->surface = pb->sgx ? sgx_surface_create(a->desc.size >> PAGE_SHIFT,
                                              !!(a->desc.flags & PBWDDM_ALLOCATION_CACHED_FLAG))
                         : NULL;
    return a->surface || !pb->sgx ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

void pb_sgx_surface_destroy(struct pb_adapter *pb, struct pb_allocation *a)
{
    if (!a->surface)
        return;
    ExAcquireFastMutex(&pb->placed_lock);
    if (a->placed)
        take_away(a);
    ExReleaseFastMutex(&pb->placed_lock);
    sgx_surface_destroy(a->surface);
}

/* ---- Jobs ---- */

void pb_sgx_drop(const struct pb_packet *p)
{
    struct sgx_job *job = sgx_job_take(p->run.client, p->run.job);

    if (job)
        sgx_job_drop(job);
}

static void ended(void *context)
{
    pb_engine_done(context);
}

/* On the engine's thread. A surface without an address is left out, and a job that uses it fails. */
void pb_sgx_run(struct pb_adapter *pb, const struct pb_packet *p, struct pb_job *entry)
{
    struct sgx_job *job = sgx_job_take(p->run.client, p->run.job);
    ULONG count = 0;

    if (!job) {
        pb_engine_done(entry);
        return;
    }
    for (ULONG i = 0; i < p->run.count; i++) {
        struct pb_allocation *a = p->run.use[i].allocation;
        ULONG address = p->run.use[i].address;

        if (!address || !a->surface || (a->placed != address && !place(pb, a, address)))
            continue;
        pb->used[count++] = a->surface;
    }
    sgx_job_run(job, pb->used, count, ended, entry);
}
