/**
 * @file diagnostic.c
 * @brief Nonblocking UART text commands and coherent JustFloat snapshots.
 */
#include "diagnostic.h"
#if defined(BENCH_DEBUG_UART) || !defined(LKS_BENCH_BUILD)
#include "protocol_text.h"
#include "../../platform/lks32mc071/lks_uart.h"
#include <string.h>
#ifndef LKS_BENCH_BUILD
#include "../motor_runtime.h"
#include "../../platform/lks32mc071/lks_motor_pwm.h"
#define PWM_IMAGE "V03-PWM16K-"
#include "../motor_monitor.h"
#include "../protection/protection_manager.h"
#endif

enum { TEXT_CAPACITY = 32, NO_SWITCH = 0, TO_TEXT, TO_JUSTFLOAT };
static DiagnosticSource source;
static DiagnosticSnapshot snapshot;
static uint8_t frame[JUSTFLOAT_SIZE];
static char line[TEXT_CAPACITY];
static unsigned used, stage, mode_switch, log_level;
static uint32_t clock_hz, interval, last, sequence, rejected;
static bool text, streaming, discard, receive_turn, previous_running;
#ifndef BENCH_DEBUG_UART
enum { GROUP_BASIC, GROUP_CURRENT, GROUP_STARTUP };
static unsigned group;
#ifndef LKS_BENCH_BUILD
/* TEXT owns the same snapshot slot as binary telemetry, never concurrently. */
static ProtectionStatus status_hw;
static unsigned status_row;
#endif
#endif

static void reply(const char *message)
{
    size_t length = 0;
    if (!text || mode_switch) {
        return;
    }
    while (length < 80u && message[length]) {
        ++length;
    }
    if (length && length < 80u) {
        (void)lks_uart_send(message, length);
    }
}

void diagnostic_log(unsigned level, const char *message)
{
    if (level && level <= log_level) {
        reply(message);
    }
}

void diagnostic_init(DiagnosticSource read_source, uint32_t ticks_per_second)
{
    source = read_source;
    clock_hz = ticks_per_second;
    interval = clock_hz / 20u;
#ifndef BENCH_DEBUG_UART
    text = true;
    streaming = false;
#else
    text = false;
    streaming = true;
#endif
    discard = receive_turn = previous_running = false;
    used = stage = mode_switch = 0;
    last = sequence = rejected = 0;
    log_level = 2;
#ifndef BENCH_DEBUG_UART
    group=GROUP_BASIC;
#ifndef LKS_BENCH_BUILD
    status_row=0;
#endif
#endif
}

static void reply_fields(const char *label, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    char bytes[PROTOCOL_TEXT_FIELD_BYTES];
    size_t length = protocol_text_fields(bytes, label, a, b, c, d);
    (void)lks_uart_send(bytes, length);
}

#ifndef BENCH_DEBUG_UART
/** Parse exactly count nonnegative decimal values with bounded accumulation. */
static bool arguments(const char *cursor, uint32_t values[], unsigned count)
{
    for (unsigned i=0; i<count; ++i) {
        if (*cursor++!=' ' || *cursor<'0' || *cursor>'9') return false;
        uint32_t value=0u;
        do {
            unsigned digit=(unsigned)(*cursor++-'0');
            if (value>(UINT32_MAX-digit)/10u) return false;
            value=value*10u+digit;
        } while (*cursor>='0' && *cursor<='9');
        values[i]=value;
    }
    return *cursor=='\0';
}

