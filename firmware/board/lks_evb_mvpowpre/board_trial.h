/** @file board_trial.h
 * Reviewed board-specific evidence only. Never populated by UART or a build switch.
 */
#ifndef BOARD_TRIAL_H
#define BOARD_TRIAL_H
#include "../../motor/current/current_sample.h"
typedef struct {
    CurrentCalibration measured;
    uint32_t max_ticks, max_ma;
    uint16_t max_permille;
    bool logic_only;
    /* Real fast-trip coverage for power only. Physical isolation is an
     * operator prerequisite, not a fictitious MCU input. */
    bool (*interlock_ok)(void);
    bool (*cutoff_armed)(void);
} BoardTrial;
const BoardTrial *board_trial(void);
static inline bool board_trial_live(const BoardTrial *b)
{
#ifdef V03_LOGIC_ONLY
    if (!b || !b->logic_only) return false;
#else
    if (!b || b->logic_only || !b->measured.version || !b->max_ma ||
        !b->interlock_ok || !b->interlock_ok()) return false;
#endif
    return
        b->max_ticks && b->max_ticks<0x80000000u &&
        b->max_permille>=100u && b->max_permille<=500u &&
        b->cutoff_armed && b->cutoff_armed();
}
#endif
