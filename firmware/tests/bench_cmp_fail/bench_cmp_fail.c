/**
 * @file bench_cmp_fail.c
 * @brief 记录初始化、STOP及快照，不写MOE，不调用A5后端。
 * 上层main先执行board_init_safe。未来硬件注入须另行满足物理隔离门槛；
 * 当前入口没有DAC注入、PWM输出、延迟测量或完整P0-P4序列。
 */
#include "bench_cmp_fail.h"
#include "board_init.h"
#include "lks32mc07x_lib.h"
volatile CmpFailBenchReport bench_cmp_fail_report;
volatile uint32_t g_m2_p0_ready;
volatile uint32_t g_m2_p1_probe_command; /* One-shot arm request. */
volatile uint32_t g_m2_p1_probe_state; /* 0=idle, 1=armed, 2=rejected */
volatile uint32_t g_m2_p1_eif;
volatile uint32_t g_m2_p1_moe;
volatile uint32_t g_m2_p0_stimulus; /* 0=low, 1=high; other values drive low */
volatile uint32_t g_m2_p0_raw=2u; /* 2 = unavailable */
#ifdef M2_P1_DYNAMIC
volatile uint32_t g_m2_p2_output; /* 0..5 = UP, UN, VP, VN, WP, WN */
volatile uint32_t g_m2_p2_active_output;
volatile uint32_t g_m2_p1_command; /* 1=start once, 2=abort */
volatile uint32_t g_m2_p1_state; /* 0=blocked, 1=ready, 2=active, 3=ended, 4=aborted */
volatile ProtectionSnapshot g_m2_p1_before_fault, g_m2_p1_before_release,
                            g_m2_p1_before_stop, g_m2_p1_after_stop;
volatile ProtectionResult g_m2_p1_result;
volatile uint32_t g_m2_p1_inject_tick, g_m2_p1_release_tick, g_m2_p1_stop_tick;
static uint32_t start_tick, phase;
#define P1_TICK_MASK 0x00ffffffu
#define P1_PRE_TICKS 96000u
#define P1_PULSE_TICKS 24000u
#define P1_HOLD_TICKS 96000u
#define H1_TICKS_PER_US 48u
volatile uint32_t g_m2_h1_pulse_us=500u;
volatile uint32_t g_m2_h1_offset_us;
static uint32_t h1_pre_ticks, h1_pulse_ticks;

static void p1_finish(uint32_t state)
{
    ProtectionSnapshot s;
    LksProtection_Read(&s);
    g_m2_p1_before_stop=s;
    g_m2_p1_stop_tick=(start_tick-SysTick->VAL)&P1_TICK_MASK;
    g_m2_p1_result=Protection_RequestStop();
    board_p0_stimulus_set(0u);
    LksProtection_Read(&s);
    g_m2_p1_after_stop=s;
    g_m2_p1_state=state;
}

/* Recovery stages: rejected RUN, CLEAR, explicit RUN, final STOP. */
typedef struct {
    ProtectionResult result;
    ProtectionState manager_state;
    ProtectionSnapshot registers;
} M2RecoveryStep;
volatile uint32_t g_m2_recovery_command;
volatile uint32_t g_m2_recovery_state; /* 0=idle, 1=running, 2=pass, 3=fail */
volatile M2RecoveryStep g_m2_recovery_steps[4];
volatile ProtectionSnapshot g_m2_recovery_before_release, g_m2_recovery_before_stop;
static uint32_t recovery_tick, recovery_edge_tick, recovery_phase;

static ProtectionSnapshot recovery_record(uint32_t index, ProtectionResult result)
{
    M2RecoveryStep step;
    step.result=result;
    step.manager_state=Protection_GetState();
    LksProtection_Read(&step.registers);
    g_m2_recovery_steps[index]=step;
    return step.registers;
}

static void recovery_finish(uint32_t passed)
{
    ProtectionResult result=Protection_RequestStop();
    ProtectionSnapshot s=recovery_record(3u,result);
    board_p0_stimulus_set(0u);
    g_m2_recovery_state=(passed && result==PROTECTION_FAULT &&
        Protection_GetState()==FAULT_LATCHED &&
        s.mcpwm_readable && !s.moe) ? 2u : 3u;
}

