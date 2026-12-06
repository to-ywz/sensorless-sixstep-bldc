#include "motor_runtime.h"
#include "../platform/lks32mc071/lks_motor_pwm.h"
#include "protection/cbc_policy.h"
#include "lks32mc07x_lib.h"
#include "board_init.h"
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
static const MotorParameters parameters={1u,0u,0u,0u}; /* FN550-90K; limits pending */
const MotorParameters *motor_parameters(void) { return &parameters; }
static DiagnosticSnapshot diag;
static LksCurrentSampler sampler;
static CurrentCalibration calibration; /* version zero until measured */
static uint32_t previous, elapsed, cycle, armed_at;
static uint8_t sector, requested_sector;
static uint16_t requested_duty;
static bool pending, adc_ready;
static uint32_t startup_at;
volatile uint8_t motor_applied_sector=255u;
static uint32_t sample_at, queued_at;
/* Single foreground consumer. Watch command 1=stage, 2=STOP, 3=CLEAR, 4=START. */
volatile uint32_t motor_command;
volatile uint8_t motor_debug_sector;
volatile uint16_t motor_debug_duty=100u;
/* Write arguments and command first, publish a new sequence last. */
volatile uint32_t motor_request_seq, motor_ack_seq;
volatile MotorReply motor_reply;
volatile uint32_t motor_stage_count;
static uint32_t button_changed;
static bool button_level, button_released;

static bool test_pressed(bool released, uint32_t now)
{
    if (released!=button_level) {
        button_level=released;
        button_changed=now;
    }
    if (now-button_changed<960000u) return false;
    if (released) button_released=true;
    else if (button_released) {
        button_released=false;
        return true;
    }
    return false;
}


MotorState motor_state(void) { return state; }

uint32_t motor_clock(void)
{
    uint32_t now=SysTick->VAL;
    elapsed+=(previous-now)&0xffffffu;
    previous=now;
    return elapsed;
}

static bool stopped(void) { return GPIO_ReadInputDataBit(GPIO2,GPIO_Pin_12)==0u; }

void motor_request_stop(void)
{
    ProtectionResult result=Protection_RequestStop();
    if (pending) motor_reply=MOTOR_CANCELLED;
    pending=false;
    if (adc_ready) lks_current_cancel(&sampler);
    diag.frame_current=false;
    ++diag.frame_epoch;
    Cbc_Stop(&cbc);
    state=result==PROTECTION_OK && state!=MOTOR_FAULT ? MOTOR_STOP : MOTOR_FAULT;
    if (state==MOTOR_FAULT) Cbc_Latch(&cbc);
}

bool motor_request_clear(void)
{
    if (state!=MOTOR_FAULT || stopped() || Protection_RequestClear()!=PROTECTION_OK) return false;
    if (!Cbc_Clear(&cbc,true)) return false;
    state=MOTOR_IDLE;
    return true;
}

bool motor_request_start(void)
{
    ProtectionSnapshot safety;
    LksProtection_Read(&safety);
    if (state!=MOTOR_IDLE || pending || motor_applied_sector>=6u || stopped() || !safety.hardware_qualified ||
        (!diag.frame_current || motor_clock()-sample_at>=9602u || diag.frame.sector!=sector) ||
        !parameters.start_timeout_ticks ||
        !parameters.max_current_ma || !parameters.max_duty_permille) return false;
    if (Protection_RequestRun()!=PROTECTION_OK || !Cbc_Run(&cbc,true)) {
        motor_request_stop();
        return false;
    }
    startup_at=motor_clock();
    state=MOTOR_STARTUP;
    return true;
}

bool motor_request_sector(uint8_t next, uint16_t duty)
{
    SixstepState phases;
    if (pending || !adc_ready || state!=MOTOR_IDLE || stopped() || !sixstep_get(next,&phases) || !sixstep_duty_valid(duty)) return false;
    requested_sector=next;
    requested_duty=duty;
    queued_at=motor_clock();
    pending=true;
    return true;
}

/* Dry carrier only. IO registers are immediate; never change them live.
 * A future energized transition requires qualified blanking and Manager rearm. */
static void apply_boundary(void)
{
    if (!pending) return;
    MotorStageResult result=lks_motor_pwm_stage(requested_sector, requested_duty);
    if (result==MOTOR_STAGE_LATE) return;
    if (result!=MOTOR_STAGE_APPLIED) {
        motor_request_stop();
        return;
    }
    ++diag.frame_epoch;
    pending=false;
    diag.frame_current=false;
    sector=requested_sector;
    motor_applied_sector=sector;
    ++motor_stage_count;
}

