/**
 * @file motor_runtime.c
 * @brief Motor state, synchronous sampling and foreground task dispatch.
 * @version V0.2.0-rc1 (development candidate)
 */
#include "motor_runtime.h"
#include "board_init.h"
#include "board_trial.h"
#include "../platform/lks32mc071/lks_clock.h"
#include "../common/fixed_schedule.h"
#include "motor_monitor.h"
#include "../platform/lks32mc071/lks_motor_pwm.h"
#include "protection/cbc_policy.h"
#include "lks32mc07x_lib.h"
#include "protection/protection_manager.h"
#include "diagnostic/diagnostic.h"
#include "../platform/lks32mc071/lks_current_sample.h"
#include "../platform/lks32mc071/lks_uart.h"
#include "../motor/commutation/sixstep_table.h"
#if defined(M2_P1_DYNAMIC) || defined(M4_EXTERNAL_OC_BASELINE) || defined(BENCH_DEBUG_UART) || defined(BENCH_TEST_CURRENT_SAMPLE) || defined(BENCH_TEST_CMP_FAIL)
#error Incompatible motor and bench configurations
#endif

static MotorState state;
static CbcPolicy cbc;
static MotorParameters parameters={1u,0u,0u,0u};
const MotorParameters *motor_parameters(void) { return &parameters; }
/* PWM and ADC share this data on serialized interrupts.
 * Foreground snapshots and validity checks run with those interrupts masked. */
/* Single writer (ADC). Foreground copies only under the IRQ revision check. */
typedef struct {
    uint32_t pwm_cycle, calibration_version;
    uint16_t word;
    uint8_t sector, raw_mask, valid_mask;
} RawSample;
static RawSample frame;
static uint16_t code_limit[CURRENT_PHASES];
static uint32_t sample_count, timing_faults, frame_epoch;
static bool frame_current;
static LksCurrentSampler sampler;
static CurrentCalibration calibration; /* version zero until measured */
static uint32_t cycle, armed_at, stream_epoch;
/* PWM owns expiry, accepted arms and reason 4. Serialized finish counts timely raw frames.
 * Zero margin means no accepted arm yet. Never consumed by control. */
static volatile uint32_t expired_windows, accepted_arms, late_arms, adc_received, min_margin;

bool motor_window_stats(MotorWindowStats *out)
{
    uint32_t revision=motor_irq_revision();
    __DMB();
    out->ticks=lks_clock_peek();
    out->boundaries=cycle;
    out->expired=expired_windows;
    out->armed=accepted_arms;
    out->late=late_arms;
    out->completed=adc_received;
    out->min_margin=min_margin;
    __DMB();
    return revision==motor_irq_revision();
}
static uint8_t sector, requested_sector, requested_sink;
static bool arm_retry_used;
static volatile uint16_t requested_duty;
static bool pending, adc_ready;
static uint32_t startup_at, sample_at, queued_at;
enum { MOTOR_CLOCK_HZ=48000000u, STATE_PERIOD_TICKS=48000u };
static bool realtime_enabled;
#ifdef MOTOR_TIMING_TRACE
/* PWM IRQ owns this scratch record. No bulk copy on successful cycles. */
static MotorTimingTrace attempt;
/* Watch after STOP. Successful-path segments, ticks including probe reads. */
static volatile struct {
    uint32_t pwm_to_stage, pwm_start_commit, adc_validate, adc_finish, adc_publish;
} segment_max;
static void trace_elapsed(volatile uint32_t *maximum, uint32_t start)
{
    uint32_t ticks=(start-SysTick->VAL)&0xffffffu;
    if (ticks>*maximum) *maximum=ticks;
}

static void publish_arm_fault(unsigned reason, LksCurrentPwmEvent event)
{
    attempt.cycle=cycle;
    attempt.reason=reason;
    attempt.after=event.tick;
    attempt.adc_flags=ADC0->IF;
    attempt.conditions=reason==3u ? TRACE_ARM_FAILED :
        ((event.tick>=0 ? TRACE_COMPARE : 0u) |
         (event.boundary ? TRACE_BOUNDARY : 0u) |
         (event.tick<0 && !event.boundary ? TRACE_PERIOD : 0u));
    motor_trace_publish(&attempt);
}
#endif
static uint16_t applied_duty;
static uint32_t stop_reason, stop_detail;
static uint32_t stage_cycle;

static void record_sample_fault(uint32_t reason, int16_t tick)
{
    motor_monitor_fault((MotorSampleFault){reason,cycle,ADC0->IF,MCPWM0_IF0,tick,stage_cycle});
    ++timing_faults;
}

enum { STOP_REQUEST=1, STOP_INPUT, STOP_SCHEDULER, STOP_STAGE_TIMEOUT,
       STOP_PROTECTION, STOP_SAMPLING, STOP_STAGE_REJECTED, STOP_STARTUP, STOP_FIXED_TIMEOUT,
       STOP_ALIGN_COMPLETE, STOP_ALIGN_TIMEOUT, STOP_OPEN_TIMING, STOP_BEMF_LOST, STOP_TRANSFER, STOP_ENERGY, STOP_HOLD_COMPLETE };
/* 48 MHz, one pole pair. The physical ceiling is NOT a release limit.
 * Keep the proven low-speed open profile. Allow a separate, conservative
 * 5 ms tracking floor, above break, commit and two fresh carrier slots. */
enum { OPEN_MIN_INTERVAL_TICKS=10u*STATE_PERIOD_TICKS,
       RAMP_MIN_TICKS=10u*STATE_PERIOD_TICKS,
       CLOSED_MIN_TICKS=5u*STATE_PERIOD_TICKS,
       PHYSICAL_MIN_TICKS=(MOTOR_CLOCK_HZ+8999u)/9000u,
       EXEC_MIN_TICKS=4u*MOTOR_PWM_PERIOD_TICKS,
       CLOSED_MAX_TICKS=0x3fffffffu };
static uint32_t launch_budget, transfer_budget;
static uint32_t target_hold_ticks, takeover_timeout_ticks;
/** Serialized motor IRQs. STOP invalidates the outstanding acquisition. */
static volatile struct {
    uint32_t due, confirmed, max_delay, discarded, count;
    bool awaiting, discard;
} step;
static uint32_t open_interval, open_due; /* Closed loop reuses the single deadline only after a valid edge. */
static MotorAlignParameters align_profile;
static MotorStartupRamp startup_ramp;
static uint32_t ramp_at, startup_phase_at, startup_centihz;
static bool ready_after_update;
static uint32_t align_total, initial_ms;
static bool voltage_profile(const MotorStartupRamp *v)
{
    if (!v->initial_duty && !v->target_duty && !v->align_rise_ms) return true;
    return v->align_rise_ms && v->align_rise_ms<=40000u &&
        sixstep_duty_valid(align_profile.duty_permille) &&
        v->initial_duty>=align_profile.duty_permille && v->target_duty>=v->initial_duty &&
        v->target_duty<=parameters.max_duty_permille && sixstep_duty_valid(v->target_duty);
}
enum { STARTUP_TICK_SCALE=MOTOR_CLOCK_HZ/6u*100u,
       STARTUP_TICKS_PER_MS=MOTOR_CLOCK_HZ/1000u };