static void recovery_poll(void)
{
    uint32_t command=g_m2_recovery_command;
    ProtectionResult result;
    ProtectionSnapshot s;
    g_m2_recovery_command=0u;
    if (g_m2_recovery_state==1u) {
        uint32_t elapsed=(recovery_tick-SysTick->VAL)&P1_TICK_MASK;
        LksProtection_Read(&s);
        if (command==2u || !s.raw_valid || !s.config_valid ||
            elapsed>=P1_PRE_TICKS+P1_PULSE_TICKS+P1_HOLD_TICKS+48000u) {
            recovery_finish(0u);
        } else if (recovery_phase==0u) {
            if (s.raw || !s.moe || (s.eif & MCPWM0_EIF_FAIL1_IF_BIT)) {
                recovery_finish(0u);
            } else if (elapsed>=P1_PRE_TICKS) {
                board_p0_stimulus_set(1u);
                recovery_edge_tick=(recovery_tick-SysTick->VAL)&P1_TICK_MASK;
                recovery_phase=1u;
            }
        } else if (recovery_phase==1u && elapsed-recovery_edge_tick>=P1_PULSE_TICKS) {
            g_m2_recovery_before_release=s;
            board_p0_stimulus_set(0u);
            recovery_edge_tick=(recovery_tick-SysTick->VAL)&P1_TICK_MASK;
            recovery_phase=2u;
        } else if (recovery_phase==2u && elapsed-recovery_edge_tick>=P1_HOLD_TICKS) {
            g_m2_recovery_before_stop=s;
            recovery_finish(g_m2_recovery_before_release.raw &&
                !g_m2_recovery_before_release.moe &&
                (g_m2_recovery_before_release.eif & MCPWM0_EIF_FAIL1_IF_BIT) &&
                !s.raw && !s.moe && (s.eif & MCPWM0_EIF_FAIL1_IF_BIT));
        }
        return;
    }
    if (command!=1u || g_m2_p1_state!=3u || g_m2_recovery_state!=0u) return;
    result=Protection_RequestRun();
    s=recovery_record(0u,result);
    if (result!=PROTECTION_FAULT || Protection_GetState()!=FAULT_LATCHED ||
        !s.raw_valid || s.raw || s.moe || !(s.eif & MCPWM0_EIF_FAIL1_IF_BIT)) {
        recovery_finish(0u);
        return;
    }
    result=Protection_RequestClear();
    s=recovery_record(1u,result);
    if (result!=PROTECTION_OK || Protection_GetState()!=DISARMED ||
        !s.raw_valid || s.raw || s.moe || (s.eif & MCPWM0_EIF_FAIL1_IF_BIT)) {
        recovery_finish(0u);
        return;
    }
    result=Protection_RequestRun();
    s=recovery_record(2u,result);
    if (result!=PROTECTION_OK || Protection_GetState()!=RUNNING || !s.moe) {
        recovery_finish(0u);
        return;
    }
    recovery_tick=SysTick->VAL;
    g_m2_recovery_state=1u;
}

/* Keep protection polling out of the short stimulus window. CMP1/FAIL1
 * remains active while CPU interrupts are masked. */
static void p1_emit_short_pulse(void)
{
    uint32_t key=LksProtection_EnterCritical();
    uint32_t rise_tick;
    uint32_t fall_tick;
    board_p0_stimulus_set(1u);
    rise_tick=SysTick->VAL;
    while (((rise_tick-SysTick->VAL)&P1_TICK_MASK)<h1_pulse_ticks) {
        /* Wait against the hardware counter for this bounded interval. */
    }
    board_p0_stimulus_set(0u);
    fall_tick=SysTick->VAL;
    LksProtection_ExitCritical(key);
    g_m2_p1_inject_tick=(start_tick-rise_tick)&P1_TICK_MASK;
    g_m2_p1_release_tick=(start_tick-fall_tick)&P1_TICK_MASK;
}

