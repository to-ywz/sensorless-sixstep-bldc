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
#if defined(V03_CUTOFF_WITNESS) && !defined(V03_LOGIC_ONLY)
#error "Cutoff witness requires the disconnected logic-only image"
#endif
/** A2 can only shorten the one-shot. Never extend a board limit. */
static inline uint32_t board_cutoff_ticks(uint32_t ticks)
{
#ifdef V03_CUTOFF_WITNESS
    if (ticks>2400000u) return 2400000u;
#endif
    return ticks;
}
/** Static completeness only. Live interlock and cutoff checks follow initialization. */
static inline bool board_power_configured(const BoardTrial *p)
{
    if (!p || p->logic_only || !p->measured.version || !p->interlock_ok ||
        !p->cutoff_armed || !p->max_ma || p->max_permille<100u || p->max_permille>500u ||
        p->max_ticks<128u || p->max_ticks/128u>=65535u) return false;
    for (unsigned i=0;i<CURRENT_PHASES;i++) {
        CurrentPhaseCalibration c=p->measured.phase[i];
        if (c.zero_code<=-2047 || c.zero_code>=2047 || !c.microamps_per_code ||
            c.microamps_per_code==INT32_MIN) return false;
    }
    return true;
}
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
