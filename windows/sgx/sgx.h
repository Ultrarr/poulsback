/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The SGX for the display miniport: one device, its clients (WDDM devices), the surfaces that they
 * share (WDDM allocations) and the jobs that dxgkrnl's packets run. Nothing here may be called
 * raised unless it says so. */
#ifndef SGX_SGX_H
#define SGX_SGX_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* REGS: the registers' whole BAR. The core is reset at once and started by the first job. false:
 * not the core that the engine knows, or no memory; nothing is left behind. */
bool sgx_start(void *regs);
/* The clients are gone. Stops the core. false: after a loss, recovered or not, what the core may
 * still read stays allocated, and no other start will run jobs until the machine restarts. */
bool sgx_stop(void);
/* Around the machine's sleep, with no job left: the core loses its state. After a failure every job
 * fails with -EIO, and sgx_wake returns false. */
void sgx_sleep(void);
bool sgx_wake(void);
/* Holds the core in reset for good, so that it reads and writes nothing more: every job fails with
 * -EIO, and neither a wake nor another start brings the core back before the machine restarts. */
void sgx_halt(void);
/* The SGX bit of the display controller's identity register was set and has been cleared since:
 * reads and serves the core's events. Raised or not, on one processor at a time. false: the core is
 * off or halted, nothing clears its events, and the source must stay masked until a wake. */
bool sgx_service(void);
/* Whether the core was lost for good, when every job fails with -EIO, or is being recovered. */
bool sgx_lost(void);
/* Whether the core was lost for good. Waits for a recovery that runs. */
bool sgx_gone(void);
/* Writes the engine's counters to the log. */
void sgx_report(void);

/* The video decoder, MSVDX. Its other steps go with the SGX's: sgx_sleep, sgx_wake and sgx_stop.
 * Starts it after sgx_start and boots its firmware. ROUTE opens and closes the MSVDX source of the
 * display controller, with CONTEXT and raised. false: no decoder; everything else goes on. */
bool sgx_video_start(void (*route)(void *context, bool open), void *context);
/* The MSVDX bit of the display controller's identity register was set and has been cleared since, and
 * the source closed. Opens it again, unless the driver has closed it meanwhile, and serves the
 * decoder. Raised or not. */
void sgx_video_service(void);
/* Whether the decoder takes jobs. Once it hangs, or its firmware fails, it does not until the
 * machine restarts, and what it may still write stays allocated. */
bool sgx_video(void);

/* An allocation's pages as the SGX sees them. */
struct sgx_surface;
struct sgx_surface *sgx_surface_create(uint32_t pages, bool cached);
/* No packet that names it is left. */
void sgx_surface_destroy(struct sgx_surface *surface);
/* The physical address of each page, or NULL: they are no longer its. For NULL and for a change
 * sgx_wait must have returned true since the last packet that names it. Waits for a recovery to
 * end. false: the core is lost and may still read the old ones until sgx_halt. */
bool sgx_surface_place(struct sgx_surface *surface, const uint32_t *physical);

struct sgx_client;
struct sgx_client *sgx_client_create(void);
/* In the client's process, once no packet of it is left. Waits for its jobs. */
void sgx_client_destroy(struct sgx_client *client);
/* Serves the request of BYTES at DATA, in the client's process: poulsback_wddm.h's struct
 * pbwddm_escape with all that follows it, a copy that user mode cannot reach. FIND gives the
 * surface of an allocation's handle, or NULL. false: no request at all. */
bool sgx_escape(struct sgx_client *client, void *data, size_t bytes,
                struct sgx_surface *(*find)(void *context, unsigned allocation), void *context);

/* A job of the client that SUBMIT made and no packet has taken; its number is used up. NULL: no
 * such job. The taker must run or drop it. */
struct sgx_job *sgx_job_take(struct sgx_client *client, unsigned number);
/* Runs the job behind the ones that ran before it and use one of the COUNT surfaces, which are all
 * that it uses and in place. DONE is called once, maybe raised and maybe before this returns, when
 * the job has ended, whether well or not. */
void sgx_job_run(struct sgx_job *job, struct sgx_surface *const *surfaces, uint32_t count,
                 void (*done)(void *context), void *context);
/* The job ends with -ECANCELED. May be raised. */
void sgx_job_drop(struct sgx_job *job);
/* Drops every job of every client that no packet has taken: Windows forgets packets when it recovers
 * from a timeout, and a client's jobs behind the one of a forgotten packet would never end. */
void sgx_jobs_drop(void);
/* The client's packets run in order. One that was made at MARK drops the jobs before it that no
 * packet has taken: Windows forgot theirs. Returns how many. */
uint32_t sgx_jobs_mark(struct sgx_client *client);
uint32_t sgx_jobs_forgotten(struct sgx_client *client, uint32_t mark);
/* Until every job that was run has ended; false after MS milliseconds. */
bool sgx_wait(uint32_t ms);
#endif
