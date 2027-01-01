/** @file board_trial.h
 * Reviewed board-specific evidence only. Never populated by UART or a build switch.
 */
#ifndef BOARD_TRIAL_H
#define BOARD_TRIAL_H
#include "../../motor/current/current_sample.h"
typedef struct {
    CurrentCalibration measured;
    uint32_t evidence_id, max_ticks, max_ma;
    uint16_t max_permille;
    bool logic_only;
    /* LogicOnly: interlock must prove bus absent AND driver and motor isolated.
     * Power: approved fast trip coverage. Both require independent timeout.
     * Bounded live predicates. No waiting, allocation or output writes. */
    bool (*interlock_ok)(void);
    bool (*cutoff_armed)(void);
} BoardTrial;
const BoardTrial *board_trial(void);
static inline bool board_trial_live(const BoardTrial *b)
{
#ifdef V03_LOGIC_ONLY
    if (!b || !b->logic_only) return false;
#else
    if (!b || b->logic_only || !b->measured.version || !b->max_ma) return false;
#endif
    return b->evidence_id &&
        b->max_ticks && b->max_ticks<0x80000000u &&
        b->max_permille>=100u && b->max_permille<=500u &&
        b->interlock_ok && b->cutoff_armed && b->interlock_ok() && b->cutoff_armed();
}
#endif
