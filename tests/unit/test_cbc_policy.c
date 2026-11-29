#include <assert.h>
#include "cbc_policy.h"

int main(void)
{
    CbcPolicy policy;
    Cbc_Init(&policy, 3u);
    assert(!Cbc_Run(&policy, false));
    assert(Cbc_Run(&policy, true));
    assert(!Cbc_OnBoundary(&policy, true, true, true));
    assert(policy.state == CBC_HOLD);
    assert(Cbc_OnBoundary(&policy, false, false, true));
    assert(policy.consecutive_fault_periods == 1u);
    assert(!Cbc_OnBoundary(&policy, false, false, true));
    assert(policy.consecutive_fault_periods == 0u);
    assert(Cbc_OnBoundary(&policy, true, false, true));
    assert(Cbc_OnBoundary(&policy, true, false, true));
    assert(!Cbc_OnBoundary(&policy, true, false, true));
    assert(policy.state == CBC_LATCHED);
    Cbc_Stop(&policy);
    assert(!Cbc_OnBoundary(&policy, false, false, true));
    assert(!Cbc_Run(&policy, true));
    assert(!Cbc_Clear(&policy, false));
    assert(Cbc_Clear(&policy, true));
    assert(policy.state == CBC_DISARMED);
    assert(!Cbc_OnBoundary(&policy, false, false, true));
    assert(Cbc_Run(&policy, true));
    assert(!Cbc_OnBoundary(&policy, false, false, false));
    assert(policy.state == CBC_LATCHED);
    assert(Cbc_Clear(&policy, true));
    assert(Cbc_Run(&policy, true));
    Cbc_Latch(&policy);
    assert(!Cbc_OnBoundary(&policy, true, false, true));
    assert(policy.state == CBC_LATCHED);
    assert(Cbc_Clear(&policy, true));
    assert(Cbc_Run(&policy, true));
    assert(!Cbc_OnBoundary(&policy, true, true, true));
    assert(!Cbc_OnBoundary(&policy, true, true, true));
    assert(!Cbc_OnBoundary(&policy, true, true, true));
    assert(policy.state == CBC_LATCHED);
    Cbc_Init(&policy, 0u);
    assert(!Cbc_Run(&policy, true));
    return 0;
}
