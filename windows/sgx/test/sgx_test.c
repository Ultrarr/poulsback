// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* The SGX part against the model of the chip, request by request. The model's 2D core draws, so the
 * jobs here are fills and copies; 3D jobs come from the Direct3D 9 driver's tests (host.c). Its video
 * decoder decodes nothing: it reads the commands and paints a pattern where the picture goes. */
#include "../sgx.h"
#include "model.h"
#include "msvdx_cmd.h"
#include "poulsback_bo_uapi.h"
#include "poulsback_exec_uapi.h"
#include "poulsback_video_uapi.h"
#include "poulsback_wddm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

long os_test_blocks(void);
void os_test_skip(unsigned seconds); /* of the time that os_now tells */
unsigned test_timer(unsigned ms);    /* timer.c */
/* video_jobs.c. Its result, or 1 when it was taken. TARGET is the picture's buffer. */
int test_video_submit(struct sgx_client *c, struct poulsback_video_submit *args);
/* Until the last job that writes TARGET has ended: 1, or its error. 0 after 5 seconds. */
int test_video_end(struct sgx_client *c, unsigned target);
static unsigned checks, failures;
#define CHECK(x) check(x, #x, __LINE__)
static bool check(bool ok, const char *what, int line)
{
    checks++;
    if (!ok) {
        failures++;
        printf("sgx_test.c:%d: %s\n", line, what);
        fflush(stdout);
    }
    return ok;
}

#define SIDE 64u /* pixels of a surface, 256 bytes a row */
#define BYTES (SIDE * SIDE * 4u)
#define EIO_ 5
#define ENOENT_ 2
#define EFAULT_ 14
#define EINVAL_ 22
#define ECANCELED_ 125

struct client {
    struct sgx_client *sgx;
    volatile LONG *status;
    HANDLE event;
    unsigned context, word;
};
static struct sgx_surface *shared; /* allocation 7 */
static LONG ended;

static struct sgx_surface *find(void *context, unsigned allocation)
{
    (void)context;
    return allocation == 7 ? shared : NULL;
}

struct request {
    struct pbwddm_escape head;
    char data[1024];
};

/* DATA goes out and comes back; MORE bytes after it are the arrays. */
static int request(struct client *c, unsigned op, void *data, size_t bytes, const void *more,
                   size_t more_bytes)
{
    struct request r = {.head = {.magic = PBWDDM_MAGIC,
                                 .version = PBWDDM_VERSION,
                                 .op = op,
                                 .size = (unsigned)(sizeof(r.head) + bytes + more_bytes)}};

    memcpy(r.data, data, bytes);
    if (more_bytes)
        memcpy(r.data + bytes, more, more_bytes);
    if (!CHECK(sgx_escape(c->sgx, &r, sizeof(r), find, NULL)))
        return -1;
    memcpy(data, r.data, bytes);
    return r.head.result;
}

static void client_start(struct client *c)
{
    struct pbwddm_open open = {0};
    struct poulsback_context_create context = {.abi = POULSBACK_EXEC_ABI};

    *c = (struct client){.sgx = sgx_client_create(),
                         .event = CreateEventW(NULL, FALSE, FALSE, NULL)};
    CHECK(request(c, PBWDDM_ESCAPE_CONTEXT, &context, sizeof(context), NULL, 0) == -EINVAL_);
    open.event = (unsigned)(uintptr_t)c->event;
    CHECK(!request(c, PBWDDM_ESCAPE_OPEN, &open, sizeof(open), NULL, 0));
    CHECK(request(c, PBWDDM_ESCAPE_OPEN, &open, sizeof(open), NULL, 0) == -EINVAL_);
    CHECK(open.words == 1024 && (open.features & POULSBACK_BO_FEATURE_CODE_WRITE));
    c->status = (volatile LONG *)(uintptr_t)open.status;
    CHECK(!request(c, PBWDDM_ESCAPE_CONTEXT, &context, sizeof(context), NULL, 0));
    c->context = context.handle;
}

static void client_end(struct client *c)
{
    sgx_client_destroy(c->sgx);
    CloseHandle(c->event);
}

