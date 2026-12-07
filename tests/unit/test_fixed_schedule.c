/**
 * @file test_fixed_schedule.c
 * @brief Fixed-period scheduling, rollover and overload acceptance checks.
 */
#include <assert.h>
#include <stdio.h>
#include "../../firmware/common/fixed_schedule.h"

static unsigned calls, late;
static void task(void) { ++calls; }
static void overrun(void) { ++late; }

int main(void)
{
    const FixedTask spec={10u,10u,task,overrun};
    uint32_t deadline=UINT32_MAX-3u;
    fixed_task_dispatch(&spec,&deadline,UINT32_MAX-4u,true);
    assert(calls==0u);
    fixed_task_dispatch(&spec,&deadline,UINT32_MAX-3u,true);
    assert(calls==1u && deadline==6u);
    fixed_task_dispatch(&spec,&deadline,12u,false);
    assert(calls==1u && deadline==6u);
    fixed_task_dispatch(&spec,&deadline,12u,true);
    assert(calls==2u && deadline==16u);
    fixed_task_dispatch(&spec,&deadline,41u,true);
    assert(calls==2u && late==1u && deadline==46u);
    fixed_task_dispatch(&spec,&deadline,41u,true);
    assert(calls==2u && late==1u);
    puts("Fixed schedule: deadline, wrap, disable, skip and overdue PASS");
    return 0;
}
