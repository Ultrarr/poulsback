// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* pbsgx.dll: the miniport's SGX part over the model of the chip, for the tests of the Direct3D 9
 * driver, whose stand-in for dxgkrnl (ddi_sgx.c) loads it. */
#include "../sgx.h"
#include "model.h"
#include "poulsback_wddm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

long os_test_blocks(void);
#define EXPECT(x)                                                                                  \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            printf("host.c:%d: %s\n", __LINE__, #x);                                               \
            fflush(stdout);                                                                        \
            abort();                                                                               \
        }                                                                                          \
    } while (0)
#define WAIT_MS 20000u

static struct sgx_client *client;
static long blocks;
static unsigned jobs;
static LONG ended;
static struct surface {
    struct sgx_surface *sgx;
    unsigned bytes;
    const char *memory;
} surfaces[256]; /* by the allocation's handle */
/* SGX_FAIL in the environment, "unit fault job": that unit hangs or faults at that job. */
static struct {
    unsigned unit, fault, job;
} fail;
/* The allocation's memory now, and its size. */
static char *(*allocation)(unsigned handle, unsigned *bytes);

static struct sgx_surface *find(void *context, unsigned handle)
{
    struct surface *s;
    unsigned bytes;

    (void)context;
    EXPECT(handle < 256u);
    s = &surfaces[handle];
    if (!s->sgx && allocation(handle, &bytes)) {
        s->bytes = bytes;
        s->sgx = sgx_surface_create(bytes / 4096u, true);
    }
    return s->sgx;
}

static void service(uint32_t sources)
{
    if (sources & MODEL_SGX)
        sgx_service();
    if (sources & MODEL_VIDEO)
        sgx_video_service();
}

/* The model's source stays open: an interrupt that comes too early is not served. */
static void route(void *context, bool open)
{
    (void)context, (void)open;
}

__declspec(dllexport) void host_escape(struct pbwddm_escape *request,
                                       char *(*memory)(unsigned, unsigned *))
{
    void *copy = malloc(request->size);

    allocation = memory;
    if (!client) {
        const char *failure = getenv("SGX_FAIL");

        if (failure)
            EXPECT(sscanf(failure, "%u %u %u", &fail.unit, &fail.fault, &fail.job) == 3);
        blocks = os_test_blocks();
        EXPECT(sgx_start(model_start(service)));
        EXPECT(sgx_video_start(route, NULL));
        EXPECT((client = sgx_client_create()) != NULL);
    }
    /* as DxgkDdiEscape gets it */
    memcpy(copy, request, request->size);
    EXPECT(sgx_escape(client, copy, request->size, find, NULL));
    memcpy(request, copy, request->size);
    free(copy);
}

static void done(void *context)
{
    (void)context;
    InterlockedIncrement(&ended);
}

__declspec(dllexport) void host_run(const struct pbwddm_command *command, const unsigned *handles,
                                    unsigned count)
{
    struct sgx_surface *used[128];
    struct sgx_job *job = sgx_job_take(client, command->job);

    EXPECT(job);
    for (unsigned i = 0; i < count; i++) {
        struct surface *s;
        unsigned bytes;
        char *memory;

        used[i] = find(NULL, handles[i]);
        s = &surfaces[handles[i]];
        memory = allocation(handles[i], &bytes);
        EXPECT(used[i] && bytes == s->bytes);
        if (memory != s->memory) {
            uint32_t physical[4096];

            for (unsigned page = 0; page < bytes / 4096u; page++)
                physical[page] = (uint32_t)(uintptr_t)memory + page * 4096u;
            EXPECT(sgx_wait(WAIT_MS));
            EXPECT(sgx_surface_place(used[i], physical));
            s->memory = memory;
        }
    }
    if (++jobs == fail.job)
        model_fail(fail.unit, fail.fault);
    sgx_job_run(job, used, count, done, NULL);
}

__declspec(dllexport) void host_wait(void)
{
    EXPECT(!client || sgx_wait(WAIT_MS));
}

/* The allocation goes. */
__declspec(dllexport) void host_forget(unsigned handle)
{
    if (!surfaces[handle].sgx)
        return;
    EXPECT(sgx_wait(WAIT_MS));
    sgx_surface_destroy(surfaces[handle].sgx);
    memset(&surfaces[handle], 0, sizeof(surfaces[handle]));
}

__declspec(dllexport) void host_end(void)
{
    unsigned errors;

    if (!client)
        return;
    EXPECT(sgx_wait(WAIT_MS));
    if (getenv("SGX_REPORT"))
        sgx_report();
    EXPECT(!sgx_lost());
    sgx_client_destroy(client);
    client = NULL;
    EXPECT(sgx_stop() == !fail.unit);
    errors = model_stop();
    printf("SGX: %u jobs run, %ld ended, %u errors in the model, %ld blocks left\n", jobs,
           (long)ended, errors, os_test_blocks() - blocks);
    fflush(stdout);
    EXPECT(!errors == !fail.unit && jobs == (unsigned)ended);
}