static unsigned buffer_of(struct client *c, unsigned class, unsigned bytes, unsigned flags,
                          unsigned **view, unsigned *address)
{
    struct poulsback_bo_create b = {
        .abi = POULSBACK_BO_ABI, .flags = flags, .bo_class = class, .size = bytes};
    struct pbwddm_bo map = {0};

    CHECK(!request(c, PBWDDM_ESCAPE_BO_CREATE, &b, sizeof(b), NULL, 0));
    *address = (unsigned)b.gpu_va;
    map.handle = b.handle;
    CHECK(!request(c, PBWDDM_ESCAPE_BO_MAP, &map, sizeof(map), NULL, 0));
    *view = (unsigned *)(uintptr_t)map.address;
    return b.handle;
}

static unsigned buffer(struct client *c, unsigned flags, unsigned **view)
{
    unsigned address;
    const unsigned handle = buffer_of(c, POULSBACK_BO_CLASS_2D, BYTES, flags, view, &address);

    CHECK(address >= 0xd0001000u && address < 0xe0000000u);
    return handle;
}

static int buffer_close(struct client *c, unsigned handle)
{
    struct pbwddm_bo close = {.handle = handle};

    return request(c, PBWDDM_ESCAPE_BO_CLOSE, &close, sizeof(close), NULL, 0);
}

/* A fill of DST with COLOUR, or a copy of SRC to it. The number of the job, or a negative errno. */
static int job(struct client *c, unsigned dst, unsigned src, unsigned colour)
{
    struct {
        struct poulsback_submit_bo bo[2];
        struct poulsback_2d_surface surface[2];
        struct poulsback_2d_op op;
    } arrays = {
        .bo = {{dst, 0}, {src, 0}},
        .op = {.kind = src ? POULSBACK_2D_COPY : POULSBACK_2D_FILL,
               .rop = 3, /* GXcopy */
               .dst = 0,
               .src = src ? 1 : 0,
               .pixel = colour,
               .rect = {0, 0, SIDE, SIDE}},
    };
    union {
        struct poulsback_submit_2d job;
        struct {
            char bytes[PBWDDM_SUBMIT_BYTES];
            struct pbwddm_command run;
        };
    } s = {.job = {.abi = POULSBACK_EXEC_ABI,
                   .context = c->context,
                   .bo_count = src ? 2 : 1,
                   .surface_count = src ? 2 : 1,
                   .op_count = 1}};
    const size_t at = sizeof(struct pbwddm_escape) + sizeof(s);
    int ret;

    for (unsigned i = 0; i < 2; i++)
        arrays.surface[i] =
            (struct poulsback_2d_surface){i, 0, SIDE * 4u, SIDE, SIDE, POULSBACK_2D_ARGB8888, {0}};
    c->word = c->word % 1000u + 1u;
    s.job.out_syncobj = c->word;
    s.job.bos = at;
    s.job.surfaces = at + offsetof(__typeof__(arrays), surface);
    s.job.ops = at + offsetof(__typeof__(arrays), op);
    ret = request(c, PBWDDM_ESCAPE_SUBMIT_2D, &s, sizeof(s), &arrays, sizeof(arrays));
    if (ret)
        return ret;
    CHECK(s.run.op == PBWDDM_COMMAND_RUN && s.run.job && !c->status[c->word]);
    return (int)s.run.job;
}

static void done(void *context)
{
    (void)context;
    InterlockedIncrement(&ended);
}

static void run(struct client *c, int number, bool on_shared)
{
    struct sgx_job *j = number > 0 ? sgx_job_take(c->sgx, (unsigned)number) : NULL;

    if (CHECK(j))
        sgx_job_run(j, &shared, on_shared, done, NULL);
}

static int outcome(struct client *c, unsigned word)
{
    for (unsigned i = 0; i < 1000 && !c->status[word]; i++)
        WaitForSingleObject(c->event, 10);
    return c->status[word];
}

static bool all(const unsigned *view, unsigned colour)
{
    for (unsigned i = 0; i < SIDE * SIDE; i++)
        if (view[i] != colour)
            return false;
    return true;
}

