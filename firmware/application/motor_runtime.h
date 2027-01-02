/**
 * @file motor_runtime.h
 * @brief Foreground motor requests, runtime state and platform interrupt hooks.
 */
#ifndef MOTOR_RUNTIME_H
#define MOTOR_RUNTIME_H
#include <stdint.h>
#include <stdbool.h>
#include "../motor/current/current_sample.h"
/** STOP only. Measured signed scale sets direction. Reload LIMITS before IDLE. */
bool motor_load_calibration(const CurrentCalibration *measured);
/** Diagnostic counts since boot. Boundaries are serviced T0 flags, not hardware pulses. */
typedef struct {
    uint32_t boundaries, expired, armed, late, completed, min_margin, ticks;
} MotorWindowStats;
/** Foreground only. Discard on concurrent PWM/ADC update. */
bool motor_window_stats(MotorWindowStats *out);
#include "../motor/startup/align.h"
#include "../motor/startup/startup_ramp.h"
typedef enum {
    MOTOR_INIT, MOTOR_IDLE, MOTOR_STARTUP, MOTOR_RUN, MOTOR_STOP, MOTOR_FAULT,
    MOTOR_FIXED_SECTOR, MOTOR_ALIGN, MOTOR_OPEN_LOOP,
    MOTOR_AUTO_ALIGN, MOTOR_AUTO_OPEN, MOTOR_RAMP_UP, MOTOR_OPEN_LOOP_READY,
    MOTOR_BEMF_TRANSITION, MOTOR_CLOSED_LOOP
} MotorState;
typedef struct {
    uint8_t pole_pairs;
    uint16_t max_duty_permille;
    uint32_t max_current_ma;
    /** Absolute finite-test ceiling including closed loop, never reset at handoff. */
    uint32_t start_timeout_ticks;
} MotorParameters;
/** Optional forward-only takeover. All times use motor_clock ticks. */
typedef struct {
    uint32_t blank_ticks, tolerance_ticks;
    uint8_t required_edges;
    bool sector_zero_rising;
} MotorBemfSettings;
/** Configure while disarmed. NULL disables takeover. */
bool motor_configure_bemf(const MotorBemfSettings *settings);
/** Serialized comparator and timer events, using the same clock as PWM. */
bool motor_bemf_edge(uint8_t phase, bool rising, uint32_t captured);
void motor_commutation_timer(void);
/** Update the next applied duty from an independent speed loop. */
bool motor_speed_duty(uint16_t duty);
/** Return measured mechanical rpm, zero until closed loop. */
uint32_t motor_speed_rpm(void);
extern volatile uint8_t motor_applied_sector;
const MotorParameters *motor_parameters(void);
bool motor_startup_result(bool success);
uint32_t motor_clock(void);
/* Foreground owner only. Requests are discarded at STOP or fault. */
bool motor_request_sector(uint8_t sector, uint16_t duty_permille);
bool motor_request_start(void);
/** Energize the expected, already staged sector through the normal protection gate.
 * @param[in] expected_sector Applied sector, 0 to 5.
 * @return True only when the finite excitation was accepted.
 * @note Foreground only. Uses the configured startup timeout as a software limit.
 */
bool motor_request_fixed_sector(uint8_t expected_sector);
/** Set the alignment profile while stopped or idle. Times use motor_clock ticks. */
bool motor_configure_align(const MotorAlignParameters *profile);
/** Start alignment on a matching staged profile using the standard protection gate. */
bool motor_request_align(void);
/** Start fixed-interval forward commutation from the matching staged sector.
 * The interval is in core clock ticks. The existing startup timeout limits the run.
 */
bool motor_request_open_loop(uint8_t expected_sector, uint32_t interval_ticks);
/** Configure the electrical frequency ramp while disarmed. */
bool motor_configure_startup_ramp(const MotorStartupRamp *ramp);
/** STOP/IDLE only. Open-only hold or BEMF acquisition timeout in ms.
 * Zero selects hold until trial stop or an edge-count-derived transfer timeout.
 * Neither setting extends the absolute trial limit. */
bool motor_configure_timing(uint32_t hold_ms, uint32_t transfer_ms);
/** Explicitly start the configured automatic startup from the staged ALIGN sector. */
bool motor_request_auto_start(void);
void motor_request_stop(void);
bool motor_request_clear(void);
/** Initialize the controller after safe board and clock setup. */
/** NULL keeps BEMF disabled. Invalid settings stop before the carrier starts. */
void motor_runtime_init(const MotorBemfSettings *boot_bemf);
/** Run one cooperative foreground iteration. */
void motor_runtime_poll(void);
/** Return the foreground-owned motor state. */
MotorState motor_state(void);
/** Apply a complete limit set while disarmed. Zero defaults block START.
 *  Alignment uses the same duty, current and timeout limits.
 */
bool motor_configure(const MotorParameters *parameters);
/** Copy the first stop reason and its detail for the current session. */
void motor_stop_status(uint32_t *reason, uint32_t *detail);
/** PWM T0 IRQ and ADC0 IRQ hooks. Both execute at the same priority. */
void motor_pwm_irq(void);
void motor_adc_irq(void);
#endif