static void service_pwm(void)
{
    LksCurrentPwmEvent event=lks_current_pwm_event();
    uint32_t now=motor_clock();
    if (event.compare || event.boundary) lks_current_ack_pwm_event(event);
    if (now-sample_at>=9602u) diag.frame_current=false;
    if (sampler.pending && (event.boundary || lks_current_close_if_ready(&sampler))) {
        bool timely=!event.boundary && !sampler.boundary_at_close && event.tick>=0 &&
                    sampler.trigger_closed_at-armed_at<4800u && now-armed_at<4800u;
        lks_current_finish(&sampler,cycle,timely,&diag.frame);
        ++diag.sample_count;
        diag.frame_current=timely && diag.frame.valid_mask!=0u;
        if (diag.frame_current) sample_at=armed_at;
        if (!timely || !diag.frame.raw_mask) ++diag.timing_faults;
    }
    if (event.boundary) {
        ++cycle;
        if (cycle-diag.frame.pwm_cycle>1u) diag.frame_current=false;
        if (event.tick < -2400 || event.tick>=MOTOR_STAGE_LATEST) return;
        apply_boundary();
        if (state==MOTOR_STOP || state==MOTOR_FAULT) return;
        if (sampler.needs_idle_init && !lks_current_recover(&sampler)) return;
        armed_at=now;
        if (!lks_current_arm(&sampler,cycle,sector,true,&calibration)) {
            ++diag.timing_faults;
            return;
        }
        event=lks_current_pwm_event();
        if (event.tick>=0 || event.boundary || motor_clock()-armed_at>=4801u) {
            lks_current_cancel(&sampler);
            ++diag.timing_faults;
        }
    }
}

static void snapshot(DiagnosticSnapshot *out)
{
    *out=diag;
    out->running=state==MOTOR_STARTUP || state==MOTOR_RUN;
}

bool motor_startup_result(bool success)
{
    if (state!=MOTOR_STARTUP) return false;
    if (!success || stopped() || Protection_Process()!=PROTECTION_OK ||
        !diag.frame_current || motor_clock()-sample_at>=9602u || diag.frame.sector!=sector) {
        motor_request_stop();
        return false;
    }
    state=MOTOR_RUN;
    return true;
}

static MotorReply stage_request(uint8_t next, uint16_t duty)
{
    if (pending) return MOTOR_BUSY;
    if (next>=6u || !sixstep_duty_valid(duty)) return MOTOR_ARGUMENT;
    return motor_request_sector(next,duty) ? MOTOR_ACCEPTED : MOTOR_INHIBITED;
}


static void motor_poll(void)
{
    uint32_t now=motor_clock();
    uint32_t seq=motor_request_seq;
    bool fresh=seq!=motor_ack_seq;
    bool press=test_pressed(GPIO_ReadInputDataBit(GPIO2,GPIO_Pin_11)!=0u,now);
    uint32_t command=fresh ? motor_command : 0u;

    if (state!=MOTOR_FAULT && Protection_Process()!=PROTECTION_OK) motor_request_stop();
    if (command==2u || stopped()) {
        if (state!=MOTOR_STOP && state!=MOTOR_FAULT) motor_request_stop();
        if (fresh) motor_reply=command==2u && state==MOTOR_STOP ? MOTOR_ACCEPTED : MOTOR_INHIBITED;
    } else if (fresh) {
        switch (command) {
        case 1u: motor_reply=stage_request(motor_debug_sector,motor_debug_duty); break;
        case 3u: motor_reply=motor_request_clear() ? MOTOR_ACCEPTED : MOTOR_INHIBITED; break;
        case 4u: motor_reply=motor_request_start() ? MOTOR_ACCEPTED : MOTOR_INHIBITED; break;
        default: motor_reply=MOTOR_ARGUMENT; break;
        }
    } else if (press && state==MOTOR_IDLE) {
        uint8_t next=motor_applied_sector<6u ? (motor_applied_sector+1u)%6u : 0u;
        motor_reply=stage_request(next,100u);
    }
    if (fresh) motor_ack_seq=seq;
    if (pending && motor_clock()-queued_at>=4800000u) {
        motor_request_stop();
        motor_reply=MOTOR_TIMEOUT;
    }
    if (adc_ready && (state==MOTOR_IDLE || state==MOTOR_STARTUP || state==MOTOR_RUN)) service_pwm();
    if ((state==MOTOR_STARTUP || state==MOTOR_RUN) && !diag.frame_current) motor_request_stop();
    if (state==MOTOR_STARTUP && motor_clock()-startup_at>=parameters.start_timeout_ticks)
        motor_request_stop();
    diagnostic_poll(motor_clock());
}

#if defined(MOTOR_VGS_DIAG) && !defined(MOTOR_U_CMP_DIAG)
#error "VGS diagnostics require the isolated build"
#endif
#ifdef MOTOR_U_CMP_DIAG
#include "diagnostic/protocol_text.h"

/* Watch supplies measured, approved DAC codes. Defaults inhibit the test. */
volatile uint16_t u_cmp_baseline=0xffffu, u_cmp_trigger=0xffffu;
volatile uint8_t u_cmp_range=0xffu;
volatile uint32_t u_cmp_result;
volatile ProtectionSnapshot u_cmp_before, u_cmp_trip, u_cmp_after;

static void u_cmp_snapshot(volatile ProtectionSnapshot *out)
{
    ProtectionSnapshot sample;
    LksProtection_Read(&sample);
    *out=sample;
}

static void u_cmp_wait(void)
{
    uint32_t start=motor_clock();
    while (motor_clock()-start<4800u) {}
}

volatile uint8_t u_cmp_tune, u_cmp_raw=2u;
volatile uint16_t u_cmp_knob, u_cmp_dac_code;
volatile uint16_t u_cmp_tune_min, u_cmp_tune_max=0xffffu;

