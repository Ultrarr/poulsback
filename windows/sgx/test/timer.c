// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* The delayed works of kpi.c, which sgx_test.c cannot name beside windows.h. */
#include "kpi.h"

unsigned test_timer(unsigned ms); /* the shortest time in microseconds that a delay of MS took */

static struct delayed_work timer;
static u64 ran_at;

static void ran(struct work_struct *work)
{
    WRITE_ONCE(ran_at, os_now_fine());
}

unsigned test_timer(unsigned ms)
{
    u64 least = U64_MAX;

    INIT_DELAYED_WORK(&timer, ran);
    for (u32 i = 0; i < 40; i++) { /* from every part of a step of os_now */
        const u64 from = os_now_fine();

        ran_at = 0;
        queue_delayed_work(system_dfl_wq, &timer, ms);
        while (!READ_ONCE(ran_at))
            os_sleep(1000);
        cancel_delayed_work_sync(&timer);
        least = min(least, ran_at - from);
        os_stall(700);
    }
    return (u32)div_u64(least, 1000);
}