static void p1_poll(void)
{
    uint32_t command=g_m2_p1_command;
    ProtectionSnapshot s;
    if (command) g_m2_p1_command=0u;
    if (g_m2_p1_state==1u && command==1u) {
        uint32_t selected=g_m2_p2_output;
        uint32_t pulse_us=g_m2_h1_pulse_us;
        uint32_t offset_us=g_m2_h1_offset_us;
        if (pulse_us==0u || pulse_us>500u || offset_us>100u) {
            g_m2_p1_result=PROTECTION_INVALID;
            g_m2_p1_state=4u;
            return;
        }
        h1_pre_ticks=P1_PRE_TICKS+offset_us*H1_TICKS_PER_US;
        h1_pulse_ticks=pulse_us*H1_TICKS_PER_US;
        if (!LksProtection_SelectBenchOutput(selected)) {
            g_m2_p1_result=PROTECTION_INVALID;
            g_m2_p1_state=4u;
            return;
        }
        g_m2_p2_active_output=selected;
        g_m2_p1_result=Protection_RequestRun();
        if (g_m2_p1_result!=PROTECTION_OK) {
            g_m2_p1_state=4u;
            return;
        }
        start_tick=SysTick->VAL;
        g_m2_p1_state=2u;
    }
    if (g_m2_p1_state!=2u) return;
    uint32_t elapsed=(start_tick-SysTick->VAL)&P1_TICK_MASK;
    LksProtection_Read(&s);
    if (command==2u || !s.raw_valid || !s.config_valid ||
        elapsed>=h1_pre_ticks+h1_pulse_ticks+P1_HOLD_TICKS+48000u) {
        p1_finish(4u);
        return;
    }
    if (phase==0u) {
        if (s.raw || !s.moe || (s.eif & MCPWM0_EIF_FAIL1_IF_BIT)) {
            p1_finish(4u);
        } else if (elapsed>=h1_pre_ticks) {
            g_m2_p1_before_fault=s;
            if (h1_pulse_ticks<=50u*H1_TICKS_PER_US) {
                /* Short mode observes FAIL1 after release and before STOP. */
                p1_emit_short_pulse();
                phase=2u;
            } else {
                board_p0_stimulus_set(1u);
                g_m2_p1_inject_tick=(start_tick-SysTick->VAL)&P1_TICK_MASK;
                phase=1u;
            }
        }
    } else if (phase==1u && elapsed-g_m2_p1_inject_tick>=h1_pulse_ticks) {
        g_m2_p1_before_release=s;
        board_p0_stimulus_set(0u);
        g_m2_p1_release_tick=(start_tick-SysTick->VAL)&P1_TICK_MASK;
        phase=2u;
    } else if (phase==2u && elapsed-g_m2_p1_release_tick>=P1_HOLD_TICKS) {
        p1_finish(3u);
    }
}
#endif

#if defined(M4_EXTERNAL_OC_BASELINE) && (!defined(M2_P1_DYNAMIC) || !defined(BENCH_TEST_CMP_FAIL) || defined(BENCH_DEBUG_UART))
#error "M4 external OC baseline requires the isolated CMP FAIL bench, M2 pad support and no UART"
#endif

#ifdef M4_EXTERNAL_OC_BASELINE
#include "bench_sixstep_output.h"

typedef enum {
    M4_BLOCKED, M4_READY, M4_ARMED, M4_TRIPPED, M4_ENDED, M4_ABORTED, M4_TIMED_OUT,
    M4_RESUMED, M4_RETRY_DONE, M4_SEQUENCE_LATCHED,
    M4_CLEARED, M4_RESTARTED, M4_RESTART_DONE
} M4BaselineState;