static bool u_cmp_configure(uint8_t range,uint16_t code,uint8_t phase)
{
    DAC_InitTypeDef dac;
    OPA_InitTypeDef opa;
    uint32_t mask=SYS_AFE_REG3_CMP1_SELP_MASK | SYS_AFE_REG3_CMP1_SELN_MASK;
    uint32_t mux=SYS_AFE_REG3_CMP1_SELP(CMP1_SELP_OPA2_OUT) |
                 SYS_AFE_REG3_CMP1_SELN(CMP_SELN_DAC0);

    enumOPA input=OPA2;
    if (phase!=0u) {
        input=phase==1u ? OPA1 : OPA0;
        mask=SYS_AFE_REG3_CMP0_SELP_MASK | SYS_AFE_REG3_CMP0_SELN_MASK;
        mux=SYS_AFE_REG3_CMP0_SELP(phase==1u ? CMP0_SELP_OPA1_OUT : CMP0_SELP_OPA0_OUT) |
            SYS_AFE_REG3_CMP0_SELN(CMP_SELN_DAC0);
    }

    OPA_StructInit(&opa);
    opa.OPA_Gain=PGA_GAIN_4;
    opa.OPA_CLEna=ENABLE;
    OPA_Init(input,&opa);
    DAC_StructInit(&dac);
    dac.DAC_GAIN=range;
    DAC_Init(DAC_Channel_0,&dac);
    DAC_OutputValue(DAC_Channel_0,code);
    DAC_Cmd(DAC_Channel_0,ENABLE);
    u_cmp_wait();
    SYS_WR_PROTECT=0x7A83u;
    SYS_AFE_REG3=(SYS_AFE_REG3 & ~mask) | mux;
    if (phase!=0u) SYS_AFE_REG5 |= SYS_AnalogModule_CMP0;
    SYS_WR_PROTECT=0u;
    u_cmp_wait();
    return (SYS_AFE_REG3 & mask)==mux &&
        (phase==0u || (SYS_AFE_REG5 & SYS_AnalogModule_CMP0));
}

static void u_cmp_log(const char *label, uint32_t a, uint32_t b,
                      uint32_t c, uint32_t d)
{
    char text[PROTOCOL_TEXT_FIELD_BYTES];
    size_t length=protocol_text_fields(text,label,a,b,c,d);
    if (length) (void)lks_uart_send(text,length);
}

static void u_cmp_serial_poll(bool available, bool tuning, uint16_t minimum,
                              uint16_t maximum);
static uint16_t u_cmp_serial_dac;
static bool u_cmp_dac_pending;
static uint8_t cmp_requested_phase;
static bool cmp_phase_pending;

static bool u_cmp_tuning(void)
{
    uint16_t minimum=u_cmp_tune_min, maximum=u_cmp_tune_max;
    uint8_t range=u_cmp_range;
    u_cmp_snapshot(&u_cmp_before);
    if (range>1u || maximum>4095u || minimum>=maximum ||
        !u_cmp_before.config_valid || u_cmp_before.moe || u_cmp_before.eif ||
        (u_cmp_before.tclk & MCPWM0_TCLK_BASE_CNT0_EN_BIT)) return false;

    /* Entry is one-way until reset. No call to the protection manager while
     * FAIL1 is intentionally masked and CMP RAW can toggle. */
    if (!LksProtection_MaskFailForIsolatedTuning()) return false;
    uint8_t phase=0u;
    if (!u_cmp_configure(range,maximum,phase)) return false;
    enum { UART_REPORT_TICKS=24000000u };
    uint32_t last_report=motor_clock()-UART_REPORT_TICKS;
    uint32_t edge_count=0u;
    uint32_t rising_code=0xffffffffu, falling_code=0xffffffffu;
    uint32_t previous_raw=2u;
    lks_knob_init();
    bool manual=false;
    while (u_cmp_tune && !stopped()) {
        u_cmp_serial_poll(false,true,minimum,maximum);
        if (stopped()) break;
        if (cmp_phase_pending) {
            cmp_phase_pending=false;
            phase=cmp_requested_phase;
            if (!u_cmp_configure(range,maximum,phase)) return false;
            edge_count=0u;
            rising_code=falling_code=0xffffffffu;
            previous_raw=2u;
            u_cmp_dac_code=maximum;
            manual=true;
            u_cmp_log("CMP phase,AFE1,AFE3,AFE5 ",phase,SYS_AFE_REG1,
                      SYS_AFE_REG3,SYS_AFE_REG5);
        }
        bool report_dac=u_cmp_dac_pending;
        if (report_dac) {
            u_cmp_dac_pending=false;
            u_cmp_dac_code=u_cmp_serial_dac;
            manual=true;
        } else if (!manual) {
            uint16_t position;
            if (!lks_knob_read(&position)) {
                DAC_OutputValue(DAC_Channel_0,maximum);
                u_cmp_raw=2u;
                return false;
            }
            u_cmp_knob=position;
            /* Nominal 5 V through 10k/20k maps to 1896 positive ADC codes. */
            if (position>1896u) position=1896u;
            u_cmp_dac_code=(uint16_t)(minimum+((uint32_t)(maximum-minimum)*position)/1896u);
        }
        DAC_OutputValue(DAC_Channel_0,u_cmp_dac_code);
        u_cmp_wait();
        u_cmp_raw=phase==0u ? (uint8_t)LksProtection_P0ReadRaw() :
            (uint8_t)((CMP->DATA & CMP_DATA_CMP0_RAW_DATA_BIT)!=0u);
        if (report_dac) {
            uint32_t readback=SYS_AFE_DAC0;
            u_cmp_log("DAC req,read,RAW,bit6 ",u_cmp_dac_code,readback,u_cmp_raw,
                      (SYS_AFE_REG1>>6)&1u);
        }
        if (previous_raw<=1u && u_cmp_raw<=1u && previous_raw!=u_cmp_raw) {
            ++edge_count;
            if (u_cmp_raw) rising_code=u_cmp_dac_code;
            else falling_code=u_cmp_dac_code;
        }
        previous_raw=u_cmp_raw;
        uint32_t now=motor_clock();
        if (now-last_report>=UART_REPORT_TICKS) {
            uint32_t afe1=SYS_AFE_REG1;
            last_report=now;
            u_cmp_log("CMP range,bit6,AFE1,AFE3 ",range,(afe1>>6)&1u,afe1,SYS_AFE_REG3);
            u_cmp_log("CMP knob,code,DAC0,RAW ",u_cmp_knob,u_cmp_dac_code,SYS_AFE_DAC0,u_cmp_raw);
            u_cmp_log("CMP edges,rise,fall,drops ",edge_count,rising_code,falling_code,
                      lks_uart_stats().tx_dropped);
        }
    }
    DAC_OutputValue(DAC_Channel_0,maximum);
    return true;
}

