#include "cbc_policy.h"
/**
 * @file protection_manager.c
 * @brief 严重故障优先锁存；RUN、STOP、CLEAR互不隐式替代。
 * 任何失败均保留关闭请求；硬件FAIL负责首先异步关断，软件负责禁止重开。
 * 临界区串行化可屏蔽中断与主循环请求，不能消除硬件故障检查与置MOE竞态。
 */
#include "protection_manager.h"
#ifdef MOTOR_TIMING_TRACE
#include "../motor_monitor.h"
#endif
static ProtectionState state=BOOT_SAFE;
static ProtectionFaultInfo fault;
#define TRIP_FLAGS ((1u << 5) | (1u << 4))
/* 先尝试关输出，再锁存；关断失败优先作为返回原因。
 * 首次现场只存一次，后续轮询不得覆盖first_fault。调用方持有临界区。 */
static ProtectionResult latch(ProtectionResult reason, const ProtectionSnapshot *s)
{
    ProtectionResult off=LksProtection_SetMoe(0u);
    if (!fault.latched) fault.first_fault=*s;
    fault.latched=1u;
    fault.reason=(off == PROTECTION_OK) ? reason : off;
    state=FAULT_LATCHED;
    return fault.reason;
}
/* 检查顺序：有效故障证据 > 配置/读数资格阻塞 > MOE状态异常。
 * 无效RAW的占位0不能被解释为故障已撤销。
 * 函数可能关断并改变状态，不是无副作用的查询接口。 */
static ProtectionResult inspect_snapshot(const ProtectionSnapshot *s)
{
    if ((s->raw_valid && s->raw) || (s->mcpwm_readable && (s->eif & TRIP_FLAGS))) return latch(PROTECTION_FAULT,s); // 故障读取
    if (!s->mcpwm_readable || !s->raw_valid || !s->config_valid || s->blockers) return latch(PROTECTION_BLOCKED,s); // 阻塞读取
    if ((state == RUNNING && !s->moe) || (state != RUNNING && s->moe))
        return latch(PROTECTION_IO_ERROR,s);    // MOE异常
    return PROTECTION_OK;
}
static ProtectionResult inspect(ProtectionSnapshot *s)
{
    LksProtection_Read(s);
    return inspect_snapshot(s);
}
ProtectionResult Protection_Init(void)
{
    ProtectionResult r;
    ProtectionSnapshot s;
    uint32_t key=LksProtection_EnterCritical();
    /* Reinitialization must never erase a software fault latch. */
    if (state != BOOT_SAFE) { LksProtection_ExitCritical(key); return PROTECTION_INVALID; }
    /* 即使SDK清除了启动EIF，原boot证据仍可使初始化进入锁存态。 */
    state=CONFIGURING;
    r=LksProtection_Init(&fault.boot);
    LksProtection_Read(&s);
    if (fault.boot.mcpwm_readable && (fault.boot.eif & TRIP_FLAGS)) r=PROTECTION_FAULT;
    if (r != PROTECTION_OK) r=latch(r,&s);
    else { r=inspect(&s); if (r == PROTECTION_OK) state=DISARMED; }
    LksProtection_ExitCritical(key);
    return r;
}
ProtectionResult Protection_RequestRun(void)
{
    ProtectionSnapshot s;
    ProtectionResult r;
    uint32_t key=LksProtection_EnterCritical();
    r=inspect(&s);
    if (r == PROTECTION_OK) {
        if (state != DISARMED || fault.latched) r=PROTECTION_INVALID;
#ifndef LKS_BENCH_BUILD
        else if (!s.hardware_qualified) r=PROTECTION_BLOCKED;
#endif
        else {
            /* 资格与实际输入必须在平台接管前后再次检查。
             * 后检查不能证明不存在硬件重开窗口，资格门禁不能跳过。 */
            r=LksProtection_SetMoe(1u);
            if (r == PROTECTION_OK) { state=RUNNING; r=inspect(&s); }
            else r=latch(r,&s);
        }
    }
    LksProtection_ExitCritical(key);
    return r;
}
ProtectionResult Protection_RequestStop(void)
{
    ProtectionSnapshot s;
    ProtectionResult r;
    uint32_t key=LksProtection_EnterCritical();
    /* 先收集故障再STOP，避免普通停止掩盖已存在的锁存条件。 */
    r=inspect(&s);
    if (LksProtection_SetMoe(0u) != PROTECTION_OK) r=latch(PROTECTION_IO_ERROR,&s);
    if (r == PROTECTION_OK && !fault.latched && state == RUNNING) state=DISARMED;
    LksProtection_ExitCritical(key);
    return r;
}
ProtectionResult Protection_RequestClear(void)
{
    ProtectionSnapshot s;
    ProtectionResult r=PROTECTION_INVALID;
    uint32_t key=LksProtection_EnterCritical();
    LksProtection_Read(&s);
    if (state == FAULT_LATCHED && s.mcpwm_readable && s.raw_valid && !s.raw && !s.moe) {
        /* 已确认读数有效且源撤销，才允许进入清除阶段。
         * 平台清EIF后必须重读；重新置位或资格不满足均返回锁存。 */
        state=CLEAR_CHECK;
        r=LksProtection_ClearFail();
        if (r == PROTECTION_OK) r=inspect(&s);
        if (r == PROTECTION_OK) { fault.latched=0u; state=DISARMED; }
        else r=latch(r,&s);
    }
    LksProtection_ExitCritical(key);
    return r;
}
ProtectionResult Protection_Process(void)
{
    ProtectionSnapshot s;
    ProtectionResult r;
    uint32_t key=LksProtection_EnterCritical();
#ifdef MOTOR_TIMING_TRACE
    motor_trace_begin(TRACE_PROTECTION);
#endif
    LksProtection_ReadLocked(&s);
    r=inspect_snapshot(&s);
    /* 源撤销也不能靠普通周期检查清除锁存或恢复输出。 */
    if (fault.latched && r == PROTECTION_OK) r=fault.reason;
#ifdef MOTOR_TIMING_TRACE
    motor_trace_end(TRACE_PROTECTION);
#endif
    LksProtection_ExitCritical(key);
    return r;
}
ProtectionState Protection_GetState(void)
{
    uint32_t key=LksProtection_EnterCritical();
    ProtectionState s=state;
    LksProtection_ExitCritical(key);
    return s;
}
/** Keep boot and full first-fault snapshots out of periodic text queries. */
void Protection_ReadStatus(ProtectionStatus *out)
{
    uint32_t key=LksProtection_EnterCritical();
    LksProtection_StatusLocked(&out->carrier,&out->moe);
    out->latched=fault.latched;
    out->reason=fault.reason;
    out->eif=fault.first_fault.eif;
    out->raw=fault.first_fault.raw_valid ? fault.first_fault.raw : 2u;
    LksProtection_ExitCritical(key);
}