/* Watch commands are one-shot. Only one pad is muxed by the M2 backend. */
volatile uint32_t g_m4_command; /* 1=start, 2=stop, 3=explicit clear */
volatile uint32_t g_m4_pad;     /* 0..5 = UP, UN, VP, VN, WP, WN */
volatile uint32_t g_m4_physical_stop;
volatile uint32_t g_m4_cbc_enable;  /* 1=single, 2=alternate, 3=consecutive, 4=held OC, 5=CLEAR test. */
volatile ProtectionResult g_m4_cbc_result=PROTECTION_BLOCKED;
static uint32_t m4_held_oc_start;
volatile ProtectionResult g_m4_clear_result=PROTECTION_BLOCKED;
volatile ProtectionSnapshot g_m4_after_clear;
volatile uint32_t g_m4_pulse_count, g_m4_trip_count, g_m4_retry_count;
volatile ProtectionSnapshot g_m4_last_trip;
volatile uint32_t g_m4_sync_missed;
volatile int32_t g_m4_sync_missed_phase;
static uint32_t m4_cbc_enabled;
volatile uint32_t g_m4_sync_enable; /* Set before START with only P0.0 wired to OC. */
volatile uint32_t g_m4_sync_state;  /* 0=external, 1=pending, 2=high, 3=complete */
volatile uint32_t g_m4_sync_width_ticks;
volatile int32_t g_m4_sync_phase;
volatile M4BaselineState g_m4_state;
volatile ProtectionResult g_m4_result;
volatile ProtectionSnapshot g_m4_live, g_m4_first_trip, g_m4_after_stop;
static uint32_t m4_last_tick, m4_elapsed_ticks;
static uint32_t m4_start_level, m4_start_change_tick, m4_start_released;

#define M4_TEST_TICKS 240000000u /* 5 s at the nominal 48 MHz core clock. */
#define M4_TRIP_OBSERVATION_TICKS 96000u
#define M4_SYNC_SETTLE_TICKS 96000u
#define M4_SEQUENCE_TRIPS 3u
#define M4_SYNC_LATEST_PHASE (-40)
#define M4_CLEAR_TEST_HOLD_TICKS 480000000u /* 10 s at 48 MHz. */
#define M4_HELD_OC_TRIP_DEADLINE_TICKS 9600u /* 200 us at 48 MHz. */
#define M4_SYNC_PULSE_TICKS 480u /* 10 us at the nominal 48 MHz. */
#define M4_START_DEBOUNCE_TICKS 960000u /* 20 ms at 48 MHz. */

static uint32_t m4_start_pressed(void)
{
    uint32_t level=GPIO_ReadInputDataBit(GPIO2, GPIO_Pin_11)!=0u;
    uint32_t tick=SysTick->VAL;
    if (level!=m4_start_level) {
        m4_start_level=level;
        m4_start_change_tick=tick;
    }
    if (((m4_start_change_tick-tick)&P1_TICK_MASK)<M4_START_DEBOUNCE_TICKS)
        return 0u;
    if (level) {
        m4_start_released=1u;
        return 0u;
    }
    if (!m4_start_released) return 0u;
    m4_start_released=0u;
    return 1u;
}

static uint32_t m4_sync_poll(void)
{
    if (g_m4_sync_state!=1u || m4_elapsed_ticks>=M4_TEST_TICKS ||
        !(MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT) ||
        (MCPWM0_EIF & MCPWM0_EIF_FAIL1_IF_BIT) ||
        LksProtection_P0ReadRaw()!=0u) return 0u;

    if (g_m4_pulse_count==0u && m4_elapsed_ticks<M4_SYNC_SETTLE_TICKS)
        return 0u;
    /* Immediately after rearm we are in the next carrier. Alternate mode
     * waits for one fresh wrap, leaving this carrier healthy. */
    if (g_m4_pulse_count!=0u && m4_cbc_enabled==2u &&
        !(MCPWM0_IF0 & MCPWM0_IF0_T0_IF_BIT)) return 0u;

    uint32_t count=MCPWM0_CNT0 & 0xffffu;
    int32_t phase=count<0x8000u ? (int32_t)count : (int32_t)count-65536;
    if (phase>M4_SYNC_LATEST_PHASE && g_m4_pulse_count!=0u) {
        g_m4_sync_missed=1u;
        g_m4_sync_missed_phase=phase;
        return 0u;
    }
    /* Start during UP high, well before its +600 falling edge. */
    if (phase < -500 || phase > M4_SYNC_LATEST_PHASE || bench_sixstep_stop_requested())
        return 0u;
    g_m4_sync_phase=phase;
    board_p0_stimulus_set(1u);
    uint32_t rise=SysTick->VAL;
    ++g_m4_pulse_count;
    g_m4_sync_state=2u;
    if (m4_cbc_enabled>=4u) {
        m4_held_oc_start=rise;
        return 0u;
    }
    /* Keep pulse timing separate from register snapshots and Watch updates.
     * CMP1/FAIL1 remains active throughout this bounded loop. */
    uint32_t stopped=0u;
    while (((rise-SysTick->VAL)&P1_TICK_MASK)<M4_SYNC_PULSE_TICKS) {
        stopped=bench_sixstep_stop_requested();
        if (stopped) break;
    }
    board_p0_stimulus_set(0u);
    g_m4_sync_width_ticks=(rise-SysTick->VAL)&P1_TICK_MASK;
    g_m4_sync_state=3u;
    return stopped;
}