/* 0 = U/FAIL1, 1 = V/FAIL0, 2 = W/FAIL0. */
volatile uint8_t u_cmp_latch_phase;
static bool cmp_latch_pending;
static bool cmp_scope_marker;
static bool cmp_timeout_pending;
static bool cmp_timeout_batch;
#ifdef MOTOR_VGS_DIAG
enum { VGS_IDLE, VGS_CONTROL, VGS_TRIP };
static uint8_t cmp_vgs_pending;
#endif

volatile uint32_t cmp_limit_result;

static uint32_t cmp_timeout_reject(uint32_t stage, const ProtectionSnapshot *snapshot)
{
    cmp_limit_result=2u;
    u_cmp_log("LIMIT reject,EIF,FAIL,TCLK ",stage,snapshot->eif,snapshot->fail012,snapshot->tclk);
    return 0u;
}

static uint32_t cmp_timeout_probe(bool report, bool gate, bool inject)
{
    TIM_TimerInitTypeDef timer;
    CLU_InitTypeDef clu;
    ProtectionSnapshot before, after;
    LksProtection_Read(&before);
    if (stopped() || !before.config_valid || !before.raw_valid || before.raw ||
        before.eif || before.moe || (before.tclk & MCPWM0_TCLK_BASE_CNT0_EN_BIT)) {
        return cmp_timeout_reject(1u,&before);
    }
    SYS_ModuleClockCmd(SYS_Module_TIMER0,ENABLE);
    SYS_ModuleClockCmd(SYS_Module_CL0,ENABLE);
    if ((SYS_CLK_FEN & (SYS_Module_TIMER0 | SYS_Module_CL0)) !=
                        (SYS_Module_TIMER0 | SYS_Module_CL0)) {
        return cmp_timeout_reject(2u,&before);
    }
    /* Both peripherals belong to this isolated test. Give every sample
     * the same reset state before enabling either event route. */
    const uint32_t reset=SYS_SFT_RST_TIMER0_SFT_RST_BIT | SYS_SFT_RST_CL0_SFT_RST_BIT;
    SYS_WR_PROTECT=0x7A83u;
    SYS->SFT_RST |= reset;
    __DSB();
    SYS->SFT_RST &= ~reset;
    __DSB();
    SYS_WR_PROTECT=0u;
    TIM_TimerStrutInit(&timer);
    timer.Timer_TH=48000u;
    timer.Timer_CMP0=4800u;
    timer.Timer_CH0Output=TIMER_POL_LOW;
    TIM_TimerInit(UTIMER0,&timer);
    TIM_TimerCmd(UTIMER0,DISABLE);
    UTIMER0->CNT=0u;
    CLU_StructInit(&clu);
    clu.EN=1u;
    clu.OEN=1u;
    clu.MXA=CLU_MXA_CLU0_Timer0ch0ovfl;
    /* Capture a narrow timer event as a level until the CLU reset. */
    clu.FN=0xffu;
    clu.OUTSEL=0u;
    clu.CLKSEL=1u;
    CLU_Init(CLU,CLU_MODEL_CLU0,&clu);
    /* LKS32MC07x datasheet table 3-8: P0.0 AF12 is CLUOUT0. */
    enum { P00_CLUOUT0_AF=12u };
    GPIO_InitTypeDef trace;
    GPIO_StructInit(&trace);
    trace.GPIO_Pin=GPIO_Pin_0;
    trace.GPIO_Mode=GPIO_Mode_OUT;
    trace.GPIO_PuPd=GPIO_PuPd_NOPULL;
    GPIO_Init(GPIO0,&trace);
    GPIO_PinAFConfig(GPIO0,GPIO_PinSource_0,P00_CLUOUT0_AF);
#ifdef MOTOR_VGS_DIAG
    if (gate && !u_cmp_configure(0u,0x05F0u,0u)) {
        return cmp_timeout_reject(5u,&before);
    }
#else
    (void)gate;
    (void)inject;
#endif
    if (!LksProtection_ArmIsolatedTimeout()) {
        return cmp_timeout_reject(3u,&before);
    }
    LksProtection_Read(&before);
    if (before.eif || stopped()) {
        return cmp_timeout_reject(4u,&before);
    }
    const uint32_t clu_initial=CLU->OUT;
    uint32_t clu_seen=clu_initial;
    TIM_ClearIRQFlag(UTIMER0,TIMER_IF_CH0 | TIMER_IF_CH1 | TIMER_IF_ZERO);
    uint32_t start=motor_clock();
    if (!inject) board_heartbeat_toggle();
#ifdef MOTOR_VGS_DIAG
    bool marked=!inject;
    bool triggered=false;
    uint32_t rejection=gate ? LksProtection_StartIsolatedUn() : 0u;
    if (rejection) {
        uint32_t count_at_reject=UTIMER0->CNT;
        uint32_t timer_at_reject=UTIMER0->CFG;
        uint32_t clu_at_reject=CLU->EN;
        (void)LksProtection_SetMoe(0u);
        board_pwm_inputs_off();
        TIM_TimerCmd(UTIMER0,DISABLE);
        if (marked) board_heartbeat_toggle();
        LksProtection_Read(&before);
        u_cmp_log("VGS reject,CNT,CFG,CLU ",rejection,count_at_reject,
                  timer_at_reject,clu_at_reject);
        return cmp_timeout_reject(6u,&before);
    }
#endif
    if (!gate) TIM_TimerCmd(UTIMER0,ENABLE);
    after=before;
    do {
#ifdef MOTOR_VGS_DIAG
        uint32_t phase_ticks=inject ? UTIMER0->CNT : 0u;
        if (inject && !triggered && phase_ticks>=2400u && phase_ticks<3600u &&
            !stopped()) {
            LksProtection_Read(&after);
            if (!after.moe || after.eif) break;
            board_heartbeat_toggle();
            marked=true;
            DAC_OutputValue(DAC_Channel_0,0x05B0u);
            triggered=true;
        }
#endif
        clu_seen |= CLU->OUT;
        LksProtection_Read(&after);
    } while (!(after.eif & (MCPWM0_EIF_FAIL0_IF_BIT | MCPWM0_EIF_FAIL1_IF_BIT)) &&
             !stopped() &&
             (!gate || UTIMER0->CNT<6000u) &&
             motor_clock()-start<(gate ? 12000u : 96000u));
    uint32_t elapsed_ticks=motor_clock()-start;
    uint32_t count=UTIMER0->CNT;
    uint32_t event=after.eif;
#ifdef MOTOR_VGS_DIAG
    uint32_t hardware_moe=after.moe;
    if (gate) {
        ProtectionResult off=LksProtection_SetMoe(0u);
        board_pwm_inputs_off();
        TIM_TimerCmd(UTIMER0,DISABLE);
        if (marked) board_heartbeat_toggle();
        DAC_OutputValue(DAC_Channel_0,0x05F0u);
        u_cmp_wait();
        LksProtection_Read(&after);
        uint32_t expected=inject ? MCPWM0_EIF_FAIL1_IF_BIT : MCPWM0_EIF_FAIL0_IF_BIT;
        uint32_t restored_raw=LksProtection_P0ReadRaw();
        /* FAIL0 may arrive while the software stop is completing. The
         * first snapshot must still identify FAIL1 alone in the trip case. */
        bool retained=after.eif==expected ||
            (inject && after.eif==(expected | MCPWM0_EIF_FAIL0_IF_BIT));
        cmp_limit_result=(!stopped() && off==PROTECTION_OK && !hardware_moe &&
            event==expected && retained && !after.moe &&
            !(after.tclk & MCPWM0_TCLK_BASE_CNT0_EN_BIT) &&
            restored_raw==0u && (!inject || triggered)) ? 1u : 3u;
        u_cmp_log("VGS result,event,MOE,count ",cmp_limit_result,event,hardware_moe,count);
        u_cmp_log("VGS after,RAW,MOE,TCLK ",after.eif,restored_raw,after.moe,after.tclk);
        u_cmp_log("VGS ticks,count,CMP0,mode ",elapsed_ticks,count,UTIMER0->CMP0,inject);
        return elapsed_ticks;
    }
#endif
    (void)event;
    TIM_TimerCmd(UTIMER0,DISABLE);
    board_heartbeat_toggle();
    LksProtection_Read(&after);
    cmp_limit_result=(!stopped() && !after.moe &&
        !(after.tclk & MCPWM0_TCLK_BASE_CNT0_EN_BIT) &&
        (after.eif & (MCPWM0_EIF_FAIL0_IF_BIT | MCPWM0_EIF_FAIL1_IF_BIT))==
         MCPWM0_EIF_FAIL0_IF_BIT) ? 1u : 3u;
    if (report || cmp_limit_result!=1u) {
        u_cmp_log("LIMIT result,eif,ticks,count ",cmp_limit_result,after.eif,elapsed_ticks,count);
        u_cmp_log("LIMIT timer,initial,seen,route ",UTIMER0->IF,clu_initial,clu_seen,after.fail012);
    }
    return elapsed_ticks;

}