void Protection_GetFaultInfo(ProtectionFaultInfo *out)
{
    uint32_t key=LksProtection_EnterCritical();
    if (out != 0) *out=fault;
    LksProtection_ExitCritical(key);
}

void Cbc_Init(CbcPolicy *policy, uint32_t fault_period_limit)
{
    policy->state = CBC_DISARMED;
    policy->consecutive_fault_periods = 0u;
    policy->fault_period_limit = fault_period_limit;
}

bool Cbc_Run(CbcPolicy *policy, bool safe_to_start)
{
    if (policy->state != CBC_DISARMED || !safe_to_start ||
        policy->fault_period_limit == 0u) return false;
    policy->state = CBC_RUNNING;
    return true;
}

void Cbc_Stop(CbcPolicy *policy)
{
    if (policy->state == CBC_LATCHED) return;
    policy->state = CBC_DISARMED;
    policy->consecutive_fault_periods = 0u;
}

void Cbc_Latch(CbcPolicy *policy)
{
    policy->state = CBC_LATCHED;
}

bool Cbc_Clear(CbcPolicy *policy, bool hardware_clear_verified)
{
    if (policy->state != CBC_LATCHED || !hardware_clear_verified) return false;
    policy->state = CBC_DISARMED;
    policy->consecutive_fault_periods = 0u;
    return true;
}

bool Cbc_OnBoundary(CbcPolicy *policy, bool trip, bool active, bool valid)
{
    bool was_held = policy->state == CBC_HOLD;
    if (policy->state != CBC_RUNNING && !was_held) return false;
    if (!valid) {
        Cbc_Latch(policy);
        return false;
    }
    if (trip || active) {
        ++policy->consecutive_fault_periods;
        if (policy->consecutive_fault_periods >= policy->fault_period_limit) {
            Cbc_Latch(policy);
            return false;
        }
    } else if (!was_held) {
        policy->consecutive_fault_periods = 0u;
    }
    if (active) {
        policy->state = CBC_HOLD;
        return false;
    }
    policy->state = CBC_RUNNING;
    return trip || was_held;
}