static void stop_with_reason(uint32_t reason, uint32_t detail)
{
    uint32_t key=LksProtection_EnterCritical();
    if (!stop_reason) {
        stop_reason=reason;
        stop_detail=detail;
    }
    motor_request_stop();
    LksProtection_ExitCritical(key);
}

void motor_stop_status(uint32_t *reason, uint32_t *detail)
{
    uint32_t key=LksProtection_EnterCritical();
    *reason=stop_reason;
    *detail=stop_detail;
    LksProtection_ExitCritical(key);
}
static bool start_sampling(void);
static bool sample_protection_ok(void);

static MotorBemfSettings bemf;
static struct {
    uint32_t applied, last_edge, interval;
    uint8_t phase, consecutive;
    bool rising, accepted;
} tracking;
static volatile uint16_t speed_duty;
static volatile uint32_t event_revision;

/** Same-priority motor writers cannot interrupt one another. */
static uint32_t runtime_revision(void)
{
    return motor_irq_revision()+event_revision;
}

static bool tracking_bemf(void)
{
    return state==MOTOR_BEMF_TRANSITION || state==MOTOR_CLOSED_LOOP;
}

bool motor_configure_bemf(const MotorBemfSettings *settings)
{
    if ((state!=MOTOR_IDLE && state!=MOTOR_STOP) || pending) return false;
    if (settings && (settings->required_edges<2u || settings->required_edges>16u || !settings->blank_ticks ||
        !settings->tolerance_ticks || settings->tolerance_ticks>=CLOSED_MIN_TICKS/4u ||
        settings->blank_ticks>=CLOSED_MIN_TICKS/2u-settings->tolerance_ticks))
        return false;
    if (settings && !lks_bemf_inputs()) return false;
    if (!settings && bemf.required_edges) lks_step_cancel();
    bemf=settings ? *settings : (MotorBemfSettings){0};
    return true;
}

bool motor_speed_duty(uint16_t duty)
{
    if (!duty || duty>parameters.max_duty_permille || !sixstep_duty_valid(duty)) return false;
    uint32_t key=LksProtection_EnterCritical();
    bool accepted=state==MOTOR_CLOSED_LOOP;
    if (accepted) speed_duty=duty;
    LksProtection_ExitCritical(key);
    return accepted;
}

uint32_t motor_speed_rpm(void)
{
    uint32_t revision=runtime_revision();
    __DMB();
    uint32_t interval=tracking.interval;
    __DMB();
    if (revision!=runtime_revision() || state!=MOTOR_CLOSED_LOOP || !interval || !parameters.pole_pairs) return 0;
    return (MOTOR_CLOCK_HZ*10u/interval)/parameters.pole_pairs;
}

static bool automatic_commutation(void)
{
    return state==MOTOR_OPEN_LOOP || state==MOTOR_AUTO_OPEN ||
        state==MOTOR_RAMP_UP || state==MOTOR_OPEN_LOOP_READY || tracking_bemf();
}

static bool active(void)
{
    return state==MOTOR_STARTUP || state==MOTOR_RUN || state==MOTOR_FIXED_SECTOR ||
        state==MOTOR_ALIGN || state==MOTOR_AUTO_ALIGN || automatic_commutation();
}

/** Stop the finite hold when the software time budget expires, including across wrap. */
static bool fixed_sector_expired(uint32_t now)
{
    if (state!=MOTOR_FIXED_SECTOR || now-startup_at<parameters.start_timeout_ticks)
        return false;
    stop_with_reason(STOP_FIXED_TIMEOUT,now-startup_at);
    return true;
}

/** Stop after alignment without automatically starting a commutation sequence. */
static bool alignment_expired(uint32_t now)
{
    if (state!=MOTOR_ALIGN) return false;
    MotorAlignResult result=align_result(now,startup_at,align_profile.hold_ticks,
                                        parameters.start_timeout_ticks);
    if (result==ALIGN_HOLDING) return false;
    stop_with_reason(result==ALIGN_COMPLETE ? STOP_ALIGN_COMPLETE : STOP_ALIGN_TIMEOUT,
                     now-startup_at);
    return true;
}

/** A valid frame must belong to the applied sector and include its sink phase. */
static bool sample_usable(void)
{
    SixstepState phases;
    if (!frame_current || motor_clock()-sample_at>=MOTOR_FRAME_MAX_AGE_TICKS ||
        frame.sector!=sector || !sixstep_get(sector,&phases)) return false;
    uint8_t sink=phases.sink_phase;
#ifdef V03_LOGIC_ONLY
    /* A usable raw slot is never a calibrated current measurement. */
    return frame.raw_mask==(1u<<sink) && motor_applied_sector==sector;
#else
    int32_t delta=current_decode_adc(frame.word,false)-calibration.phase[sink].zero_code;
    int32_t limit=code_limit[sink];
    return frame.calibration_version==calibration.version &&
        frame.valid_mask==(1u<<sink) && delta>=-limit && delta<=limit;
#endif
}

bool motor_load_calibration(const CurrentCalibration *measured)
{
#ifdef V03_LOGIC_ONLY
    (void)measured;
    return false;
#else
    if (state!=MOTOR_STOP || realtime_enabled || pending || !measured ||
        !measured->version || measured->version<=calibration.version) return false;
    for (unsigned i=0;i<CURRENT_PHASES;i++) {
        const CurrentPhaseCalibration *c=&measured->phase[i];
        if (c->zero_code<=-2047 || c->zero_code>=2047 ||
            !c->microamps_per_code || c->microamps_per_code==INT32_MIN) return false;
    }
    calibration=*measured;
    frame_current=false;
    ++frame_epoch;
    parameters.max_current_ma=0u; /* require fresh LIMITS and recomputation */
    return true;
#endif
}

bool motor_configure(const MotorParameters *next)
{
    if (!next || (state!=MOTOR_STOP && state!=MOTOR_IDLE) || pending ||
        !next->pole_pairs || !sixstep_duty_valid(next->max_duty_permille) ||
        !next->max_duty_permille ||
#ifdef V03_LOGIC_ONLY
        next->max_current_ma!=0u ||
#else
        !next->max_current_ma ||
#endif
        !next->start_timeout_ticks || next->start_timeout_ticks>=0x80000000u) return false;
    /* Calibration is immutable during a run. Round down, including negative slopes. */
    for (unsigned i=0;i<CURRENT_PHASES;++i) {
        int64_t scale=calibration.phase[i].microamps_per_code;
        if (scale<0) scale=-scale;
        int64_t codes=scale ? (int64_t)next->max_current_ma*1000/scale : 0;
        code_limit[i]=(uint16_t)(codes>4095 ? 4095 : codes);
    }
    parameters=*next;
    return true;
}
volatile uint8_t motor_applied_sector=255u;