static void test_draw(void)
{
    struct client c;
    unsigned *a, *b, x, y;

    client_start(&c);
    x = buffer(&c, 0, &a);
    y = buffer(&c, POULSBACK_BO_CPU_WC, &b);
    CHECK(all(a, 0));
    run(&c, job(&c, x, 0, 0xff112233), false);
    run(&c, job(&c, y, x, 0), false);
    CHECK(outcome(&c, c.word) == 1 && all(a, 0xff112233) && all(b, 0xff112233));
    /* A job keeps the buffers that are closed after it. */
    const int copy = job(&c, y, x, 0);
    const unsigned word = c.word;
    CHECK(!buffer_close(&c, x));
    CHECK(buffer_close(&c, x) == -ENOENT_);
    CHECK(job(&c, x, 0, 1) == -ENOENT_);
    memset(b, 0, BYTES);
    Sleep(20);
    CHECK(!c.status[word] && all(b, 0)); /* nothing starts by itself */
    run(&c, copy, false);
    CHECK(outcome(&c, word) == 1 && all(b, 0xff112233));
    CHECK(!sgx_job_take(c.sgx, (unsigned)copy));
    client_end(&c);
}

static void test_cancel(void)
{
    struct client c;
    unsigned *a, x;
    struct pbwddm_command cancel = {0};

    client_start(&c);
    x = buffer(&c, 0, &a);
    cancel.job = (unsigned)job(&c, x, 0, 5);
    /* The next one waits for it. */
    run(&c, job(&c, x, 0, 6), false);
    const unsigned second = c.word;
    CHECK(!request(&c, PBWDDM_ESCAPE_CANCEL, &cancel, sizeof(cancel), NULL, 0));
    CHECK(outcome(&c, second) == 1 && all(a, 6));
    CHECK(c.status[second - 1] == -ECANCELED_);
    CHECK(request(&c, PBWDDM_ESCAPE_CANCEL, &cancel, sizeof(cancel), NULL, 0) == -ENOENT_);
    sgx_job_drop(sgx_job_take(c.sgx, (unsigned)job(&c, x, 0, 7)));
    CHECK(outcome(&c, c.word) == -ECANCELED_ && all(a, 6));
    /* Windows forgot the packet of the first. */
    CHECK(job(&c, x, 0, 9) > 0);
    run(&c, job(&c, x, 0, 10), false);
    Sleep(20);
    CHECK(!c.status[c.word]);
    sgx_jobs_drop();
    CHECK(outcome(&c, c.word) == 1 && all(a, 10) && c.status[c.word - 1] == -ECANCELED_);
    /* It forgets packets after that as well. The next empty one tells, of the jobs before it. */
    CHECK(job(&c, x, 0, 11) > 0);
    const uint32_t mark = sgx_jobs_mark(c.sgx);
    run(&c, job(&c, x, 0, 12), false);
    Sleep(20);
    CHECK(!c.status[c.word]);
    CHECK(sgx_jobs_forgotten(c.sgx, mark) == 1);
    CHECK(outcome(&c, c.word) == 1 && all(a, 12) && c.status[c.word - 1] == -ECANCELED_);
    const int later = job(&c, x, 0, 13);
    CHECK(!sgx_jobs_forgotten(c.sgx, mark));
    run(&c, later, false);
    CHECK(outcome(&c, c.word) == 1 && all(a, 13));
    /* What is left goes with the client. */
    CHECK(job(&c, x, 0, 8) > 0);
    client_end(&c);
}