static bool motor_control(void)
{
    bool accepted;
    uint32_t values[6];
    if (!text) {
        if (!strcmp(line,"STOP")) { motor_request_stop(); return true; }
        return false;
    }
#ifdef MOTOR_TIMING_TRACE
    /* Two bounded pages fit the 256-byte TX queue, pinned to one rejection. */
    static MotorTimingTrace saved;
    if (!strcmp(line,"ARMTRACE")) {
        if (!motor_trace_read(&saved)) {
            saved.serial=0u;
            reply("NO TRACE\r\n");
            return true;
        }
        reply_fields("TR0 ",saved.serial,saved.cycle,saved.reason,saved.conditions);
        reply_fields("TR1 ",saved.entry_time,saved.before_time,saved.after_time,saved.pwm_count);
        reply_fields("TR2 ",(uint32_t)saved.entry,(uint32_t)saved.before,
                     (uint32_t)saved.after,saved.adc_flags);
        return true;
    }
    if (!strcmp(line,"ARMWINDOW")) {
        if (!saved.serial) { reply("NO TRACE\r\n"); return true; }
        static const char *const labels[]={"TRP ","TRS ","TRA "};
        reply_fields("TR3 ",saved.serial,saved.cycle,saved.reason,saved.conditions);
        for (unsigned i=0; i<TRACE_WINDOWS; ++i) {
            const MotorTraceWindow *w=&saved.window[i];
            reply_fields(labels[i],w->start,w->end,w->phases,w->pwm_count);
        }
        return true;
    }
#endif
    if (!strcmp(line,"SAMPLEWHY")) {
        MotorSampleFault fault;
        if (!motor_sample_fault(&fault)) { reply("BUSY\r\n"); return true; }
        reply_fields("SAMPLEWHY reason,cycle,tick,stage ",fault.reason,fault.cycle,
                     (uint32_t)fault.tick,fault.stage_cycle);
        reply_fields("SAMPLEWHY ADCIF,PWMIF,0,0 ",fault.adc_flags,fault.pwm_flags,0u,0u);
        return true;
    }
    if (!strcmp(line,"RTSTOP")) {
        MotorOverrun stop=motor_overrun_status();
        reply_fields("RTSTOP valid,gap,pwm,adc ",stop.valid,stop.interval_ticks,stop.pwm_count,stop.adc_count);
        reply_fields("RTSTOP pwm,adc,sched,uart ",stop.pwm_ticks,stop.adc_ticks,
                     stop.schedule_ticks,stop.diagnostic_ticks);
        reply_fields("RTSTOP PWMIF,ADCIF,0,0 ",stop.pwm_flags,stop.adc_flags,0u,0u);
        return true;
    }
    if (!strcmp(line,"RTWINDOW")) {
        MotorWindowStats w;
        if (!motor_window_stats(&w)) { reply("BUSY\r\n"); return true; }
        reply_fields("WIN ticks,boundaries,expired,armed ",w.ticks,w.boundaries,w.expired,w.armed);
        reply_fields("WIN received,late,min,period ",w.completed,w.late,w.min_margin,MOTOR_PWM_PERIOD_TICKS);
        return true;
    }
    if (!strcmp(line,"RTSTATS")) {
        MotorIrqStats stats=motor_irq_stats();
        reply_fields("RT pwm,adc,poll,maxPWM ",stats.pwm_count,stats.adc_count,
                     stats.poll_max_ticks,stats.pwm_max_ticks);
        reply_fields("RT maxADC,0,0,0 ",stats.adc_max_ticks,0u,0u,0u);
        return true;
    }
#ifdef V03_STAGE_PROBE
    if (!strcmp(line,"STAGEWHY")) {
        if (motor_state()!=MOTOR_STOP) { reply("BUSY\r\n"); return true; }
        reply_fields("STAGE entry,tick,IF0,ok ",stage_probe.first_entry,stage_probe.first_tick,
                     stage_probe.first_flags,stage_probe.applied);
        reply_fields("STAGE early,late,t0,min ",stage_probe.early,stage_probe.late,
                     stage_probe.t0,stage_probe.min_tick);
        reply_fields("STAGE max,0,0,0 ",stage_probe.max_tick,0u,0u,0u);
        return true;
    }
#endif
    if (!strcmp(line,"STOPWHY")) {
        uint32_t reason, detail;
        motor_stop_status(&reason,&detail);
        reply_fields("STOP reason,detail,0,0 ",reason,detail,0u,0u);
        return true;
    }
    if (!strcmp(line,"STOP")) {
        motor_request_stop();
        accepted=motor_state()==MOTOR_STOP;
    } else if (!strcmp(line,"START")) accepted=motor_request_start();
    else if (!strcmp(line,"ALIGN")) accepted=motor_request_align();
    else if (!strcmp(line,"AUTOSTART")) accepted=motor_request_auto_start();
    else if (!strncmp(line,"TIMING ",7u)) {
        accepted=arguments(line+6,values,2u) && motor_configure_timing(values[0],values[1]);
    } else if (!strncmp(line,"RAMP ",5u)) {
        accepted=false;
        bool extended=arguments(line+4,values,6u);
        if ((extended || arguments(line+4,values,3u)) &&
            (!extended || (values[3]<=500u && values[4]<=500u && values[5]<=40000u &&
             values[3] && values[4] && values[5])) && values[0]<=UINT8_MAX &&
            values[1]<=UINT8_MAX && values[2]<=UINT16_MAX) {
            MotorStartupRamp ramp={(uint8_t)values[0],(uint8_t)values[1],(uint16_t)values[2],
                extended ? (uint16_t)values[3] : 0u, extended ? (uint16_t)values[4] : 0u,
                extended ? (uint16_t)values[5] : 0u};
            accepted=motor_configure_startup_ramp(&ramp);
        }
    } else if (!strncmp(line,"OPEN ",5u)) {
        accepted=arguments(line+4,values,2u) && values[0]<6u &&
            clock_hz>=1000u && values[1]<=0x7fffffffu/(clock_hz/1000u) &&
            motor_request_open_loop((uint8_t)values[0],values[1]*(clock_hz/1000u));
    } else if (!strncmp(line,"ALIGNCFG ",9u)) {
        accepted=false;
        if (arguments(line+8,values,3u) && values[0]<6u && values[1]<=1000u &&
            clock_hz>=1000u && values[2]<=0x7fffffffu/(clock_hz/1000u)) {
            MotorAlignParameters profile={(uint8_t)values[0],(uint16_t)values[1],
                                          values[2]*(clock_hz/1000u)};
            accepted=motor_configure_align(&profile);
        }
    } else if (!strncmp(line,"FIXED ",6u)) {
        accepted=arguments(line+5,values,1u) && values[0]<6u &&
                 motor_request_fixed_sector((uint8_t)values[0]);
    } else if (!strcmp(line,"IDLE")) accepted=motor_state()==MOTOR_STOP && motor_request_clear();
    else if (!strcmp(line,"CLEAR")) accepted=motor_state()==MOTOR_FAULT && motor_request_clear();
    else if (!strncmp(line,"PWM ",4u)) {
        accepted=arguments(line+3,values,2u) && values[0]<6u && values[1]<=1000u &&
                 motor_request_sector((uint8_t)values[0],(uint16_t)values[1]);
    } else if (!strncmp(line,"LIMITS ",7u)) {
        accepted=false;
        if (arguments(line+6,values,4u) && values[0]<=255u && values[1]<=1000u &&
            clock_hz>=1000u && values[3]<=0x7fffffffu/(clock_hz/1000u)) {
            MotorParameters limits={(uint8_t)values[0],(uint16_t)values[1],values[2],
                                    values[3]*(clock_hz/1000u)};
            accepted=motor_configure(&limits);
        }
    } else return false;
    reply(accepted ? "OK\r\n" : "ERR MOTOR\r\n");
    return true;
}
#endif

