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
/** PWM T0 IRQ and ADC0 IRQ hooks. Both execute at the same priority. */
void motor_pwm_irq(void);
void motor_adc_irq(void);
#endif
#endif