/* Two clients on one allocation: the order is that of the runs. */
static void test_shared(void)
{
    static __attribute__((aligned(4096))) unsigned pages[2][SIDE * SIDE];
    struct client c[2];
    struct pbwddm_bo s[2] = {{.allocation = 7}, {.allocation = 7}};
    unsigned x, *a;
    uint32_t at[BYTES / 4096u];

    memset(pages, 0, sizeof(pages));
    shared = sgx_surface_create(BYTES / 4096u, true);
    for (unsigned i = 0; i < 2; i++) {
        client_start(&c[i]);
        CHECK(!request(&c[i], PBWDDM_ESCAPE_SURFACE, &s[i], sizeof(s[i]), NULL, 0));
        CHECK(s[i].size == BYTES && s[i].bo_class == POULSBACK_BO_CLASS_2D);
    }
    struct pbwddm_bo map = {.handle = s[0].handle}, none = {.allocation = 8};
    CHECK(request(&c[0], PBWDDM_ESCAPE_BO_MAP, &map, sizeof(map), NULL, 0) == -EINVAL_);
    CHECK(request(&c[0], PBWDDM_ESCAPE_SURFACE, &none, sizeof(none), NULL, 0) == -ENOENT_);
    x = buffer(&c[1], 0, &a);
    /* Not in place, or not in the list. */
    run(&c[0], job(&c[0], s[0].handle, 0, 1), true);
    CHECK(outcome(&c[0], c[0].word) == -EFAULT_);
    for (unsigned i = 0; i < BYTES / 4096u; i++)
        at[i] = (uint32_t)(uintptr_t)pages[0] + i * 4096u;
    CHECK(sgx_wait(1000) && sgx_surface_place(shared, at));
    run(&c[0], job(&c[0], s[0].handle, 0, 1), false);
    CHECK(outcome(&c[0], c[0].word) == -EFAULT_ && all(pages[0], 0));
    for (unsigned i = 1; i <= 50; i++) {
        const int copy = job(&c[1], x, s[1].handle, 0); /* checked first, run last */

        run(&c[0], job(&c[0], s[0].handle, 0, i), true);
        run(&c[1], copy, true);
        if (!CHECK(outcome(&c[1], c[1].word) == 1 && all(a, i)))
            break;
    }
    /* The pages move. */
    for (unsigned i = 0; i < BYTES / 4096u; i++)
        at[i] = (uint32_t)(uintptr_t)pages[1] + i * 4096u;
    CHECK(sgx_wait(1000) && sgx_surface_place(shared, at));
    run(&c[0], job(&c[0], s[0].handle, 0, 77), true);
    CHECK(outcome(&c[0], c[0].word) == 1 && all(pages[1], 77) && all(pages[0], 50));
    CHECK(!buffer_close(&c[0], s[0].handle));
    CHECK(sgx_wait(1000));
    sgx_surface_destroy(shared);
    shared = NULL;
    run(&c[1], job(&c[1], x, s[1].handle, 0), false);
    CHECK(outcome(&c[1], c[1].word) == -EFAULT_);
    client_end(&c[0]);
    client_end(&c[1]);
}

static void on_pages(uint32_t *at, const void *pages)
{
    for (unsigned i = 0; i < BYTES / 4096u; i++)
        at[i] = (uint32_t)(uintptr_t)pages + i * 4096u;
}

/* The space of a lost job keeps its tables, but the recovered core never reads them again: the
 * surface leaves its pages and moves on with the other client. */
static void test_loss_shared(void)
{
    static __attribute__((aligned(4096))) unsigned pages[2][SIDE * SIDE];
    struct client c[2];
    struct pbwddm_bo s[2] = {{.allocation = 7}, {.allocation = 7}};
    uint32_t at[BYTES / 4096u];

    shared = sgx_surface_create(BYTES / 4096u, true);
    for (unsigned i = 0; i < 2; i++) {
        client_start(&c[i]);
        CHECK(!request(&c[i], PBWDDM_ESCAPE_SURFACE, &s[i], sizeof(s[i]), NULL, 0));
    }
    on_pages(at, pages[0]);
    CHECK(sgx_surface_place(shared, at));
    run(&c[0], job(&c[0], s[0].handle, 0, 1), true);
    CHECK(outcome(&c[0], c[0].word) == 1 && all(pages[0], 1));
    model_fail(3, false);
    run(&c[0], job(&c[0], s[0].handle, 0, 2), true);
    CHECK(outcome(&c[0], c[0].word) == -EIO_);
    CHECK(sgx_wait(1000) && sgx_surface_place(shared, NULL)); /* the recovery may still run */
    CHECK(!sgx_lost());
    on_pages(at, pages[1]);
    CHECK(sgx_surface_place(shared, at));
    run(&c[1], job(&c[1], s[1].handle, 0, 3), true);
    CHECK(outcome(&c[1], c[1].word) == 1 && all(pages[1], 3) && all(pages[0], 1));
    CHECK(sgx_wait(1000));
    sgx_surface_destroy(shared);
    shared = NULL;
    client_end(&c[0]);
    client_end(&c[1]);
}