static void command(void)
{
    DiagnosticSnapshot state;
    LksUartStats stats;
    unsigned rate;
#ifndef BENCH_DEBUG_UART
    if (motor_control()) return;
    if (!strncmp(line,"GROUP ",6u)) {
        if (!text) return;
        if (!strcmp(line+6,"BASIC")) group=GROUP_BASIC;
        else if (!strcmp(line+6,"CURRENT")) group=GROUP_CURRENT;
        else if (!strcmp(line+6,"STARTUP")) group=GROUP_STARTUP;
        else { reply("ERR GROUP\r\n"); return; }
        stage=0u;
        reply("OK GROUP\r\n");
        return;
    }
#endif
    switch (protocol_text_parse(line, &rate)) {
    case DIAG_HELP:
        reply("HELP VERSION STATUS SAMPLE STATS STREAM RATE LOG MODE\r\n");
#ifndef BENCH_DEBUG_UART
        reply("GROUP BASIC | CURRENT | STARTUP\r\n");
        reply("START | STOP | STOPWHY | IDLE | CLEAR | PWM sector duty_permille\r\n");
        reply("FIXED sector | ALIGN | ALIGNCFG sector duty_permille hold_ms\r\n");
        reply("OPEN sector interval_ms\r\n");
        reply("TIMING open_hold_ms transfer_timeout_ms\r\n");
        reply("AUTOSTART | RAMP initial_hz target_hz ramp_ms [initial_duty target_duty rise_ms]\r\n");
#ifdef V03_LOGIC_ONLY
        reply("LOGIC ONLY: LIMITS pole_pairs duty_permille 0 timeout_ms\r\n");
#else
        reply("LIMITS pole_pairs duty_permille current_mA timeout_ms\r\n");
#endif
#endif
        break;
    case DIAG_VERSION:
#ifndef BENCH_DEBUG_UART
#ifdef MOTOR_TIMING_TRACE
        reply("V0.3.0-dev " PWM_IMAGE "rt02br2-trace02 JustFloat-V03/1\r\n");
#else
#ifdef RT01_TX_IRQ
        reply("V0.3.0-dev " PWM_IMAGE "rt02br2-irq01 JustFloat-V03/1\r\n");
#else
#if LKS_OC_SOURCE == 3
        reply("V0.3.0-dev " PWM_IMAGE "rt02br2-oc-r69 JustFloat-V03/1\r\n");
#elif LKS_OC_SOURCE == 2
        reply("V0.3.0-dev " PWM_IMAGE "rt02br2-oc-u JustFloat-V03/1\r\n");
#elif defined(V03_STAGE_PROBE)
        reply("V0.3.0-dev " PWM_IMAGE "a1-stage1 JustFloat-V03/1\r\n");
#elif defined(V03_CUTOFF_WITNESS)
        reply("V0.3.0-dev " PWM_IMAGE "a2-trip50 JustFloat-V03/1\r\n");
#elif defined(V03_LOGIC_ONLY)
        reply("V0.3.0-dev " PWM_IMAGE "a1-logic JustFloat-V03/1\r\n");
#else
        reply("V0.3.0-dev " PWM_IMAGE "runr1-dma JustFloat-V03/1\r\n");
#endif
#endif
#endif
#else
        reply("V0.2 DEBUG-01 JustFloat-M3/1\r\n");
#endif
        break;
    case DIAG_STATUS:
        if (!text) break;
#ifndef LKS_BENCH_BUILD
        if (!source(&snapshot)) { reply("BUSY\r\n"); break; }
        Protection_ReadStatus(&status_hw);
        status_row=1u;
#else
        if (!source(&state)) { reply("BUSY\r\n"); break; }
        reply_fields("STATUS running,current,count,faults ",
                     state.running,state.frame_current,state.sample_count,state.timing_faults);
#endif
        break;
    case DIAG_SAMPLE:
        if (text) {
            if (!source(&state)) { reply("BUSY\r\n"); break; }
            reply_fields("SAMPLE raw_mask,U,V,W ", state.frame.raw_mask,
                                 (uint32_t)state.frame.phase[0].raw,
                                 (uint32_t)state.frame.phase[1].raw,
                                 (uint32_t)state.frame.phase[2].raw);
        }
        break;
    case DIAG_STATS:
        if (text) {
            stats = lks_uart_stats();
            reply_fields("STATS drop,overflow,error,rejected ",
                                 stats.tx_dropped, stats.rx_overflow,
                                 stats.rx_errors, rejected);
        }
        break;
    case DIAG_STREAM:
        streaming = rate != 0;
        stage = 0;
        reply("OK\r\n");
        break;
    case DIAG_RATE:
        interval = clock_hz / rate;
        reply("OK\r\n");
        break;
    case DIAG_LOG:
        log_level = rate;
        reply("OK\r\n");
        break;
    case DIAG_MODE_TEXT:
        if (!text) {
            mode_switch = TO_TEXT;
            stage = 0;
        }
#ifndef BENCH_DEBUG_UART
        else reply("OK TEXT\r\n");
#endif
        break;
    case DIAG_MODE_JUSTFLOAT:
        if (text) {
            mode_switch = TO_JUSTFLOAT;
        }
        break;
    default:
        ++rejected;
        reply("ERR command\r\n");
        break;
    }
}