MotorState motor_state(void) { return state; }

uint32_t motor_clock(void) { return lks_clock_now(); }

void motor_request_stop(void)
{
    uint32_t key=LksProtection_EnterCritical();
    if (!stop_reason) stop_reason=board_stop_pressed() ? STOP_INPUT : STOP_REQUEST;
    realtime_enabled=false;
    step.awaiting=step.discard=false;
    lks_step_cancel();
    tracking.consecutive=0;
    tracking.accepted=false;
    speed_duty=0;
    ready_after_update=false;
    if (adc_ready) {
        lks_current_cancel(&sampler);
        NVIC_DisableIRQ(MCPWM0_IRQn);
        (void)lks_motor_pwm_boundary_irq(false);
    }
    ProtectionResult result=Protection_RequestStop();
    pending=false;
    frame_current=false;
    ++frame_epoch;
    Cbc_Stop(&cbc);
    /* Process may have latched and removed MOE before this second read. */
    state=result==PROTECTION_OK && state!=MOTOR_FAULT &&
        Protection_GetState()!=FAULT_LATCHED ? MOTOR_STOP : MOTOR_FAULT;
    if (state==MOTOR_FAULT) Cbc_Latch(&cbc);
    LksProtection_ExitCritical(key);
}

bool motor_request_clear(void)
{
    if (board_stop_pressed()) return false;
    if (state!=MOTOR_STOP) {
        if (state!=MOTOR_FAULT || board_stop_pressed() || Protection_RequestClear()!=PROTECTION_OK)
            return false;
        if (!Cbc_Clear(&cbc,true)) return false;
    }
    state=MOTOR_IDLE;
    motor_applied_sector=255u;
    applied_duty=0;
    uint32_t key=LksProtection_EnterCritical();
    stop_reason=stop_detail=0u;
    bool ready=start_sampling();
    LksProtection_ExitCritical(key);
    if (!ready) {
        motor_request_stop();
        return false;
    }
    return true;
}

/** Check the total configured budget before requesting any output. */
static bool auto_profile_valid(void)
{
    if (!align_valid(&align_profile,parameters.start_timeout_ticks) ||
        !startup_ramp_valid(&startup_ramp,STARTUP_TICK_SCALE,RAMP_MIN_TICKS))
        return false;
    uint32_t interval=startup_sector_ticks(STARTUP_TICK_SCALE,
                                           (uint32_t)startup_ramp.initial_hz*100u);
    if (!voltage_profile(&startup_ramp)) return false;
    uint64_t align=(uint64_t)align_profile.hold_ticks+
        (uint64_t)startup_ramp.align_rise_ms*STARTUP_TICKS_PER_MS;
    uint64_t budget=align+3u*interval+
        (uint64_t)startup_ramp.ramp_ms*STARTUP_TICKS_PER_MS+STATE_PERIOD_TICKS;
    /* Do not shorten a requested trajectory to fit the independent trial limit. */
    uint32_t tail=bemf.required_edges ? takeover_timeout_ticks : target_hold_ticks;
    if (budget+tail>=parameters.start_timeout_ticks || interval<OPEN_MIN_INTERVAL_TICKS)
        return false;
    align_total=(uint32_t)align;
    initial_ms=interval/STARTUP_TICKS_PER_MS;
    launch_budget=(uint32_t)budget;
    return true;
}

/** Serialize the start gate and state publication with PWM/ADC events. */
static bool request_start(MotorState next_state, uint8_t expected_sector, uint32_t interval)
{
#ifdef V03_STAGE_PROBE
    return false; /* Preload only. No start command may request MOE. */
#endif
    ProtectionSnapshot safety;
    uint32_t key=LksProtection_EnterCritical();
    LksProtection_Read(&safety);
    bool ready=state==MOTOR_IDLE && !pending && !board_stop_pressed() &&
               safety.hardware_qualified && applied_duty && applied_duty<=parameters.max_duty_permille &&
               parameters.start_timeout_ticks && sample_usable();
    if ((next_state==MOTOR_FIXED_SECTOR || next_state==MOTOR_ALIGN ||
         next_state==MOTOR_AUTO_ALIGN || next_state==MOTOR_OPEN_LOOP) &&
        (expected_sector>=6u || expected_sector!=motor_applied_sector ||
         frame.calibration_version!=calibration.version)) {
        ready=false;
    }
    if ((next_state==MOTOR_ALIGN || next_state==MOTOR_AUTO_ALIGN) &&
        (!align_valid(&align_profile,parameters.start_timeout_ticks) ||
         applied_duty!=((next_state==MOTOR_AUTO_ALIGN && startup_ramp.align_rise_ms) ? 100u : align_profile.duty_permille))) ready=false;
    if (next_state==MOTOR_AUTO_ALIGN && !auto_profile_valid()) ready=false;
    if (next_state==MOTOR_OPEN_LOOP &&
        (interval<OPEN_MIN_INTERVAL_TICKS || interval>=parameters.start_timeout_ticks ||
         parameters.start_timeout_ticks-interval<=STATE_PERIOD_TICKS)) ready=false;
    const BoardTrial *trial=board_trial();
    if (!trial || !trial->max_ticks || parameters.max_duty_permille>trial->max_permille ||
        parameters.start_timeout_ticks>trial->max_ticks) ready=false;
#ifdef V03_LOGIC_ONLY
    if ((next_state!=MOTOR_AUTO_ALIGN && next_state!=MOTOR_OPEN_LOOP) ||
        bemf.required_edges || parameters.max_current_ma || calibration.version) ready=false;
#else
    if (!calibration.version || !parameters.max_current_ma || !trial ||
        trial->measured.version!=calibration.version || parameters.max_current_ma>trial->max_ma)
        ready=false;
    for (unsigned i=0;ready && i<CURRENT_PHASES;i++) {
        if (trial->measured.phase[i].zero_code!=calibration.phase[i].zero_code ||
            trial->measured.phase[i].microamps_per_code!=calibration.phase[i].microamps_per_code ||
            !code_limit[i]) ready=false;
    }
#endif
    if (ready) {
        uint32_t started_at=motor_clock();
        ready=Protection_RequestRun()==PROTECTION_OK && Cbc_Run(&cbc,true);
        if (ready && !board_stop_pressed()) {
            startup_at=next_state==MOTOR_STARTUP ? motor_clock() : started_at;
            startup_phase_at=startup_at;
            startup_centihz=0u;
            if (next_state==MOTOR_OPEN_LOOP) {
                open_interval=interval;
                open_due=started_at+interval;
            }
            if (next_state==MOTOR_AUTO_ALIGN) {
                startup_centihz=(uint32_t)startup_ramp.initial_hz*100u;
                open_interval=startup_sector_ticks(STARTUP_TICK_SCALE,startup_centihz);
                open_due=started_at+align_total+open_interval;
                ramp_at=open_due+open_interval;
                ready_after_update=false;
            }
            state=next_state;
            if (state==MOTOR_AUTO_ALIGN) lks_step_timer(align_total);
            else if (state==MOTOR_OPEN_LOOP) lks_step_timer(open_due-motor_clock());
        } else {
            ready=false;
            motor_request_stop();
        }
    }
    LksProtection_ExitCritical(key);
    return ready;
}