/* Nothing starts a halted core again: no job, no recovery, no wake. */
static void test_halt(void)
{
    struct client c;
    unsigned *a, x;

    client_start(&c);
    x = buffer(&c, 0, &a);
    CHECK(sgx_service());
    sgx_halt();
    CHECK(sgx_lost() && !sgx_service());
    run(&c, job(&c, x, 0, 9), false);
    CHECK(outcome(&c, c.word) == -EIO_ && all(a, 0));
    CHECK(sgx_wait(1000));
    sgx_sleep();
    CHECK(!sgx_wake() && !sgx_service());
    CHECK(job(&c, x, 0, 9) == -EIO_ && all(a, 0));
    client_end(&c);
}

/* A hang or a fault costs its client the address space; another client goes on. */
static void test_loss(bool fault)
{
    struct client c, other;
    unsigned *a, *b, x, y;

    client_start(&c);
    client_start(&other);
    x = buffer(&c, 0, &a);
    y = buffer(&other, 0, &b);
    run(&c, job(&c, x, 0, 1), false);
    CHECK(outcome(&c, c.word) == 1);
    model_fail(3, fault);
    run(&c, job(&c, x, 0, 2), false);
    CHECK(outcome(&c, c.word) == -EIO_);
    CHECK(job(&c, x, 0, 3) == -EIO_);
    run(&other, job(&other, y, 0, 4), false);
    CHECK(outcome(&other, other.word) == 1 && all(b, 4));
    CHECK(!sgx_lost());
    client_end(&c);
    client_end(&other);
}

#define PARTS 12u /* buffers of 16 MiB: most of the 256 MiB that all clients share */
static void parts_create(struct client *c, unsigned *handles)
{
    for (unsigned i = 0; i < PARTS; i++) {
        struct poulsback_bo_create b = {
            .abi = POULSBACK_BO_ABI, .bo_class = POULSBACK_BO_CLASS_2D, .size = 16u << 20};

        CHECK(!request(c, PBWDDM_ESCAPE_BO_CREATE, &b, sizeof(b), NULL, 0));
        handles[i] = b.handle;
    }
}

/* What a loss keeps is free again once its client is gone, or has closed the buffers: each client
 * here needs most of the memory. */
static void test_losses(void)
{
    struct client c, next;
    unsigned parts[PARTS];

    for (unsigned i = 0; i < 12; i++) {
        os_test_skip(61); /* a sixth loss in a minute would be the last */
        client_start(&c);
        parts_create(&c, parts);
        run(&c, job(&c, parts[0], 0, 1), false);
        CHECK(outcome(&c, c.word) == 1);
        model_fail(3, i & 1u);
        for (unsigned k = 0; k < 3; k++) /* the one that hangs and two that wait behind it */
            run(&c, job(&c, parts[k], 0, 2), false);
        CHECK(outcome(&c, c.word) == -EIO_);
        CHECK(sgx_wait(1000));
        if (i % 3u == 2u) {
            for (unsigned k = 0; k < PARTS; k++)
                CHECK(!buffer_close(&c, parts[k]));
            client_start(&next);
            parts_create(&next, parts);
            run(&next, job(&next, parts[0], 0, 3), false);
            CHECK(outcome(&next, next.word) == 1);
            client_end(&next);
        }
        client_end(&c);
        CHECK(!sgx_lost());
    }
}

/* Nothing is left of a client that ends as it should. */
static void test_clients(void)
{
    struct client c;
    unsigned parts[PARTS];
    long blocks = 0;

    for (unsigned i = 0; i < 500; i++) {
        client_start(&c);
        parts_create(&c, parts);
        run(&c, job(&c, parts[i % PARTS], 0, i), false);
        if (i & 1u)
            CHECK(outcome(&c, c.word) == 1);
        client_end(&c);
        CHECK(sgx_wait(1000));
        if (i == 0)
            blocks = os_test_blocks();
    }
    CHECK(os_test_blocks() <= blocks);
}