static void m4_release_oc(void)
{
    if (g_m4_sync_state!=0u) board_p0_stimulus_set(0u);
    if (m4_cbc_enabled>=4u && g_m4_sync_state==2u) {
        g_m4_sync_width_ticks=m4_elapsed_ticks;
        g_m4_sync_state=3u;
    }
}

static void m4_finish(M4BaselineState state)
{
    ProtectionSnapshot snapshot;
    g_m4_result=Protection_RequestStop();
    LksProtection_Read(&snapshot);
    if (m4_cbc_enabled==5u && state==M4_SEQUENCE_LATCHED &&
        g_m4_sync_state==2u && g_m4_result==PROTECTION_FAULT &&
        Protection_GetState()==FAULT_LATCHED && snapshot.raw_valid &&
        snapshot.raw && !snapshot.moe && !(snapshot.tclk & MCPWM0_TCLK_BASE_CNT0_EN_BIT) &&
        (snapshot.eif & MCPWM0_EIF_FAIL1_IF_BIT)) {
        /* Keep the test stimulus asserted after PWM is safely stopped. */
        g_m4_live=snapshot;
    } else {
        if (m4_cbc_enabled==5u && state==M4_SEQUENCE_LATCHED)
            state=M4_ABORTED;
        m4_release_oc();
        LksProtection_Read(&snapshot);
    }
    g_m4_after_stop=snapshot;
    g_m4_state=state;
}

static void m4_baseline_init(void)
{
    ProtectionResult initialized;
    GPIO_InitTypeDef gpio;
    bench_sixstep_stop_input_init();
    GPIO_PinAFConfig(GPIO2, GPIO_PinSource_11, AF0_GPIO);
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin=GPIO_Pin_11;
    gpio.GPIO_Mode=GPIO_Mode_IN;
    gpio.GPIO_PuPd=GPIO_PuPd_UP;
    GPIO_Init(GPIO2, &gpio);
    initialized=Protection_Init();
    g_m4_result=Protection_RequestStop();
    if (initialized!=PROTECTION_OK || g_m4_result!=PROTECTION_OK) return;

    SysTick->LOAD=P1_TICK_MASK;
    SysTick->VAL=0u;
    SysTick->CTRL=SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    m4_start_level=GPIO_ReadInputDataBit(GPIO2, GPIO_Pin_11)!=0u;
    m4_start_change_tick=SysTick->VAL;
    g_m4_state=M4_READY;
}

