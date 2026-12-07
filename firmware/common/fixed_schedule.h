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
#endif