static void test_refused(void)
{
    struct client c;
    struct request r = {.head = {PBWDDM_MAGIC, PBWDDM_VERSION, 0, sizeof(r), 0, {0}}};
    struct poulsback_bo_create b = {.abi = POULSBACK_BO_ABI, .bo_class = 0, .size = 100u << 20};
    unsigned *a, x;

    client_start(&c);
    CHECK(!sgx_escape(c.sgx, &r, sizeof(r), find, NULL)); /* no operation */
    r.head.op = PBWDDM_ESCAPE_SUBMIT;
    CHECK(!sgx_escape(c.sgx, &r, sizeof(r) - 1u, find, NULL)); /* past the data */
    r.head.size = sizeof(r.head) + 8u;
    CHECK(!sgx_escape(c.sgx, &r, sizeof(r), find, NULL)); /* no room for the structure */
    r.head.version++;
    CHECK(!sgx_escape(c.sgx, &r, sizeof(r), find, NULL));
    CHECK(request(&c, PBWDDM_ESCAPE_BO_CREATE, &b, sizeof(b), NULL, 0) == -7); /* E2BIG */
    /* Arrays outside the request, and too many of them. */
    x = buffer(&c, 0, &a);
    for (unsigned i = 0; i < 5; i++) {
        struct {
            struct poulsback_submit_2d job;
            char room[PBWDDM_SUBMIT_BYTES + sizeof(struct pbwddm_command) -
                      sizeof(struct poulsback_submit_2d)];
        } s = {.job = {.abi = POULSBACK_EXEC_ABI,
                       .context = c.context,
                       .bo_count = 1,
                       .surface_count = 1,
                       .op_count = 1,
                       .bos = 64,
                       .surfaces = 64,
                       .ops = 64,
                       .out_syncobj = 1}};

        *(i == 0   ? (unsigned *)&s.job.bos
          : i == 1 ? (unsigned *)&s.job.surfaces
          : i == 2 ? (unsigned *)&s.job.ops
          : i == 3 ? &s.job.out_syncobj
                   : &s.job.op_count) = i == 3 ? 1024u : 0x7ffffff8u;
        CHECK(request(&c, PBWDDM_ESCAPE_SUBMIT_2D, &s, sizeof(s), NULL, 0) == -EINVAL_);
    }
    CHECK(!buffer_close(&c, x));
    client_end(&c);
}

static DWORD WINAPI busy(void *context)
{
    struct client c;
    unsigned *a, *b, x, y;
    const unsigned colour = (unsigned)(uintptr_t)context;

    client_start(&c);
    x = buffer(&c, 0, &a);
    for (unsigned i = 0; i < 200; i++) {
        y = buffer(&c, i & 1u ? POULSBACK_BO_CPU_WC : 0, &b);
        run(&c, job(&c, x, 0, colour + i), false);
        run(&c, job(&c, y, x, 0), false);
        if (i % 3u == 0) {
            CHECK(outcome(&c, c.word) == 1 && all(b, colour + i));
        }
        CHECK(!buffer_close(&c, y));
    }
    client_end(&c);
    return 0;
}

/* ---- the video decoder ---- */
/* A client's MPEG-2 picture of 64x64 pixels: one slice. */
enum { COMMANDS, STREAM, PICTURE, VIDEO_BUFFERS };
#define ROW 512u /* bytes of the picture's rows */
struct video {
    struct client c;
    unsigned handle[VIDEO_BUFFERS], address[VIDEO_BUFFERS], *view[VIDEO_BUFFERS];
};

static void chunk(struct msvdx_cmd_writer *w, unsigned to, const uint32_t *words, unsigned count)
{
    CHECK(msvdx_cmd_rendec_chunk_begin(w, to));
    while (count--)
        CHECK(msvdx_cmd_rendec_put(w, *words++));
    CHECK(msvdx_cmd_rendec_chunk_end(w));
}