static void m4_baseline_poll(void)
{
    ProtectionSnapshot snapshot;
    uint32_t command=g_m4_command;
    uint32_t tick;
    if (command) g_m4_command=0u;
    g_m4_physical_stop=bench_sixstep_stop_requested();
    if (m4_cbc_enabled==5u && g_m4_state==M4_SEQUENCE_LATCHED &&
        g_m4_sync_state==2u) {
        tick=SysTick->VAL;
        m4_elapsed_ticks+=(m4_last_tick-tick)&P1_TICK_MASK;
        m4_last_tick=tick;
        if (m4_elapsed_ticks>=M4_CLEAR_TEST_HOLD_TICKS ||
            g_m4_physical_stop || command==2u)
            m4_release_oc();
    }
    if (g_m4_physical_stop || command==2u) {
        if (g_m4_state==M4_READY || g_m4_state==M4_ARMED ||
            g_m4_state==M4_TRIPPED || g_m4_state==M4_RESUMED ||
            g_m4_state==M4_CLEARED || g_m4_state==M4_RESTARTED)
            m4_finish(M4_ABORTED);
        return;
    }
    if (command==3u) {
        if (m4_cbc_enabled==5u && g_m4_state==M4_SEQUENCE_LATCHED &&
            g_m4_sync_state==2u && LksProtection_P0ReadRaw()!=1u) {
            /* The held-input experiment is invalid if OC failed to stay high. */
            g_m4_clear_result=PROTECTION_INVALID;
            m4_finish(M4_ABORTED);
            return;
        }
        if (g_m4_state!=M4_SEQUENCE_LATCHED) {
            g_m4_clear_result=PROTECTION_INVALID;
            return;
        }
        g_m4_clear_result=Protection_RequestClear();
        LksProtection_Read(&snapshot);
        g_m4_after_clear=snapshot;
        if (g_m4_clear_result==PROTECTION_OK) {
            /* Discard any held START. CLEAR must not produce an output pulse. */
            m4_start_released=0u;
            m4_start_level=GPIO_ReadInputDataBit(GPIO2, GPIO_Pin_11)!=0u;
            m4_start_change_tick=SysTick->VAL;
            g_m4_state=M4_CLEARED;
        }
        return;
    }
    if (g_m4_state==M4_CLEARED) {
        if (command==1u || m4_start_pressed()) {
            if (bench_sixstep_stop_requested()) {
                m4_finish(M4_ABORTED);
                return;
            }
            g_m4_result=Protection_RequestRun();
            if (g_m4_result!=PROTECTION_OK) {
                m4_finish(M4_ABORTED);
                return;
            }
            m4_last_tick=SysTick->VAL;
            m4_elapsed_ticks=0u;
            g_m4_state=M4_RESTARTED;
        }
        return;
    }
    if (g_m4_state==M4_READY && (command==1u || m4_start_pressed())) {
        uint32_t pad=g_m4_pad;
        uint32_t sync=g_m4_sync_enable;
        uint32_t cbc=g_m4_cbc_enable;
        if (sync>1u || cbc>5u || (cbc && !sync) || (sync && pad!=0u) ||
            !LksProtection_SelectBenchOutput(pad)) {
            m4_finish(M4_ABORTED);
            return;
        }
        m4_cbc_enabled=cbc;
        if (sync) {
            board_p0_stimulus_init();
            g_m4_sync_state=1u;
        }
        if (bench_sixstep_stop_requested()) {
            m4_finish(M4_ABORTED);
            return;
        }
        g_m4_result=Protection_RequestRun();
        if (g_m4_result!=PROTECTION_OK) {
            m4_finish(M4_ABORTED);
            return;
        }
        m4_last_tick=SysTick->VAL;
        m4_elapsed_ticks=0u;
        g_m4_state=M4_ARMED;
    }
    if (g_m4_state!=M4_ARMED && g_m4_state!=M4_TRIPPED &&
        g_m4_state!=M4_RESUMED && g_m4_state!=M4_RESTARTED) return;

    /* Each foreground poll is shorter than one 24-bit SysTick wrap. */
    tick=SysTick->VAL;
    m4_elapsed_ticks+=(m4_last_tick-tick)&P1_TICK_MASK;
    m4_last_tick=tick;
    if (m4_cbc_enabled && g_m4_state==M4_RESUMED && g_m4_sync_state==1u) {
        /* Poll the carrier directly until the follow-up shot is emitted. */
        if (m4_sync_poll()) {
            g_m4_physical_stop=1u;
            m4_finish(M4_ABORTED);
        } else if (g_m4_sync_state==1u &&
                   (g_m4_sync_missed || m4_elapsed_ticks>=M4_TRIP_OBSERVATION_TICKS ||
                    !(MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT) ||
                    (MCPWM0_EIF & MCPWM0_EIF_FAIL1_IF_BIT))) {
            g_m4_sync_missed=1u;
            m4_finish(M4_ABORTED);
        }
        if (g_m4_state!=M4_RESUMED || g_m4_sync_state==1u) return;
    }
    LksProtection_Read(&snapshot);
    g_m4_live=snapshot;
    if (!snapshot.config_valid || !snapshot.raw_valid) {
        m4_finish(M4_ABORTED);
        return;
    }
    if (g_m4_state==M4_RESTARTED) {
        if (!snapshot.moe || snapshot.raw || (snapshot.eif & MCPWM0_EIF_FAIL1_IF_BIT))
            m4_finish(M4_ABORTED);
        else if (m4_elapsed_ticks>=M4_TEST_TICKS)
            m4_finish(M4_RESTART_DONE);
        return;
    }
    if ((g_m4_state==M4_ARMED || g_m4_state==M4_RESUMED) &&
        (snapshot.eif & MCPWM0_EIF_FAIL1_IF_BIT)) {
        if ((g_m4_state==M4_RESUMED && g_m4_sync_state!=3u) ||
            (m4_cbc_enabled && g_m4_pulse_count!=g_m4_trip_count+1u)) {
            m4_finish(M4_ABORTED);
            return;
        }
        if (g_m4_trip_count==0u) g_m4_first_trip=snapshot;
        g_m4_last_trip=snapshot;
        ++g_m4_trip_count;
        if (m4_cbc_enabled==3u && g_m4_trip_count>=M4_SEQUENCE_TRIPS) {
            m4_finish(snapshot.moe ? M4_ABORTED : M4_SEQUENCE_LATCHED);
            return;
        }
        if (m4_cbc_enabled) MCPWM0_IF0=MCPWM0_IF0_T0_IF_BIT;
        m4_last_tick=SysTick->VAL;
        m4_elapsed_ticks=0u;
        g_m4_state=M4_TRIPPED;
    }
    if (m4_cbc_enabled>=4u && g_m4_sync_state==2u) {
        if (g_m4_state==M4_TRIPPED) {
            if (!snapshot.raw || snapshot.moe ||
                !(snapshot.eif & MCPWM0_EIF_FAIL1_IF_BIT))
                m4_finish(M4_ABORTED);
            else if (m4_elapsed_ticks>=M4_TRIP_OBSERVATION_TICKS)
                m4_finish(M4_SEQUENCE_LATCHED);
        } else if (((m4_held_oc_start-SysTick->VAL)&P1_TICK_MASK)
                   >=M4_HELD_OC_TRIP_DEADLINE_TICKS) {
            m4_finish(M4_ABORTED);
        }
        return;
    }
    if (g_m4_state==M4_ARMED && m4_sync_poll()) {
        g_m4_physical_stop=1u;
        m4_finish(M4_ABORTED);
        return;
    }
    if (g_m4_state==M4_RESUMED) {
        if (!snapshot.moe || snapshot.raw || (snapshot.eif & MCPWM0_EIF_FAIL1_IF_BIT))
            m4_finish(M4_ABORTED);
        else if (g_m4_trip_count==(m4_cbc_enabled==1u ? 1u : M4_SEQUENCE_TRIPS)) {
            if (m4_elapsed_ticks>=M4_TRIP_OBSERVATION_TICKS)
                m4_finish(M4_RETRY_DONE);
        } else if (m4_elapsed_ticks>=M4_TRIP_OBSERVATION_TICKS) {
            m4_finish(M4_ABORTED);
        }
        return;
    }
    if (g_m4_state==M4_TRIPPED) {
        if (m4_cbc_enabled && !snapshot.moe && !snapshot.raw &&
            m4_elapsed_ticks<M4_TRIP_OBSERVATION_TICKS) {
            g_m4_cbc_result=LksProtection_M4RetryUpAtT0();
            if (g_m4_cbc_result==PROTECTION_OK) {
                m4_last_tick=SysTick->VAL;
                m4_elapsed_ticks=0u;
                ++g_m4_retry_count;
                if (m4_cbc_enabled>1u && g_m4_trip_count<M4_SEQUENCE_TRIPS) {
                    if (m4_cbc_enabled==2u) MCPWM0_IF0=MCPWM0_IF0_T0_IF_BIT;
                    g_m4_sync_state=1u;
                }
                g_m4_state=M4_RESUMED;
                return;
            }
            if (g_m4_cbc_result==PROTECTION_FAULT) {
                m4_finish(M4_ABORTED);
                return;
            }
        }
        if (snapshot.moe) m4_finish(M4_ABORTED);
        else if (m4_elapsed_ticks>=M4_TRIP_OBSERVATION_TICKS)
            m4_finish(M4_ENDED);
    } else if (m4_elapsed_ticks>=M4_TEST_TICKS) {
        m4_finish(M4_TIMED_OUT);
    }
}
#endif