bool motor_request_start(void)
{
    return request_start(MOTOR_STARTUP,0u,0u);
}

bool motor_request_fixed_sector(uint8_t expected_sector)
{
    return request_start(MOTOR_FIXED_SECTOR,expected_sector,0u);
}

bool motor_configure_align(const MotorAlignParameters *profile)
{
    uint32_t key=LksProtection_EnterCritical();
    bool valid=(state==MOTOR_STOP || state==MOTOR_IDLE) && !pending &&
        align_valid(profile,0x7fffffffu) &&
        profile->duty_permille<=parameters.max_duty_permille;
    if (valid) align_profile=*profile;
    LksProtection_ExitCritical(key);
    return valid;
}

bool motor_request_align(void)
{
    return request_start(MOTOR_ALIGN,align_profile.sector,0u);
}

bool motor_request_open_loop(uint8_t expected_sector, uint32_t interval_ticks)
{
    return request_start(MOTOR_OPEN_LOOP,expected_sector,interval_ticks);
}

bool motor_configure_startup_ramp(const MotorStartupRamp *ramp)
{
    uint32_t key=LksProtection_EnterCritical();
    bool valid=(state==MOTOR_STOP || state==MOTOR_IDLE) && !pending &&
        startup_ramp_valid(ramp,STARTUP_TICK_SCALE,RAMP_MIN_TICKS) && voltage_profile(ramp);
    if (valid) startup_ramp=*ramp;
    LksProtection_ExitCritical(key);
    return valid;
}

bool motor_configure_timing(uint32_t hold_ms, uint32_t transfer_ms)
{
    if ((state!=MOTOR_STOP && state!=MOTOR_IDLE) || pending ||
        hold_ms>0x7fffffffu/STARTUP_TICKS_PER_MS ||
        transfer_ms>0x7fffffffu/STARTUP_TICKS_PER_MS) return false;
    target_hold_ticks=hold_ms*STARTUP_TICKS_PER_MS;
    takeover_timeout_ticks=transfer_ms*STARTUP_TICKS_PER_MS;
    return true;
}

bool motor_request_auto_start(void)
{
    return request_start(MOTOR_AUTO_ALIGN,align_profile.sector,0u);
}

/** Only the disarmed initial map is staged at T0. */
bool motor_request_sector(uint8_t next, uint16_t duty)
{
    SixstepState phases;
    if (!sixstep_get(next,&phases) || !sixstep_duty_valid(duty)) return false;
    uint32_t key=LksProtection_EnterCritical();
    bool accepted=state==MOTOR_IDLE && !pending && adc_ready && !board_stop_pressed();
    if (accepted) {
        requested_sector=next;
        requested_sink=phases.sink_phase;
        requested_duty=duty;
        queued_at=motor_clock();
        pending=true;
    }
    LksProtection_ExitCritical(key);
    return accepted;
}

/** Route the confirmed map's floating phase. */
static void begin_bemf_sector(uint32_t now)
{
    SixstepState phases;
    if (!sixstep_get(sector,&phases)) {
        stop_with_reason(STOP_BEMF_LOST,sector);
        return;
    }
    bool rising=bemf.sector_zero_rising ^ ((sector & 1u)!=0u);
    if (!lks_bemf_select(phases.floating_phase,rising)) {
        stop_with_reason(STOP_BEMF_LOST,sector);
        return;
    }
    tracking.phase=phases.floating_phase;
    tracking.rising=rising;
    tracking.applied=now;
    tracking.accepted=false;
}

bool motor_bemf_edge(uint8_t phase, bool rising, uint32_t captured)
{
    if (state==MOTOR_RAMP_UP && bemf.required_edges && phase==tracking.phase &&
        rising==tracking.rising && captured-tracking.applied>=bemf.blank_ticks &&
        captured-tracking.applied<=open_interval && sample_protection_ok()) {
        tracking.last_edge=captured;
        lks_bemf_mask(); /* Observe only. The ramp never transfers on an unqualified edge. */
        return false;
    }
    if (!tracking_bemf() || pending || tracking.accepted ||
        phase!=tracking.phase || rising!=tracking.rising) return false;
    ++event_revision;
    if (!sample_protection_ok()) return false;
    /* A late edge must not erase an expired transfer deadline before T0. */
    if (state==MOTOR_BEMF_TRANSITION && motor_clock()-startup_phase_at>=transfer_budget) {
        stop_with_reason(STOP_TRANSFER,motor_clock()-startup_phase_at);
        return false;
    }
    uint32_t age=captured-tracking.applied;
    uint32_t half=open_interval/2u;
    if (age<bemf.blank_ticks || age<half-bemf.tolerance_ticks ||
        age>half+bemf.tolerance_ticks || motor_clock()-captured>=half) return false;
    uint32_t interval=tracking.consecutive ? captured-tracking.last_edge : open_interval;
    if (interval<CLOSED_MIN_TICKS || interval<PHYSICAL_MIN_TICKS ||
        interval<EXEC_MIN_TICKS || interval>CLOSED_MAX_TICKS ||
        interval>open_interval+bemf.tolerance_ticks ||
        interval+bemf.tolerance_ticks<open_interval) return false;
    tracking.last_edge=captured;
    tracking.interval=interval;
    tracking.accepted=true;
    lks_bemf_mask();
    if (tracking.consecutive<bemf.required_edges) ++tracking.consecutive;
    if (tracking.consecutive==bemf.required_edges) {
        if (state!=MOTOR_CLOSED_LOOP) startup_phase_at=captured;
        state=MOTOR_CLOSED_LOOP;
        open_interval=interval;
        open_due=captured+interval/2u;
    }
    uint32_t remaining=open_due-motor_clock();
    if (remaining>=0x80000000u) {
        stop_with_reason(STOP_OPEN_TIMING,0u-remaining);
        return false;
    }
    lks_step_timer(remaining);
    return true;
}