static void video_start(struct video *v)
{
    unsigned luma, chroma;

    client_start(&v->c);
    for (unsigned i = 0; i < VIDEO_BUFFERS; i++)
        v->handle[i] =
            buffer_of(&v->c, POULSBACK_BO_CLASS_GENERAL, ROW * 96u, 0, &v->view[i], &v->address[i]);
    luma = v->address[PICTURE], chroma = luma + ROW * 64u;

    /* the stream, its descriptors and its message, a page each */
    const struct msvdx_cmd_layout layout = {
        (uint8_t *)v->view[COMMANDS], v->address[COMMANDS], 4096, 4096, 8, 8192, 1};
    /* 512-byte rows, MPEG-2 */
    const uint32_t mode = 4u << 24 | 1u << 20 | 3u << 16 | 1u << 13 | 1u << 12;
    const uint32_t entropy = 0x0bu, size = 63u << 12 | 63u, geometry[] = {3, 3, 0, 0, 0x13, 1},
                   frame[] = {size, size, mode, luma, chroma, luma, luma}, map[] = {luma, chroma};
    uint32_t references[32];
    struct msvdx_cmd_writer w;

    for (unsigned i = 0; i < 32; i++)
        references[i] = i & 1u ? chroma : luma;
    CHECK(msvdx_cmd_init(&w, &layout) && msvdx_cmd_begin_slice_raw(&w));
    CHECK(msvdx_cmd_bitstream_begin(&w, v->address[STREAM], 128, 0, 0));
    CHECK(msvdx_cmd_reg_begin(&w, 0) && msvdx_cmd_reg_put(&w, 0x0480080cu, entropy) &&
          msvdx_cmd_reg_put(&w, 0x04800e0cu, 3u << 1) &&
          msvdx_cmd_reg_put(&w, 0x04800e10u, 0x0001ffffu) &&
          msvdx_cmd_reg_put(&w, 0x04800e14u, 1u << 16) && msvdx_cmd_reg_end(&w));
    CHECK(msvdx_cmd_rendec_begin(&w));
    chunk(&w, 0x0810, &entropy, 1);
    chunk(&w, 0x0e50, geometry, ARRAYSIZE(geometry));
    chunk(&w, 0x1000, frame, ARRAYSIZE(frame));
    chunk(&w, 0x1028, map, ARRAYSIZE(map));
    chunk(&w, 0x1100, references, ARRAYSIZE(references));
    CHECK(msvdx_cmd_rendec_end(&w));
    CHECK(msvdx_cmd_end_slice(&w, 1, mode, 0, 0x0303, 0) &&
          msvdx_cmd_finalize_picture(&w, true) == 1);
}

static int video_submit(struct video *v)
{
    const struct poulsback_video_bo list[VIDEO_BUFFERS] = {
        {v->handle[COMMANDS], 0},
        {v->handle[STREAM], 0},
        {v->handle[PICTURE], POULSBACK_VIDEO_BO_WRITE},
    };
    struct poulsback_video_submit s = {.abi = POULSBACK_VIDEO_ABI,
                                       .context_id = 1,
                                       .cmd_bo_handle = v->handle[COMMANDS],
                                       .msg_offset = 8192,
                                       .msg_count = 1,
                                       .msg_bytes = 32,
                                       .bo_count = VIDEO_BUFFERS,
                                       .bos = (uintptr_t)list};

    return test_video_submit(v->c.sgx, &s);
}

/* The model's pattern: 1 where it is whole, and nothing beside it. */
static bool painted(const struct video *v)
{
    const uint8_t *y = (const uint8_t *)v->view[PICTURE], *uv = y + ROW * 64u;
    const unsigned first = y[0] - 48u;

    for (unsigned i = 0; i < 64u * 64u; i++)
        if (y[i / 64u * ROW + i % 64u] != 48u + ((first + i / 64u + i % 64u) & 127u))
            return false;
    for (unsigned i = 0; i < 32u * 64u; i++)
        if (uv[i / 64u * ROW + i % 64u] != (i & 1u ? 104u : 160u))
            return false;
    return !y[64] && !y[ROW - 1u] && !uv[64];
}

static void picture(struct video *v)
{
    memset(v->view[PICTURE], 0, ROW * 96u);
    CHECK(video_submit(v) == 1 && test_video_end(v->c.sgx, v->handle[PICTURE]) == 1);
    CHECK(painted(v));
}