static void cmp_timeout_series(void)
{
    enum { REPEATS=20u, PAUSE_TICKS=960000u };
    uint32_t passed=0u, minimum=0xffffffffu, maximum=0u;
    static const char version[]="LIMIT BATCH V4\r\n";
    (void)lks_uart_send(version,sizeof(version)-1u);
    while (passed<REPEATS && !stopped()) {
        uint32_t ticks=cmp_timeout_probe(false,false,false);
        if (cmp_limit_result!=1u) break;
        ++passed;
        if (ticks<minimum) minimum=ticks;
        if (ticks>maximum) maximum=ticks;
        if (passed==REPEATS) break;
        uint32_t pause_at=motor_clock();
        while (!stopped() && motor_clock()-pause_at<PAUSE_TICKS) {}
        if (stopped()) {
            static const char stop[]="LIMIT STOP\r\n";
            (void)lks_uart_send(stop,sizeof(stop)-1u);
            break;
        }
        if (!LksProtection_ResetIsolatedTimeout()) {
            ProtectionSnapshot blocked;
            LksProtection_Read(&blocked);
            u_cmp_log("LIMIT reset,EIF,FAIL,TCLK ",passed,blocked.eif,
                      blocked.fail012,blocked.tclk);
            break;
        }
    }
    cmp_limit_result=passed==REPEATS ? 1u : 3u;
    u_cmp_log("LIMIT batch,pass,min,max ",REPEATS,passed,passed ? minimum : 0u,maximum);
}