static void receive_one(void)
{
    uint8_t byte;
    bool gap;
    bool available = lks_uart_receive(&byte, &gap);
    if (gap) {
        discard = true;
    }
    if (!available) {
        return;
    }
    if (byte == '\r' || byte == '\n') {
        if (!discard && used) {
            line[used] = '\0';
            if (!mode_switch) command();
#ifndef BENCH_DEBUG_UART
            else if (!strcmp(line,"STOP")) motor_request_stop();
#endif
        } else if (discard) {
            ++rejected;
            reply("ERR line\r\n");
        }
        used = 0;
        discard = false;
    } else if (!discard) {
        if (used == sizeof line - 1 || byte < 32 || byte > 126) {
            discard = true;
        } else {
            line[used++] = (char)byte;
        }
    }
}

#ifndef LKS_BENCH_BUILD
/** Encode one line per non-RX visit. Captured fields stay pinned across all rows. */
static void send_status_row(void)
{
    if (status_row==1u) {
        reply_fields("MOTOR state,carrier,MOE,sector ",snapshot.motor_state,
                     status_hw.carrier,status_hw.moe,snapshot.applied_sector);
        status_row=2u;
    } else if (status_row==2u) {
        reply_fields("FAULT latched,reason,EIF,RAW ",status_hw.latched,status_hw.reason,
                     status_hw.eif,status_hw.raw);
        status_row=3u;
    } else {
        reply_fields("STATUS running,current,count,faults ",snapshot.running,
                     snapshot.frame_current,snapshot.sample_count,snapshot.timing_faults);
        status_row=0u;
    }
}
#endif

