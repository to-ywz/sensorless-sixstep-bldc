#ifndef CBC_POLICY_H
#define CBC_POLICY_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    CBC_DISARMED, CBC_RUNNING, CBC_HOLD, CBC_LATCHED
} CbcState;

typedef struct {
    CbcState state;
    uint32_t consecutive_fault_periods;
    uint32_t fault_period_limit;
} CbcPolicy;

void Cbc_Init(CbcPolicy *policy, uint32_t fault_period_limit);
bool Cbc_Run(CbcPolicy *policy, bool safe_to_start);
void Cbc_Stop(CbcPolicy *policy);
void Cbc_Latch(CbcPolicy *policy);
/* Caller guarantees outputs are disabled and hardware fault clear was verified. */
bool Cbc_Clear(CbcPolicy *policy, bool hardware_clear_verified);
/* Serialize with STOP, severe fault, and the hardware rearm operation.
 * Call once per qualified safe boundary. trip is sticky evidence captured
 * before any W1C. active includes a still asserted current-limit source.
 * True requests one rearm attempt at this boundary only. A failed or
 * ambiguous platform rearm must be followed by Cbc_Latch. */
bool Cbc_OnBoundary(CbcPolicy *policy, bool trip, bool active, bool valid);

#endif