static void cmp_latch_snapshot(volatile ProtectionSnapshot *out, uint8_t phase)
{
    u_cmp_snapshot(out);
    if (phase!=0u) {
        out->raw_valid=(SYS_CLK_FEN & SYS_Module_CMP) &&
                       (SYS_AFE_REG5 & SYS_AnalogModule_CMP0);
        out->raw=out->raw_valid && (CMP->DATA & CMP_DATA_CMP0_RAW_DATA_BIT);
    }
}

static void u_cmp_test(void)
{
    uint16_t baseline=u_cmp_baseline, trigger=u_cmp_trigger;
    uint8_t range=u_cmp_range, phase=u_cmp_latch_phase;
    uint32_t flag=phase==0u ? MCPWM0_EIF_FAIL1_IF_BIT : MCPWM0_EIF_FAIL0_IF_BIT;
    uint32_t other=phase==0u ? MCPWM0_EIF_FAIL0_IF_BIT : MCPWM0_EIF_FAIL1_IF_BIT;
    u_cmp_snapshot(&u_cmp_before);
    if (baseline>4095u || trigger>=baseline || range>1u || phase>2u ||
        !u_cmp_before.config_valid || !u_cmp_before.raw_valid ||
        u_cmp_before.raw || u_cmp_before.eif || u_cmp_before.moe ||
        (u_cmp_before.tclk & MCPWM0_TCLK_BASE_CNT0_EN_BIT)) {
        u_cmp_result=2u; /* Inhibited */
        return;
    }
    if (stopped()) {
        u_cmp_result=2u;
        return;
    }
    bool mux_valid=u_cmp_configure(range,baseline,phase);
    if (mux_valid && phase!=0u) mux_valid=LksProtection_ArmIsolatedFail0()!=0u;
    cmp_latch_snapshot(&u_cmp_before,phase);
    if (!mux_valid || !u_cmp_before.raw_valid ||
        u_cmp_before.raw || u_cmp_before.eif || u_cmp_before.moe || stopped()) {
        (void)Protection_Process();
        u_cmp_result=2u;
        return;
    }
    if (cmp_scope_marker) board_heartbeat_toggle();
    DAC_OutputValue(DAC_Channel_0,trigger);
    u_cmp_wait();
    cmp_latch_snapshot(&u_cmp_trip,phase);
    /* The normal manager inspects FAIL1. FAIL0 is a diagnostic-only
     * hardware latch, so verify its flag and call the platform OFF path. */
    ProtectionResult trip=phase==0u ? Protection_Process() : LksProtection_SetMoe(0u);
    DAC_OutputValue(DAC_Channel_0,baseline);
    if (cmp_scope_marker) board_heartbeat_toggle();
    u_cmp_wait();
    cmp_latch_snapshot(&u_cmp_after,phase);
    u_cmp_result=(phase==0u ? trip==PROTECTION_FAULT : trip==PROTECTION_OK) && u_cmp_trip.raw_valid && u_cmp_trip.raw &&
        (u_cmp_trip.eif & (flag | other))==flag && !u_cmp_trip.moe &&
        u_cmp_after.raw_valid && !u_cmp_after.raw && !u_cmp_after.moe &&
        (u_cmp_after.eif & (flag | other))==flag &&
        !((u_cmp_trip.tclk | u_cmp_after.tclk) & MCPWM0_TCLK_BASE_CNT0_EN_BIT) ? 1u : 3u;
}