void bench_cmp_fail_init(void)
{
#ifdef M4_EXTERNAL_OC_BASELINE
    m4_baseline_init();
    return;
#endif
    ProtectionSnapshot s;
    ProtectionFaultInfo f;
    bench_cmp_fail_report.completed=0u;
    bench_cmp_fail_report.raw=BENCH_BLOCKED;
    bench_cmp_fail_report.hardware_fail=BENCH_BLOCKED;
    bench_cmp_fail_report.latch=BENCH_BLOCKED;
    bench_cmp_fail_report.clear_run=BENCH_BLOCKED;
    /* 即使初始化BLOCKED，也发STOP并记录其原因；不静默忽略失败。
     * 四个测试状态不因初始化返回而自动改为PASS。 */
    bench_cmp_fail_report.init_result=Protection_Init();
    bench_cmp_fail_report.stop_result=Protection_RequestStop();
#ifdef M2_P1_DYNAMIC
    if (bench_cmp_fail_report.init_result==PROTECTION_OK &&
        bench_cmp_fail_report.stop_result==PROTECTION_OK) {
        board_p0_stimulus_init();
        SysTick->LOAD=P1_TICK_MASK;
        SysTick->VAL=0u;
        SysTick->CTRL=SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
        g_m2_p1_state=1u;
    }
#endif
    LksProtection_Read(&s);
    Protection_GetFaultInfo(&f);
    bench_cmp_fail_report.registers=s;
    bench_cmp_fail_report.fault=f;
    /* Debugger-visible report. No injection, pin AF routing or RUN while blocked. */
    /* MOE读数为1时报告异常；读数无效时仍为BLOCKED而非PASS。
     * 此处没有测量六路pad，不可用MOE值替代物理默认态验收。 */
    if (s.moe) bench_cmp_fail_report.hardware_fail=BENCH_FAIL;
    /* Require confirmed disabled PWM before initializing the analog diagnostic. */
    if (bench_cmp_fail_report.init_result==PROTECTION_BLOCKED &&
        bench_cmp_fail_report.stop_result==PROTECTION_BLOCKED &&
        s.safe_config_matches)
        g_m2_p0_ready=LksProtection_P0Init();
    if (g_m2_p0_ready) board_p0_stimulus_init();
    bench_cmp_fail_report.completed=1u;
}
void bench_cmp_fail_poll(void)
{
#ifdef M4_EXTERNAL_OC_BASELINE
    m4_baseline_poll();
    return;
#endif
#ifdef M2_P1_DYNAMIC
    p1_poll();
    recovery_poll();
    if (g_m2_p1_state!=2u && g_m2_recovery_state!=1u) (void)Protection_Process();
    return;
#endif
    (void)Protection_Process();
    if (g_m2_p0_ready) {
        uint32_t raw=LksProtection_P0ReadRaw();
        if (g_m2_p1_probe_command==1u) {
            g_m2_p1_probe_command=0u;
            if (g_m2_p1_probe_state==0u)
                g_m2_p1_probe_state=(g_m2_p0_stimulus==0u &&
                    LksProtection_P1ProbeArm()) ? 1u : 2u;
        }
        if (g_m2_p1_probe_state==1u) {
            ProtectionSnapshot s;
            LksProtection_Read(&s);
            g_m2_p1_eif=s.eif;
            g_m2_p1_moe=s.mcpwm_readable ? s.moe : 2u;
            if (!s.mcpwm_readable || s.moe) g_m2_p1_probe_state=2u;
        }
        board_p0_stimulus_set(raw != 2u && g_m2_p1_probe_state != 2u &&
                              g_m2_p0_stimulus == 1u);
        g_m2_p0_raw=raw;
    }
    /* This blocked bench never requests RUN; manager retains safe shutdown. */
}