/** TIMER1 alone advances sectors. Other callers only enforce deadlines. */
static bool service_commutation(uint32_t now, bool timer_event)
{
    if (!automatic_commutation() && state!=MOTOR_AUTO_ALIGN) return false;
    if (board_stop_pressed()) {
        stop_with_reason(STOP_INPUT,0u);
        return true;
    }
    /* The legacy parameter remains a hard, absolute energy ceiling. */
    if (now-startup_at>=parameters.start_timeout_ticks) {
        stop_with_reason(state==MOTOR_CLOSED_LOOP ? STOP_ENERGY : STOP_STARTUP,now-startup_at);
        return true;
    }
    if (state==MOTOR_AUTO_ALIGN && now-startup_at>=align_total+STATE_PERIOD_TICKS) {
        stop_with_reason(STOP_ALIGN_TIMEOUT,now-startup_at);
        return true;
    }
    if ((state==MOTOR_AUTO_OPEN || state==MOTOR_RAMP_UP) && now-startup_at>=launch_budget) {
        stop_with_reason(STOP_STARTUP,now-startup_at);
        return true;
    }
    if (state==MOTOR_OPEN_LOOP_READY && target_hold_ticks &&
        now-startup_phase_at>=target_hold_ticks) {
        stop_with_reason(STOP_HOLD_COMPLETE,now-startup_phase_at);
        return true;
    }
    if (state==MOTOR_BEMF_TRANSITION && now-startup_phase_at>=transfer_budget) {
        stop_with_reason(STOP_TRANSFER,now-startup_phase_at);
        return true;
    }
    if (state==MOTOR_AUTO_ALIGN) {
        if (now-startup_at<align_total) return false;
        state=MOTOR_AUTO_OPEN;
        startup_phase_at=now;
    }
    if (tracking_bemf() && !pending && !tracking.accepted &&
        now-tracking.applied>open_interval/2u+bemf.tolerance_ticks) {
        stop_with_reason(STOP_BEMF_LOST,sector);
        return true;
    }
    if (state==MOTOR_CLOSED_LOOP && !tracking.accepted) return false;
    uint32_t late=now-open_due;
    if (late>=0x80000000u) return false;
    if (late>=MOTOR_PWM_PERIOD_TICKS || pending) {
        stop_with_reason(STOP_OPEN_TIMING,late);
        return true;
    }
    if (!timer_event) return false;
    if (tracking_bemf() && !tracking.accepted) {
        stop_with_reason(STOP_BEMF_LOST,sector);
        return true;
    }
    uint16_t duty=state==MOTOR_CLOSED_LOOP && speed_duty ? speed_duty : applied_duty;
    uint8_t next;
    SixstepState map;
    if (!sixstep_next(sector,0u,&next) || !sixstep_get(next,&map) ||
        step.awaiting || !sample_usable() || !duty || duty>parameters.max_duty_permille ||
        Protection_GetState()!=RUNNING || !sample_protection_ok() ||
        !lks_motor_pwm_adjacent(sector,next) || !sample_protection_ok()) {
        if (realtime_enabled) stop_with_reason(STOP_STAGE_REJECTED,sector);
        return true;
    }
    step.due=open_due;
    step.confirmed=motor_clock();
    uint32_t delay=step.confirmed-step.due;
    if (delay>step.max_delay) step.max_delay=delay;
    if (delay>=MOTOR_PWM_PERIOD_TICKS) {
        stop_with_reason(STOP_OPEN_TIMING,delay);
        return true;
    }
    ++step.count;
    step.discard=sampler.pending;
    step.awaiting=true;
    frame_current=false;
    stream_epoch=++frame_epoch;
    sector=motor_applied_sector=next;
    requested_sink=map.sink_phase;
    if (state==MOTOR_CLOSED_LOOP && speed_duty) requested_duty=duty;
    stage_cycle=cycle;
    if (!tracking_bemf()) {
        uint32_t ramp_elapsed=open_due-ramp_at;
        if (state!=MOTOR_OPEN_LOOP && ramp_elapsed<0x80000000u) {
            uint32_t elapsed_ms=ramp_elapsed/STARTUP_TICKS_PER_MS;
            startup_centihz=startup_frequency(&startup_ramp,elapsed_ms);
            open_interval=startup_sector_ticks(STARTUP_TICK_SCALE,startup_centihz);
            if (state!=MOTOR_OPEN_LOOP_READY) {
                if (state!=MOTOR_RAMP_UP) startup_phase_at=now;
                state=MOTOR_RAMP_UP;
                ready_after_update=elapsed_ms>=startup_ramp.ramp_ms;
            }
        }
        open_due+=open_interval;
    } else if (state==MOTOR_BEMF_TRANSITION) open_due+=open_interval;
    if (ready_after_update) {
        if (startup_ramp.target_duty) requested_duty=startup_ramp.target_duty;
        ready_after_update=false;
        state=bemf.required_edges ? MOTOR_BEMF_TRANSITION : MOTOR_OPEN_LOOP_READY;
        tracking.consecutive=0;
        transfer_budget=takeover_timeout_ticks ? takeover_timeout_ticks :
            (bemf.required_edges+1u)*open_interval;
        startup_phase_at=step.confirmed;
    }
    if (tracking_bemf()) begin_bemf_sector(step.confirmed);
    else if (bemf.required_edges && state==MOTOR_RAMP_UP) begin_bemf_sector(step.confirmed);
    return true;
}

void motor_commutation_timer(void)
{
    if (!realtime_enabled || pending ||
        (!automatic_commutation() && state!=MOTOR_AUTO_ALIGN)) return;
    ++event_revision;
    if (!sample_protection_ok()) return;
    (void)service_commutation(motor_clock(),true);
    if (!realtime_enabled) return;
    uint32_t due=state==MOTOR_AUTO_ALIGN ? startup_at+align_total :
        tracking_bemf() && !tracking.accepted ?
        tracking.applied+open_interval/2u+bemf.tolerance_ticks+1u : open_due;
    uint32_t remaining=due-motor_clock();
    if (remaining<0x80000000u) lks_step_timer(remaining);
    else stop_with_reason(STOP_OPEN_TIMING,0u-remaining);
}

#ifndef TEST_MOTOR_IRQ
/** Consume only owned flags on the shared comparator vector. */
void motor_cmp_irq(void)
{
    if (!(CMP->IE & CMP_IE_CMP0_IE_BIT) || !(CMP->IF & CMP_IF_CMP0_IF_BIT)) return;
    uint32_t captured=motor_clock();
    bool rising=(CMP->DATA & CMP_DATA_CMP0_RAW_DATA_BIT)!=0u;
    CMP->IF=CMP_IF_CMP0_IF_BIT;
    (void)motor_bemf_edge(tracking.phase,rising,captured);
}