/* Exact format: TUNE r hhhh hhhh, with hexadecimal DAC bounds. */
static bool u_cmp_hex4(const char *text, uint16_t *value)
{
    uint16_t code=0u;
    for (unsigned i=0; i<4u; ++i) {
        unsigned digit;
        char c=text[i];
        if (c>='0' && c<='9') digit=(unsigned)(c-'0');
        else if (c>='A' && c<='F') digit=(unsigned)(c-'A')+10u;
        else if (c>='a' && c<='f') digit=(unsigned)(c-'a')+10u;
        else return false;
        code=(uint16_t)((code<<4)|digit);
    }
    *value=code;
    return true;
}

static void u_cmp_serial_poll(bool available, bool tuning, uint16_t minimum,
                              uint16_t maximum)
{
    static char line[16];
    static unsigned used;
    static bool discard;
    uint8_t byte;
    bool gap;
    uint16_t low, high;
    if (!lks_uart_receive(&byte,&gap)) return;
    if (gap) discard=true;
    if (byte=='\r' || byte=='\n') {
        if (!discard && used==16u &&
            line[0]=='T' && line[1]=='U' && line[2]=='N' && line[3]=='E' &&
            line[4]==' ' && (line[5]=='0' || line[5]=='1') && line[6]==' ' &&
            line[11]==' ' && u_cmp_hex4(line+7,&low) && u_cmp_hex4(line+12,&high) &&
            low<high && high<=4095u && available) {
            u_cmp_range=(uint8_t)(line[5]-'0');
            u_cmp_tune_min=low;
            u_cmp_tune_max=high;
            u_cmp_tune=1u;
            (void)lks_uart_send("OK TUNE\r\n",9u);
        } else if (!discard && used==5u &&
                   line[0]=='L' && line[1]=='I' && line[2]=='M' &&
                   line[3]=='I' && line[4]=='T') {
            if (available && !u_cmp_tune) {
                cmp_timeout_batch=false;
                cmp_timeout_pending=true;
            }
            else (void)lks_uart_send("ERR LIMIT\r\n",11u);
        } else if (!discard && used==7u &&
                   line[0]=='L' && line[1]=='I' && line[2]=='M' &&
                   line[3]=='I' && line[4]=='T' && line[5]==' ' && line[6]=='N') {
            if (available && !u_cmp_tune) {
                cmp_timeout_batch=true;
                cmp_timeout_pending=true;
            } else {
                (void)lks_uart_send("ERR LIMIT\r\n",11u);
            }
#ifdef MOTOR_VGS_DIAG
        } else if (!discard && used==5u && line[0]=='V' && line[1]=='G' &&
                   line[2]=='S' && line[3]==' ' && (line[4]=='C' || line[4]=='T')) {
            if (available && !u_cmp_tune)
                cmp_vgs_pending=line[4]=='C' ? VGS_CONTROL : VGS_TRIP;
            else (void)lks_uart_send("ERR VGS\r\n",9u);
#endif
        } else if (!discard && used==4u &&
                   line[0]=='M' && line[1]=='A' && line[2]=='R' && line[3]=='K') {
            if (available && !u_cmp_tune) {
                u_cmp_latch_phase=0u;
                u_cmp_range=0u;
                u_cmp_baseline=0x05F0u;
                u_cmp_trigger=0x05B0u;
                cmp_scope_marker=true;
                cmp_latch_pending=true;
            } else {
                (void)lks_uart_send("ERR MARK\r\n",10u);
            }
        } else if (!discard && used==7u &&
                   line[0]=='L' && line[1]=='A' && line[2]=='T' &&
                   line[3]=='C' && line[4]=='H' && line[5]==' ' &&
                   (line[6]=='V' || line[6]=='W')) {
            if (available && !u_cmp_tune) {
                bool v_phase=line[6]=='V';
                u_cmp_latch_phase=v_phase ? 1u : 2u;
                u_cmp_range=0u;
                u_cmp_baseline=v_phase ? 0x0600u : 0x0660u;
                u_cmp_trigger=v_phase ? 0x05C0u : 0x0620u;
                cmp_latch_pending=true;
            } else {
                (void)lks_uart_send("ERR LATCH\r\n",11u);
            }
        } else if (!discard && used==7u && tuning &&
                   line[0]=='P' && line[1]=='H' && line[2]=='A' &&
                   line[3]=='S' && line[4]=='E' && line[5]==' ' &&
                   (line[6]=='V' || line[6]=='W')) {
            cmp_requested_phase=line[6]=='V' ? 1u : 2u;
            cmp_phase_pending=true;
        } else if (!discard && used==8u &&
                   line[0]=='D' && line[1]=='A' && line[2]=='C' && line[3]==' ' &&
                   u_cmp_hex4(line+4,&low) && tuning && low>=minimum && low<=maximum) {
            u_cmp_serial_dac=low;
            u_cmp_dac_pending=true;
        } else if (!discard && used==8u &&
                   line[0]=='D' && line[1]=='A' && line[2]=='C' && line[3]==' ') {
            (void)lks_uart_send("ERR DAC\r\n",9u);
        } else if (used || discard) {
            (void)lks_uart_send("ERR TUNE\r\n",10u);
        }
        used=0u;
        discard=false;
    } else if (used<sizeof line && !discard) {
        line[used++]=(char)byte;
    } else {
        discard=true;
    }
}

