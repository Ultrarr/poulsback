/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The requests of a client that fills one buffer with the 2D core. Apart from host.c, because the
 * requests' headers and the kernel's collide. */
#include "poulsback_bo_uapi.h"
#include "poulsback_exec_uapi.h"
#include "poulsback_wddm.h"

/* SEND passes DATA of BYTES to DxgkDdiEscape. */
typedef void send_request(void *data, unsigned bytes);

static int ask(send_request *send, unsigned op, void *args, unsigned bytes)
{
    struct {
        struct pbwddm_escape head;
        char data[1024];
    } r = {.head = {.magic = PBWDDM_MAGIC,
                    .version = PBWDDM_VERSION,
                    .op = op,
                    .size = sizeof(r.head) + bytes}};

    memcpy(r.data, args, bytes);
    send(&r, sizeof(r));
    memcpy(args, r.data, bytes);
    return r.head.result;
}

/* A new client's context and buffer. The page with the outcomes of its jobs, or 0. */
unsigned blit_open(send_request *send, unsigned event, unsigned *context, unsigned *buffer)
{
    struct pbwddm_open open = {.event = event};
    struct poulsback_context_create create = {.abi = POULSBACK_EXEC_ABI};
    struct poulsback_bo_create bo = {
        .abi = POULSBACK_BO_ABI, .bo_class = POULSBACK_BO_CLASS_2D, .size = 4096};

    if (ask(send, PBWDDM_ESCAPE_OPEN, &open, sizeof(open)) ||
        ask(send, PBWDDM_ESCAPE_CONTEXT, &create, sizeof(create)) ||
        ask(send, PBWDDM_ESCAPE_BO_CREATE, &bo, sizeof(bo)))
        return 0;
    *context = create.handle;
    *buffer = bo.handle;
    return open.status;
}

/* The job whose outcome goes to WORD of that page, or a negative errno. */
int blit_submit(send_request *send, unsigned context, unsigned buffer, unsigned word)
{
    struct {
        union {
            struct poulsback_submit_2d job;
            struct pbwddm_command run;
            char room[PBWDDM_SUBMIT_BYTES];
        };
        struct poulsback_submit_bo bo;
        struct poulsback_2d_surface surface;
        struct poulsback_2d_op op;
    } s = {.job = {.abi = POULSBACK_EXEC_ABI,
                   .context = context,
                   .out_syncobj = word,
                   .bo_count = 1,
                   .surface_count = 1,
                   .op_count = 1},
           .bo = {buffer, 0},
           .surface = {0, 0, 128, 32, 32, POULSBACK_2D_ARGB8888, {0}},
           .op = {.kind = POULSBACK_2D_FILL, .rop = 3, .rect = {0, 0, 32, 32}}};
    int ret;

    s.job.bos = sizeof(struct pbwddm_escape) + offsetof(__typeof__(s), bo);
    s.job.surfaces = sizeof(struct pbwddm_escape) + offsetof(__typeof__(s), surface);
    s.job.ops = sizeof(struct pbwddm_escape) + offsetof(__typeof__(s), op);
    ret = ask(send, PBWDDM_ESCAPE_SUBMIT_2D, &s, sizeof(s));
    return ret ? ret : (int)s.run.job;
}
