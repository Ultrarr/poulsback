/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 */
/* Companion for run.py. Fixed time slices and the same 4 KiB copy on
 * different working sets. The counted bytes are NOT a DRAM counter. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t done;
static void stop(int sig)
{
    (void)sig;
    done = 1;
}
static int64_t ns(clockid_t clock)
{
    struct timespec ts;
    assert(clock_gettime(clock, &ts) == 0);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}
static void sleep_to(int64_t t)
{
    struct timespec ts = {t / 1000000000, t % 1000000000};
    while (!done) {
        int error = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
        if (!error)
            return;
        assert(error == EINTR);
    }
}
int main(int argc, char **argv)
{
    assert(argc == 4);
    int kb = atoi(argv[1]), duty = atoi(argv[2]);
    pid_t parent = atoi(argv[3]);
    assert((kb == 0 || kb == 8 || kb == 256 || kb == 16384) && (duty == 25 || duty == 50));
    assert(!prctl(PR_SET_PDEATHSIG, SIGTERM));
    if (getppid() != parent)
        return 1;
    assert(signal(SIGTERM, stop) != SIG_ERR);
    alarm(55);
    enum { STEP = 4096, PERIOD = 8000000 };
    size_t size = (size_t)(kb ? kb : 8) * 512;
    unsigned char *p = NULL;
    assert(!posix_memalign((void **)&p, 4096, 2 * size));
    for (size_t i = 0; i < size; i++)
        p[i] = (unsigned char)(i * 31u + (i >> 11));
    memset(p + size, 0, size);
    void *(*volatile copy)(void *, const void *, size_t) = memcpy;
    size_t offset = 0;
    int64_t bytes = 0;
    unsigned cycles = 0;
    int64_t t = ns(CLOCK_MONOTONIC);
    while (!done) {
        int64_t until = t + PERIOD * duty / 100;
        if (kb) {
            while (!done && ns(CLOCK_MONOTONIC) < until) {
                for (int i = 0; i < 4; i++) {
                    copy(p + size + offset, p + offset, STEP);
                    offset = (offset + STEP) & (size - 1);
                }
                bytes += 4 * STEP;
            }
        }
        cycles++;
        int64_t now = ns(CLOCK_MONOTONIC);
        if (cycles % 8 == 1) {
            printf("%lld %lld %lld %u\n", (long long)now, (long long)ns(CLOCK_PROCESS_CPUTIME_ID),
                   (long long)bytes, cycles);
            fflush(stdout);
        }
        t += PERIOD;
        if (now > t)
            t = now + PERIOD;
        sleep_to(t);
    }
    if (kb && bytes >= (int64_t)size)
        assert(!memcmp(p, p + size, size));
    free(p);
    return 0;
}