static void test_video(void)
{
    struct pbwddm_bo s = {.allocation = 7};
    struct video a, b;
    unsigned keep;

    video_start(&a);
    video_start(&b);
    for (unsigned i = 0; i < 20; i++) {
        picture(&a);
        picture(&b);
    }
    /* An allocation is not the decoder's to write. */
    shared = sgx_surface_create(BYTES / 4096u, true);
    CHECK(!request(&a.c, PBWDDM_ESCAPE_SURFACE, &s, sizeof(s), NULL, 0));
    keep = a.handle[PICTURE];
    a.handle[PICTURE] = s.handle;
    CHECK(video_submit(&a) == -EINVAL_);
    a.handle[PICTURE] = keep;
    CHECK(!buffer_close(&a.c, s.handle));
    sgx_surface_destroy(shared);
    shared = NULL;
    /* The client's end waits for its jobs. */
    for (unsigned i = 0; i < 20; i++)
        CHECK(video_submit(&a) == 1);
    client_end(&a.c);
    picture(&b);
    client_end(&b.c);
}

/* A fault costs its picture, and the decoder goes on after a reset. */
static void test_video_fault(void)
{
    struct video v;

    video_start(&v);
    picture(&v);
    model_fail(5, true);
    CHECK(video_submit(&v) == 1 && test_video_end(v.c.sgx, v.handle[PICTURE]) == -EIO_);
    CHECK(sgx_video());
    picture(&v);
    client_end(&v.c);
}

/* A hang is the decoder's end, and nothing else's: its last client's memory is never given back. */
static void test_video_hang(void)
{
    struct video v;
    struct client other;
    unsigned x, *a;
    const ULONGLONG from = GetTickCount64();

    video_start(&v);
    client_start(&other);
    x = buffer(&other, 0, &a);
    model_fail(5, false);
    CHECK(video_submit(&v) == 1 && video_submit(&v) == 1);
    CHECK(test_video_end(v.c.sgx, v.handle[PICTURE]) == -EIO_ && GetTickCount64() - from < 3000);
    CHECK(!sgx_video() && !sgx_lost());
    CHECK(video_submit(&v) == -EIO_);
    run(&other, job(&other, x, 0, 4), false);
    CHECK(outcome(&other, other.word) == 1 && all(a, 4));
    client_end(&v.c);
    client_end(&other);
    sgx_sleep();
    CHECK(sgx_wake() && !sgx_video());
}

static void service(uint32_t sources)
{
    if (sources & MODEL_SGX)
        sgx_service();
    if (sources & MODEL_VIDEO)
        sgx_video_service();
}

static volatile LONG video_open;
static void route(void *context, bool open)
{
    CHECK(context == &video_open);
    video_open = open;
}

int main(void)
{
    const long blocks = os_test_blocks();
    HANDLE threads[4];
    unsigned errors;

    for (unsigned turn = 0; turn < 2; turn++) { /* the driver may start again */
        CHECK(sgx_start(model_start(service)));
        CHECK(test_timer(10) >= 10000); /* else the engine aborts a TA that is not idle */
        test_refused();
        test_draw();
        {
            struct video v; /* not before the permission */

            video_start(&v);
            CHECK(!sgx_video() && video_submit(&v) == -19); /* ENODEV */
            client_end(&v.c);
        }
        CHECK(sgx_video_start(route, (void *)&video_open) && video_open);
        test_video();
        CHECK(sgx_wait(5000));
        sgx_sleep();
        CHECK(!sgx_service());
        CHECK(sgx_wake());
        test_draw();
        test_video();
        test_cancel();
        test_shared();
        for (unsigned i = 0; i < 4; i++)
            threads[i] =
                CreateThread(NULL, 0, busy, (void *)(uintptr_t)(0x1000000u * (i + 1)), 0, NULL);
        WaitForMultipleObjects(4, threads, TRUE, INFINITE);
        for (unsigned i = 0; i < 4; i++)
            CloseHandle(threads[i]);
        errors = 0;
        test_clients();
        if (turn) {
            test_video_fault();
            test_loss(false);
            test_loss(true);
            test_loss_shared();
            test_losses();
            test_video_hang(); /* later losses would keep their memory */
            test_halt();
            errors = 25; /* the model reports the injected failures and the fault */
        }
        CHECK(sgx_wait(5000));
        if (failures)
            sgx_report();
        CHECK(sgx_stop() == !turn); /* a lost address space stays */
        CHECK(model_stop() == errors);
        CHECK(os_test_blocks() == blocks || turn);
    }
    printf("sgx: %u checks, %u failures, %ld jobs, %ld blocks kept\n", checks, failures,
           (long)ended, os_test_blocks() - blocks);
    return failures != 0;
}
