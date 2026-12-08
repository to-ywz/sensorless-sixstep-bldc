/**
 * @file fixed_schedule.h
 * @brief Fixed-period cooperative dispatch on a wrapping unsigned timebase.
 */
#ifndef FIXED_SCHEDULE_H
#define FIXED_SCHEDULE_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t period_ticks;
    uint32_t max_late_ticks;
    void (*run)(void);
    void (*overdue)(void);
} FixedTask;

/** Dispatch once at most. Missed periods are skipped, retaining the phase.
 *  Call at least once per half-range. Initial deadline is supplied by the owner.
 */
static inline void fixed_task_dispatch(const FixedTask *task, uint32_t *deadline,
                                       uint32_t now, bool enabled)
{
    uint32_t late=now-*deadline;
    if (!enabled || late>=0x80000000u || task->period_ticks==0u) return;
    *deadline=now+(task->period_ticks-late%task->period_ticks);
    if (late>task->max_late_ticks && task->overdue) task->overdue();
    else task->run();
}
typedef struct {
    uint32_t deadline;
    uint32_t calls;
    uint32_t overruns;
    uint32_t last_late_ticks;
    uint32_t max_runtime_ticks;
    bool enabled;
} FixedTaskState;

/** Foreground-only activation. Enabling starts a fresh period. */
static inline void fixed_task_enable(const FixedTask *task, FixedTaskState *state,
                                     uint32_t now, bool enabled)
{
    if (enabled && !state->enabled) state->deadline=now+task->period_ticks;
    state->enabled=enabled;
}

/** Walk tasks in priority order, sampling time before and after each due callback.
 *  Future period changes can be applied here at a task boundary.
 */
static inline void fixed_schedule_run(const FixedTask tasks[], FixedTaskState states[],
                                      unsigned count, uint32_t (*clock_ticks)(void))
{
    for (unsigned i=0; i<count; ++i) {
        const FixedTask *task=&tasks[i];
        FixedTaskState *state=&states[i];
        uint32_t now=clock_ticks();
        uint32_t late=now-state->deadline;
        if (!state->enabled || !task->period_ticks || late>=0x80000000u) continue;
        state->last_late_ticks=late;
        if (late>task->max_late_ticks) ++state->overruns;
        ++state->calls;
        fixed_task_dispatch(task,&state->deadline,now,true);
        uint32_t duration=clock_ticks()-now;
        if (duration>state->max_runtime_ticks) state->max_runtime_ticks=duration;
    }
}
#endif