void motor_timer1_irq(void)
{
    if (!(UTIMER1->IF & TIMER1_IF_ZC_IF_BIT)) return;
    UTIMER1->CFG=0u;
    UTIMER1->IF=TIMER1_IF_ZC_IF_BIT;
    motor_commutation_timer();
}
#endif

/** Apply the queued output map while MOE is closed. */
static void apply_boundary(void)
{
    if (!pending) return;
    if (sampler.streaming) lks_current_cancel(&sampler);
    MotorStageResult result=lks_motor_pwm_stage(requested_sector, requested_duty);
    if (result==MOTOR_STAGE_LATE) return;
    if (result!=MOTOR_STAGE_APPLIED) {
        stop_with_reason(STOP_STAGE_REJECTED,result);
        return;
    }
    ++frame_epoch;
    pending=false;
    frame_current=false;
    sector=requested_sector;
    motor_applied_sector=sector;
    applied_duty=requested_duty;
    stage_cycle=cycle;
}

/** Discard a broken sampling epoch on the existing protection/STOP path. */
static void reject_sample(uint32_t reason, int16_t tick)
{
    record_sample_fault(reason,tick);
    frame_current=false;
    lks_current_cancel(&sampler);
    if (active()) stop_with_reason(STOP_SAMPLING,reason);
}

static bool sample_protection_ok(void)
{
    if (board_stop_pressed()) {
        stop_with_reason(STOP_INPUT,0u);
        return false;
    }
    if (MCPWM0_EIF & (MCPWM0_EIF_FAIL1_IF_BIT | MCPWM0_EIF_FAIL0_IF_BIT)) {
        stop_with_reason(STOP_PROTECTION,MCPWM0_EIF);
        return false;
    }
    return true;
}


/** @brief Commit the PWM boundary and prepare its synchronous sample. */
static void service_pwm(void)
{
#ifdef MOTOR_TIMING_TRACE
    uint32_t segment_start=SysTick->VAL;
#endif
    LksCurrentPwmEvent event=lks_current_pwm_event();
    if (!event.boundary) return;
    uint32_t now=motor_clock();
    lks_current_ack_pwm_event(event);
    if (state==MOTOR_FIXED_SECTOR || state==MOTOR_ALIGN) {
        if (board_stop_pressed()) {
            stop_with_reason(STOP_INPUT,0u);
            return;
        }
        if (fixed_sector_expired(now) || alignment_expired(now)) return;
    }
    if (!sample_protection_ok()) return;
    if (now-sample_at>=MOTOR_FRAME_MAX_AGE_TICKS) frame_current=false;
    uint32_t gap=now-armed_at;
    if (sampler.pending || (sampler.streaming && (gap<=MOTOR_PWM_HALF_PERIOD_TICKS ||
        gap>=MOTOR_PWM_PERIOD_TICKS+MOTOR_PWM_HALF_PERIOD_TICKS))) {
        reject_sample(1u,event.tick);
        if (!realtime_enabled) return;
    }
    ++cycle;
    if (cycle-frame.pwm_cycle>1u) frame_current=false;
    if (event.tick < -MOTOR_PWM_HALF_PERIOD_TICKS || event.tick>=MOTOR_STAGE_LATEST) {
        ++expired_windows;
        if (sampler.streaming) reject_sample(1u,event.tick);
        return;
    }
    if (service_commutation(now,false)) return;
    if (step.awaiting || (active() && requested_duty!=applied_duty)) {
        if ((step.awaiting && (step.discard || !sampler.streaming || !lks_current_stream_ready() ||
            !lks_current_stream_select(&sampler,sector,requested_sink))) ||
            (requested_duty!=applied_duty && !lks_motor_pwm_duty(requested_duty))) {
            reject_sample(3u,event.tick);
            return;
        }
        applied_duty=requested_duty;
        event=lks_current_pwm_event();
        if (event.boundary || event.tick>=MOTOR_STAGE_LATEST ||
            motor_clock()-now>=MOTOR_PWM_HALF_PERIOD_TICKS) {
            ++late_arms;
            reject_sample(4u,event.tick);
            return;
        }
    }
    bool staging=pending;
#ifdef V03_STAGE_PROBE
    if (staging) stage_probe.entry=event.tick;
#endif
    apply_boundary();
#ifdef MOTOR_TIMING_TRACE
    trace_elapsed(&segment_max.pwm_to_stage,segment_start);
#endif
    if (state==MOTOR_STOP || state==MOTOR_FAULT) return;
    /* A new channel may only start in a later, verified PWM window. */
    if (staging) return;
    bool starting=!sampler.streaming;
    if (starting) {
#ifdef MOTOR_TIMING_TRACE
        attempt.before_time=SysTick->VAL;
        attempt.before=(int16_t)MCPWM0_CNT0;
#endif
        /* Start or resume only after a fresh idle/flag check with TADC gated. */
        if (!lks_current_stream_ready()) {
            record_sample_fault(3u,event.tick);
#ifdef MOTOR_TIMING_TRACE
            attempt.after_time=SysTick->VAL;
            publish_arm_fault(3u,lks_current_pwm_event());
#endif
            if (arm_retry_used) stop_with_reason(STOP_SAMPLING,3u);
            arm_retry_used=true;
            return;
        }
        if (sampler.trigger.sector!=sector &&
            !lks_current_stream_select(&sampler,sector,requested_sink)) {
            reject_sample(3u,event.tick);
            return;
        }
        stream_epoch=frame_epoch;
        event=lks_current_pwm_event();
        if (event.tick<0 && !event.boundary) {
            lks_current_stream_enable(&sampler);
            event=lks_current_pwm_event();
        }
#ifdef MOTOR_TIMING_TRACE
        attempt.after_time=SysTick->VAL;
#endif
        if (event.tick>=0 || event.boundary || !sampler.streaming ||
            motor_clock()-now>=MOTOR_PWM_PERIOD_TICKS) {
            ++late_arms;
#ifdef MOTOR_TIMING_TRACE
            publish_arm_fault(4u,event);
#endif
            reject_sample(4u,event.tick);
            if (arm_retry_used && realtime_enabled) stop_with_reason(STOP_SAMPLING,4u);
            arm_retry_used=true;
            return;
        }
#ifdef MOTOR_TIMING_TRACE
        trace_elapsed(&segment_max.pwm_start_commit,attempt.before_time);
#endif
        uint32_t margin=(uint32_t)-event.tick;
        if (!min_margin || margin<min_margin) min_margin=margin;
    }
    armed_at=now;
    sampler.trigger.pwm_cycle=cycle;
    sampler.pending=true;
    ++accepted_arms;
}

/** Foreground requests, scheduler and diagnostic_poll are serialized.
 * Serial motor IRQs invalidate the copy before diagnostic expansion.
 * Validate before consuming any result, including torn 64-bit fields. */
