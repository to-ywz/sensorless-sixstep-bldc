/**
 * @file motor_runtime.h
 * @brief Foreground motor requests, runtime state and platform interrupt hooks.
 */
#ifndef MOTOR_RUNTIME_H
#define MOTOR_RUNTIME_H
#include <stdint.h>
#include <stdbool.h>
typedef enum { MOTOR_INIT, MOTOR_IDLE, MOTOR_STARTUP, MOTOR_RUN, MOTOR_STOP, MOTOR_FAULT } MotorState;
typedef struct {
    uint8_t pole_pairs;
    uint16_t max_duty_permille;
    uint32_t max_current_ma;
    uint32_t start_timeout_ticks;
} MotorParameters;
#ifndef MOTOR_M5_RELEASE
typedef enum { MOTOR_NO_REQUEST, MOTOR_ACCEPTED, MOTOR_ARGUMENT, MOTOR_BUSY,
               MOTOR_INHIBITED, MOTOR_CANCELLED, MOTOR_TIMEOUT } MotorReply;
extern volatile MotorReply motor_reply;
#endif
extern volatile uint8_t motor_applied_sector;
const MotorParameters *motor_parameters(void);
bool motor_startup_result(bool success);
uint32_t motor_clock(void);
/* Foreground owner only. Requests are discarded at STOP or fault. */
bool motor_request_sector(uint8_t sector, uint16_t duty_permille);
bool motor_request_start(void);
void motor_request_stop(void);
bool motor_request_clear(void);
/** Return the foreground-owned motor state. */
MotorState motor_state(void);
#ifdef MOTOR_M5_RELEASE
/** Apply a complete limit set while disarmed. Zero defaults block START.
 *  Alignment uses motor_request_sector and motor_request_start on the foreground owner.
 */
bool motor_configure(const MotorParameters *parameters);
/** Copy the first stop reason and its detail for the current session. */
void motor_stop_status(uint32_t *reason, uint32_t *detail);
typedef struct {
    uint32_t pwm_count, adc_count;
    uint32_t pwm_max_ticks, adc_max_ticks, poll_max_ticks;
} MotorIrqStats;
/** Snapshot interrupt counts, worst handler durations and foreground gap. */
MotorIrqStats motor_irq_stats(void);
typedef struct {
    uint32_t valid, interval_ticks;
    uint32_t pwm_count, adc_count, pwm_ticks, adc_ticks;
    uint32_t schedule_ticks, diagnostic_ticks, pwm_flags, adc_flags;
} MotorOverrun;
/** Copy the first scheduler overrun before recovery clears the record. */
MotorOverrun motor_overrun_status(void);
typedef struct {
    uint32_t reason, cycle, adc_flags, pwm_flags;
    int32_t tick;
    uint32_t stage_cycle;
} MotorSampleFault;
/** Copy the last rejected sampling window for UART diagnostics. */
MotorSampleFault motor_sample_fault(void);
/** PWM T0 IRQ and ADC0 IRQ hooks. Both execute at the same priority. */
void motor_pwm_irq(void);
void motor_adc_irq(void);
#endif
#endif