void diagnostic_poll(uint32_t ticks)
{
    DiagnosticSnapshot latest;
    lks_uart_service();
    if (mode_switch) {
        if (lks_uart_tx_failed()) {
            /* Cancel the transition, never acknowledge a possibly busy line. */
            mode_switch=NO_SWITCH;
            stage=0;
        } else if (lks_uart_idle()) {
            text = mode_switch == TO_TEXT;
            mode_switch = NO_SWITCH;
            reply("OK TEXT\r\n");
        } else {
            receive_one();
        }
        return;
    }

    /* One byte per visit. Alternate with telemetry even under continuous RX. */
    receive_turn = !receive_turn;
    if (receive_turn) {
        receive_one();
        return;
    }
#ifndef LKS_BENCH_BUILD
    if (status_row) {
        send_status_row();
        return;
    }
#endif
    if (text) {
        if ((uint32_t)(ticks - last) >= interval) {
            last = ticks;
            if (!source(&latest)) return;
            if (latest.running != previous_running) {
                previous_running = latest.running;
                reply(latest.running ? "EVENT PWM RUNNING\r\n" : "EVENT PWM STOPPED\r\n");
            }
        }
        return;
    }
    if (!streaming) {
        return;
    }
    if (!stage) {
        if ((uint32_t)(ticks - last) >= interval) {
            last = ticks;
            ++sequence;
            if (source(&snapshot)) stage = 1;
        }
    } else if (stage <= JUSTFLOAT_CHANNELS) {
#ifndef BENCH_DEBUG_UART
        unsigned channel=stage-1u;
        uint8_t *out=&frame[channel*4u];
        if (group==GROUP_STARTUP)
            justfloat_startup_channel(out,&snapshot,channel,sequence,clock_hz);
        else if (channel==14u) justfloat_store(out,(float)group);
        else if (group==GROUP_CURRENT && channel==12u) {
            /* Three status nibbles preserve all phases alongside group ID. */
            uint32_t statuses=0u;
            for (unsigned phase=0u; phase<3u; ++phase) {
                CurrentSampleStatus status=snapshot.sample_count ?
                    snapshot.frame.phase[phase].status : CURRENT_MISSING;
                statuses|=((uint32_t)status & 15u)<<(4u*phase);
            }
            justfloat_store(out,(float)statuses);
        } else if (group==GROUP_CURRENT && channel==13u) {
            justfloat_store(out,(float)(snapshot.frame.calibration_version & 0xffffffu));
        } else if (channel==15u || group==GROUP_CURRENT)
            justfloat_channel(out,&snapshot,channel,sequence);
        else {
            float value=0.0f;
            switch (channel) {
            case 0: value=(float)snapshot.motor_state; break;
            case 1: value=(float)snapshot.applied_sector; break;
            case 2: value=(float)(snapshot.frame.pwm_cycle & 0xffffffu); break;
            case 3: value=(float)snapshot.frame_current; break;
            case 4: value=(float)(snapshot.sample_count & 0xffffffu); break;
            case 5: value=(float)(snapshot.timing_faults & 0xffffffu); break;
            case 6: value=(float)snapshot.running; break;
            case 7: value=-1.0f; break;
            default: break;
            }
            justfloat_store(out,value);
        }
#else
        justfloat_channel(&frame[(stage - 1u) * 4u], &snapshot, stage - 1u, sequence);
#endif
        ++stage;
    } else {
        if (!source(&latest)) { stage=0; return; }
        /* Only records still being encoded can be canceled. A STOP or
         * restart can restore the same flags before this step runs.
         */
        if (latest.frame_epoch == snapshot.frame_epoch &&
#ifndef BENCH_DEBUG_UART
            latest.motor_state == snapshot.motor_state &&
            latest.applied_sector == snapshot.applied_sector &&
            latest.startup_current_valid == snapshot.startup_current_valid &&
            latest.frame.calibration_version == snapshot.frame.calibration_version &&
#endif
            latest.running == snapshot.running &&
            latest.frame_current == snapshot.frame_current) {
            static const uint8_t tail[] = {0, 0, 0x80, 0x7f};
            memcpy(&frame[JUSTFLOAT_SIZE - sizeof tail], tail, sizeof tail);
            (void)lks_uart_send(frame, sizeof frame);
        }
        stage = 0;
    }
}
#endif