static bool snapshot(DiagnosticSnapshot *out)
{
    uint32_t events=event_revision;
    uint32_t revision=runtime_revision();
    __DMB();
    RawSample sample=frame;
    out->sample_count=sample_count;
    out->timing_faults=timing_faults;
    out->frame_epoch=frame_epoch;
    out->frame_current=frame_current;
    out->running=active();
    out->motor_state=(uint8_t)state;
    out->applied_sector=motor_applied_sector;
    bool running_startup=active() && state!=MOTOR_RUN;
    bool has_command=automatic_commutation();
    uint32_t now=lks_clock_peek();
    out->applied_duty_permille=state==MOTOR_STOP || state==MOTOR_FAULT ? 0u : applied_duty;
    out->command_centihz=has_command ? startup_centihz : 0u;
    out->sector_interval_ticks=has_command ? open_interval : 0u;
    out->phase_elapsed_ticks=running_startup ? now-startup_phase_at : 0u;
    out->startup_elapsed_ticks=running_startup ? now-startup_at : 0u;
    out->stop_reason=stop_reason;
    out->stop_detail=stop_detail;
    bool fresh=state!=MOTOR_STOP && state!=MOTOR_FAULT && !pending &&
        now-sample_at<MOTOR_FRAME_MAX_AGE_TICKS;
    __DMB();
    if (revision!=runtime_revision()) return false;
    CurrentTrigger trigger=current_trigger(sample.pwm_cycle,sample.sector,true,false,&calibration);
    uint16_t words[CURRENT_PHASES]={sample.word,sample.word,sample.word};
    uint8_t received=sample.calibration_version==calibration.version ? sample.raw_mask : 0u;
    out->frame=current_sample(&trigger,words,received,false,sample.pwm_cycle,1u);
    out->frame_current=out->frame_current && out->frame.valid_mask && fresh &&
        out->frame.sector==out->applied_sector &&
        out->frame.calibration_version==calibration.version;
    out->startup_current_valid=out->frame_current && calibration.version!=0u;
    __DMB();
    return events==event_revision && out->frame_epoch==frame_epoch && out->motor_state==(uint8_t)state &&
        (!out->frame_current || frame_current);
}

bool motor_startup_result(bool success)
{
    uint32_t key=LksProtection_EnterCritical();
    bool ready=state==MOTOR_STARTUP && !pending;
    if (ready) {
        ready=success && !board_stop_pressed() && sample_usable() && Protection_Process()==PROTECTION_OK;
        if (ready) state=MOTOR_RUN;
        else motor_request_stop();
    } else if (!success && state==MOTOR_STARTUP) motor_request_stop();
    LksProtection_ExitCritical(key);
    return ready;
}


/** @brief Hardware T0 owns cycle advancement and trigger setup. */
void motor_pwm_irq(void)
{
    uint32_t start=SysTick->VAL;
    if (realtime_enabled) {
#ifdef MOTOR_TIMING_TRACE
        attempt.entry=(int16_t)MCPWM0_CNT0;
        attempt.entry_time=start;
#endif
        service_pwm();
        motor_monitor_irq(true,start);
    }
}

/** @brief Publish only a fresh completion for the applied sampling epoch. */
static void service_adc(void)
{
#ifdef MOTOR_TIMING_TRACE
    uint32_t segment_start=SysTick->VAL;
#endif
    if (!sample_protection_ok()) return;
    LksCurrentPwmEvent event=lks_current_pwm_event();
    if (!sampler.streaming || !sampler.pending || stream_epoch!=frame_epoch ||
        sampler.trigger.pwm_cycle!=cycle ||
        (!step.discard && (sampler.trigger.sector!=sector ||
        (motor_applied_sector!=UINT8_MAX && sampler.trigger.sector!=motor_applied_sector))) ||
        event.boundary || event.tick<0) {
        reject_sample(1u,event.tick);
        return;
    }
#ifdef MOTOR_TIMING_TRACE
    trace_elapsed(&segment_max.adc_validate,segment_start);
    segment_start=SysTick->VAL;
#endif
    uint16_t word;
    if (!lks_current_stream_read(&sampler,&word)) {
        ++sample_count;
        reject_sample(2u,event.tick);
        return;
    }
#ifdef MOTOR_TIMING_TRACE
    trace_elapsed(&segment_max.adc_finish,segment_start);
    segment_start=SysTick->VAL;
#endif
    ++sample_count;
    uint8_t mask=sampler.trigger.phase_mask;
    if (!sampler.trigger.in_window || (mask!=1u && mask!=2u && mask!=4u) ||
        sampler.trigger.calibration.version!=calibration.version) {
        reject_sample(2u,event.tick);
        return;
    }
    unsigned phase=mask==1u ? 0u : (mask==2u ? 1u : 2u);
    uint16_t raw=word>>4;
#ifdef V03_LOGIC_ONLY
    (void)phase;
    bool valid=false;
    bool raw_ok=raw!=2048u && raw!=2047u;
#else
    const CurrentPhaseCalibration *cal=&calibration.phase[phase];
    bool valid=calibration.version && raw!=2048u && raw!=2047u && cal->microamps_per_code &&
        cal->zero_code>=-2048 && cal->zero_code<=2047;
#endif
    event=lks_current_pwm_event();
    if (event.boundary || event.tick<0 || motor_clock()-armed_at>=MOTOR_PWM_COUNT_SPAN_TICKS) {
        reject_sample(1u,event.tick);
        return;
    }
    if (!sample_protection_ok()) return;
    if (step.discard) {
        /* The outstanding slot belongs to the old sink. Enforce its limit. */
        step.discard=false;
        ++adc_received;
        ++step.discarded;
#ifdef V03_LOGIC_ONLY
        if (!raw_ok) stop_with_reason(STOP_SAMPLING,mask);
#else
        int32_t delta=current_decode_adc(word,false)-cal->zero_code;
        if (active() && (!valid || delta>code_limit[phase] || delta<-(int32_t)code_limit[phase]))
            stop_with_reason(STOP_SAMPLING,mask);
#endif
        return;
    }
    step.awaiting=false;
    frame=(RawSample){cycle,calibration.version,word,sector,mask,valid ? mask : 0u};
    ++adc_received;
    arm_retry_used=false;
#ifdef V03_LOGIC_ONLY
    frame_current=raw_ok;
#else
    frame_current=frame.valid_mask!=0u;
#endif
    if (frame_current) sample_at=armed_at;
    if (active() && !pending && !sample_usable()) stop_with_reason(STOP_SAMPLING,frame.valid_mask);
#ifdef MOTOR_TIMING_TRACE
    trace_elapsed(&segment_max.adc_publish,segment_start);
#endif
}