static void u_cmp_isolated(void)
{
    bool raw_pressed=stopped(), stable_pressed=raw_pressed;
    bool released=false, used=false;
    uint32_t changed=motor_clock(), pressed_at=changed;

    if (Protection_Init()!=PROTECTION_OK || Protection_RequestStop()!=PROTECTION_OK) {
        u_cmp_result=2u;
        return;
    }
    for (;;) {
        uint32_t now=motor_clock();
        bool pressed=stopped();
        u_cmp_serial_poll(!used && !pressed,false,0u,0u);
#ifdef MOTOR_VGS_DIAG
        if (cmp_vgs_pending!=VGS_IDLE) {
            bool inject=cmp_vgs_pending==VGS_TRIP;
            cmp_vgs_pending=VGS_IDLE;
            used=true;
            (void)cmp_timeout_probe(false,true,inject);
        }
#endif
        if (cmp_timeout_pending) {
            cmp_timeout_pending=false;
            used=true;
            if (cmp_timeout_batch) cmp_timeout_series();
            else (void)cmp_timeout_probe(true,false,false);
            u_cmp_log("LIMIT status ",cmp_limit_result,0u,0u,0u);
        }
        if (cmp_latch_pending) {
            cmp_latch_pending=false;
            used=true;
            u_cmp_test();
            u_cmp_log("LATCH phase,result,base,trig ",u_cmp_latch_phase,u_cmp_result,
                      u_cmp_baseline,u_cmp_trigger);
            u_cmp_log("BEFORE raw,eif,moe,tclk ",u_cmp_before.raw,u_cmp_before.eif,
                      u_cmp_before.moe,u_cmp_before.tclk);
            u_cmp_log("TRIP raw,eif,moe,tclk ",u_cmp_trip.raw,u_cmp_trip.eif,
                      u_cmp_trip.moe,u_cmp_trip.tclk);
            u_cmp_log("AFTER raw,eif,moe,tclk ",u_cmp_after.raw,u_cmp_after.eif,
                      u_cmp_after.moe,u_cmp_after.tclk);
        }
        if (u_cmp_tune && !used && !pressed) {
            u_cmp_result=u_cmp_tuning() ? 4u : 2u;
            u_cmp_log("CMP result,range,min,max ",u_cmp_result,u_cmp_range,
                      u_cmp_tune_min,u_cmp_tune_max);
            return;
        }
        if (pressed!=raw_pressed) {
            raw_pressed=pressed;
            changed=now;
        }
        if (raw_pressed && now-pressed_at>=48000000u && stable_pressed) {
            u_cmp_result=4u; /* Closed */
            return;
        }
        if (now-changed<960000u) continue;
        if (raw_pressed==stable_pressed) {
            if (!stable_pressed) released=true;
            continue;
        }
        stable_pressed=raw_pressed;
        if (stable_pressed) {
            pressed_at=changed;
        } else if (released && changed-pressed_at>=48000000u) {
            u_cmp_result=4u;
            return;
        } else if (released && !used) {
            used=true;
            u_cmp_test();
        } else {
            released=true;
        }
    }
}
#endif

int main(void)
{
    GPIO_InitTypeDef gpio;
    board_init_safe();
    Cbc_Init(&cbc,3u);
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin=GPIO_Pin_12;
    gpio.GPIO_Mode=GPIO_Mode_IN;
    gpio.GPIO_PuPd=GPIO_PuPd_NOPULL;
    GPIO_PinAFConfig(GPIO2,GPIO_PinSource_12,AF0_GPIO);
    GPIO_Init(GPIO2,&gpio);
    GPIO_PinAFConfig(GPIO2,GPIO_PinSource_11,AF0_GPIO);
    gpio.GPIO_Pin=GPIO_Pin_11;
    gpio.GPIO_PuPd=GPIO_PuPd_UP;
    GPIO_Init(GPIO2,&gpio);
    SysTick->LOAD=0xffffffu;
    SysTick->VAL=0u;
    SysTick->CTRL=SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    previous=SysTick->VAL;
#ifdef MOTOR_U_CMP_DIAG
    lks_uart_init();
    u_cmp_isolated();
    for (;;) {}
#endif
    state=Protection_Init()==PROTECTION_OK ? MOTOR_IDLE : MOTOR_FAULT;
    if (state==MOTOR_FAULT) Cbc_Latch(&cbc);
    if (state==MOTOR_IDLE && stopped()) motor_request_stop();
    if (state==MOTOR_IDLE) {
        lks_current_init(&sampler,0);
        adc_ready=true;
        lks_current_clear_pwm_events();
        if (!lks_motor_pwm_start_carrier()) motor_request_stop();
    }
    lks_uart_init();
    diagnostic_init(snapshot,48000000u);
    for (;;) motor_poll();
}
