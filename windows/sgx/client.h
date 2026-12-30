/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* What the files of the SGX part share beside the Linux driver's own headers. */
#ifndef SGX_CLIENT_H
#define SGX_CLIENT_H
#include "include/kpi.h"
#include "poulsback_bo_uapi.h"
#include "poulsback_wddm.h"
#include "sgx.h"

/* A WDDM device is what a DRM file is there. */
struct sgx_client {
    struct drm_file file;
    struct mutex lock;  /* the two tables, the count and the opening */
    struct idr buffers; /* struct sgx_buffer */
    struct idr jobs;    /* struct sgx_job, not yet taken by a packet */
    u32 submitted;      /* the jobs so far */
    /* The status page: words that end jobs, and the event set after each. Jobs that outlive the
     * client's own use of it hold it. */
    struct sgx_status *status;
    void *status_view; /* in the client's process */
};
#define to_client(file_) container_of(file_, struct sgx_client, file)

extern struct drm_device sgx_device;

/* device.c */
bool sgx_halted(void);
/* Whether the core reads nothing of a held space any more: it is halted, or a recovery has reset it
 * and refuses the jobs of that space. Waits for a recovery that runs, so with none of the locks
 * below. */
bool sgx_lets_go(void);

/* video.c. Before the engine stops. */
void sgx_video_stop(void);

/* bo.c. The caller has checked nothing of ARGS. */
int sgx_buffer_create(struct sgx_client *c, struct poulsback_bo_create *args);
int sgx_buffer_close(struct sgx_client *c, u32 handle);
int sgx_buffer_map(struct sgx_client *c, struct pbwddm_bo *args);
int sgx_buffer_surface(struct sgx_client *c, struct pbwddm_bo *args, struct sgx_surface *surface);
int sgx_buffer_code_write(struct sgx_client *c, struct poulsback_bo_code_write *args);
void sgx_buffers_close(struct sgx_client *c);
/* Frees the pages of buffers that a loss kept, once nothing but the loss refers to them and
 * sgx_lets_go, and the decoder is not on hold: it may still read and write the buffers of its last
 * space, at least. With no lock held. Whether there were any. */
bool sgx_buffers_let_go(void);
/* A line for the log: what buffers, scenes and held spaces take. */
void sgx_memory_report(const char *when);

/* The buffer behind a handle, without a reference: for one that a job of the client holds. */
struct drm_gem_object *sgx_buffer_find(struct sgx_client *c, u32 handle);
/* Whether its pages are a surface's. */
bool sgx_buffer_shared(const struct drm_gem_object *obj);

/* One lock orders the jobs that run on surfaces. Under it, the fences of the ones on OBJ's; NULL
 * when that surface is gone, is not in place or is none of the COUNT. */
void sgx_surfaces_end(void); /* no surface is left, and the core has stopped */
void sgx_surfaces_lock(void);
void sgx_surfaces_unlock(void);
struct dma_resv *sgx_buffer_resv(const struct drm_gem_object *obj,
                                 struct sgx_surface *const *surfaces, u32 count);
#endif