void motor_adc_irq(void)
{
    uint32_t start=SysTick->VAL;
    if (realtime_enabled) {
#ifdef MOTOR_TIMING_TRACE
        motor_trace_begin(TRACE_ADC);
#endif
        service_adc();
        motor_monitor_irq(false,start);
#ifdef MOTOR_TIMING_TRACE
        motor_trace_end(TRACE_ADC);
#endif
    } else ADC0->IE=0u;
}

/** 1 ms foreground command, consumed at T0. The initial dwell blends
 * alignment into the starting voltage before the first forced step. */
static uint16_t voltage_command(MotorState phase,uint32_t now)
{
    if (!startup_ramp.align_rise_ms) return 0u;
    uint32_t age=now-startup_at;
    uint16_t next;
    if (phase==MOTOR_AUTO_ALIGN) {
        next=startup_voltage(100u,align_profile.duty_permille,
            age/STARTUP_TICKS_PER_MS,startup_ramp.align_rise_ms);
    } else if (phase==MOTOR_AUTO_OPEN || phase==MOTOR_RAMP_UP) {
        uint32_t ramp_age=now-ramp_at;
        if (ramp_age>=0x80000000u)
            next=startup_voltage(align_profile.duty_permille,startup_ramp.initial_duty,
                (age-align_total)/STARTUP_TICKS_PER_MS,(uint16_t)initial_ms);
        else next=startup_voltage(startup_ramp.initial_duty,startup_ramp.target_duty,
            ramp_age/STARTUP_TICKS_PER_MS,startup_ramp.ramp_ms);
    } else return 0u;
    if (next>parameters.max_duty_permille) next=parameters.max_duty_permille;
    return next;
}

/** Check protection and startup supervision every nominal millisecond. */
static void motor_state_task(void)
{
    if (state!=MOTOR_FAULT && Protection_Process()!=PROTECTION_OK) {
        stop_with_reason(STOP_PROTECTION,0u);
        return;
    }
    /* Foreground owns profiles and launch times. Drop a stale calculation
     * if a motor IRQ changed state or committed a new sector. */
    MotorState phase=state;
    uint32_t epoch=frame_epoch;
    __DMB();
    uint16_t command=voltage_command(phase,motor_clock());
    __DMB();
    uint32_t key=LksProtection_EnterCritical();
#ifdef MOTOR_TIMING_TRACE
    motor_trace_begin(TRACE_STATE);
#endif
    uint32_t now=motor_clock();
    if (fixed_sector_expired(now) || alignment_expired(now) || service_commutation(now,false)) {
#ifdef MOTOR_TIMING_TRACE
        motor_trace_end(TRACE_STATE);
#endif
        LksProtection_ExitCritical(key);
        return;
    }
    if (command && phase==state && epoch==frame_epoch) requested_duty=command;
    if (state==MOTOR_STARTUP && now-startup_at>=parameters.start_timeout_ticks)
        stop_with_reason(STOP_STARTUP,now-startup_at);
    else if (active() && step.awaiting) {
        if (now-step.confirmed>=MOTOR_FRAME_MAX_AGE_TICKS)
            stop_with_reason(STOP_SAMPLING,0u);
    }
    else if (active() && !sample_usable())
        stop_with_reason(STOP_SAMPLING,frame.valid_mask);
#ifdef MOTOR_TIMING_TRACE
    motor_trace_end(TRACE_STATE);
#endif
    LksProtection_ExitCritical(key);
}

static FixedTaskState task_states[2];

static void motor_state_overdue(void)
{
    uint32_t key=LksProtection_EnterCritical();
    if (state!=MOTOR_STOP && state!=MOTOR_FAULT) {
        motor_monitor_freeze();
        stop_with_reason(STOP_SCHEDULER,task_states[0].last_late_ticks);
    }
    LksProtection_ExitCritical(key);
}

static void stage_timeout_task(void)
{
    uint32_t key=LksProtection_EnterCritical();
    uint32_t age=motor_clock()-queued_at;
    if (pending && age>=4800000u) stop_with_reason(STOP_STAGE_TIMEOUT,age);
    LksProtection_ExitCritical(key);
}

static const FixedTask motor_tasks[] = {
    {STATE_PERIOD_TICKS, STATE_PERIOD_TICKS, motor_state_task, motor_state_overdue},
    {480000u, 480000u, stage_timeout_task, 0}
};

void motor_runtime_poll(void)
{
    if (board_stop_pressed() && state!=MOTOR_STOP && state!=MOTOR_FAULT) motor_request_stop();
    MotorMonitorPoint point=motor_monitor_begin(realtime_enabled);
    fixed_schedule_run(motor_tasks,task_states,sizeof task_states/sizeof task_states[0],motor_clock);
    motor_monitor_finish(point);
}



static bool start_sampling(void)
{
    lks_current_init(&sampler,0);
    adc_ready=true;
    lks_current_clear_pwm_events();
    /* Equal priorities serialize sampler state across the two handlers. */
    NVIC_SetPriority(MCPWM0_IRQn,0u);
    NVIC_SetPriority(ADC0_IRQn,0u);
    NVIC_ClearPendingIRQ(MCPWM0_IRQn);
    NVIC_ClearPendingIRQ(ADC0_IRQn);
    ADC0->IE=0u;
    if (!lks_current_stream_prepare(&sampler,sector,&calibration)) return false;
    arm_retry_used=false;
    if (!lks_motor_pwm_boundary_irq(true)) return false;
    motor_monitor_reset();
    stage_cycle=cycle-1u;
    realtime_enabled=true;
    NVIC_EnableIRQ(MCPWM0_IRQn);
    NVIC_EnableIRQ(ADC0_IRQn);
    return lks_motor_pwm_start_carrier();
}

void motor_runtime_init(const MotorBemfSettings *boot_bemf)
{
    Cbc_Init(&cbc,3u);
    state=Protection_Init()==PROTECTION_OK ? MOTOR_IDLE : MOTOR_FAULT;
    if (state==MOTOR_FAULT) Cbc_Latch(&cbc);
    if (state==MOTOR_IDLE && board_stop_pressed()) motor_request_stop();
    /* Boot disarmed; only explicit opt-in may configure comparator pins. */
    if (state==MOTOR_IDLE && !motor_configure_bemf(boot_bemf)) motor_request_stop();
    if (state==MOTOR_IDLE && board_trial()) {
        motor_request_stop();
#ifndef V03_LOGIC_ONLY
        if (state==MOTOR_STOP && !motor_load_calibration(&board_trial()->measured))
            stop_reason=STOP_SAMPLING;
#endif
    }
    if (state==MOTOR_IDLE && !start_sampling()) motor_request_stop();
    lks_uart_init();
    diagnostic_init(snapshot,MOTOR_CLOCK_HZ);
    for (unsigned i=0; i<sizeof motor_tasks/sizeof motor_tasks[0]; ++i)
        fixed_task_enable(&motor_tasks[i],&task_states[i],motor_clock(),true);
}
