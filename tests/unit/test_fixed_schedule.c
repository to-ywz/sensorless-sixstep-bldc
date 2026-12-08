/**
 * @file test_fixed_schedule.c
 * @brief Fixed-period scheduling, rollover and overload acceptance checks.
 */
#include <assert.h>
#include <stdio.h>
#include "../../firmware/common/fixed_schedule.h"

static unsigned calls, late;
static uint32_t now;
static uint32_t ticks(void) { return now; }
static void timed_task(void) { now+=3u; }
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
    const FixedTask tasks[]={{10u,4u,timed_task,overrun},{20u,4u,task,overrun}};
    FixedTaskState states[2]={0};
    fixed_task_enable(&tasks[0],&states[0],now,true);
    fixed_task_enable(&tasks[1],&states[1],now,true);
    now=10u;
    fixed_schedule_run(tasks,states,2u,ticks);
    assert(states[0].calls==1u && states[0].max_runtime_ticks==3u && states[1].calls==0u);
    now=20u;
    fixed_schedule_run(tasks,states,2u,ticks);
    assert(states[1].calls==1u && states[1].overruns==0u);
    fixed_task_enable(&tasks[0],&states[0],now,false);
    now=50u;
    fixed_schedule_run(tasks,states,2u,ticks);
    assert(states[0].calls==2u && states[1].overruns==1u && states[1].deadline==60u);
    puts("Fixed schedule: deadline, wrap, disable, skip and overdue PASS");
    return 0;
}
