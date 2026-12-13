#ifndef LKS_MOTOR_PWM_H
#define LKS_MOTOR_PWM_H
#include <stdbool.h>
#include <stdint.h>
#define IO_SOFTWARE_PAIR       (MCPWM0_IO01_CH0_NS_BIT | MCPWM0_IO01_CH0_PS_BIT)
#define IO_DRIVER_N_INVERT     MCPWM0_IO01_CH0_NP_BIT
#define IO_PAIR_OFF            (IO_SOFTWARE_PAIR | IO_DRIVER_N_INVERT)
#define IO_HIGH_SIDE_PWM       (MCPWM0_IO01_CH0_NS_BIT | IO_DRIVER_N_INVERT)
#define IO_LOW_SIDE_ON         (IO_PAIR_OFF | MCPWM0_IO01_CH0_SCTRLN_BIT)
typedef enum { MOTOR_STAGE_BLOCKED, MOTOR_STAGE_APPLIED, MOTOR_STAGE_LATE } MotorStageResult;
/* Center-aligned MCPWM count includes both endpoints. The ADC age
 * guard uses the span, preserving its strict pre-boundary cutoff. */
enum {
    MOTOR_PWM_HALF_PERIOD_TICKS = 2400,
    MOTOR_PWM_COUNT_SPAN_TICKS = 2u * MOTOR_PWM_HALF_PERIOD_TICKS,
    MOTOR_PWM_PERIOD_TICKS = MOTOR_PWM_COUNT_SPAN_TICKS + 1u
};
#define MOTOR_STAGE_LATEST (-256)
MotorStageResult lks_motor_pwm_stage(uint8_t sector, uint16_t duty);
bool lks_motor_pwm_start_carrier(void);
/** Configure and verify the protected T0 interrupt enable. */
bool lks_motor_pwm_boundary_irq(bool enable);
#endif
