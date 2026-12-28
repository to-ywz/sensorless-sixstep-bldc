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
#ifdef MOTOR_PWM_10K
    MOTOR_PWM_HALF_PERIOD_TICKS = 2400,
#else
    MOTOR_PWM_HALF_PERIOD_TICKS = 1500,
#endif
    MOTOR_PWM_COUNT_SPAN_TICKS = 2u * MOTOR_PWM_HALF_PERIOD_TICKS,
    MOTOR_PWM_PERIOD_TICKS = MOTOR_PWM_COUNT_SPAN_TICKS + 1u,
    MOTOR_FRAME_MAX_AGE_TICKS = 2u * MOTOR_PWM_PERIOD_TICKS
};
#define MOTOR_STAGE_LATEST (-256)
/** Rounded center-aligned compare width for validated permille duty. */
static inline uint32_t motor_pwm_width(uint16_t duty)
{
    return (MOTOR_PWM_PERIOD_TICKS*duty+500u)/1000u;
}
MotorStageResult lks_motor_pwm_stage(uint8_t sector, uint16_t duty);
bool lks_motor_pwm_start_carrier(void);
#if defined(COMM01_ISOLATED) || defined(TEST_MOTOR_IRQ)
/** Force all pairs off. Only for the isolated two-boundary sequence. */
bool lks_motor_pwm_break(void);
/** Commit and verify the register map with MOE held low. */
bool lks_motor_pwm_make(uint8_t sector, uint16_t duty);
#endif
/** Prepare the three analog BEMF inputs while disarmed. */
bool lks_bemf_inputs(void);
/** Candidate TIMER1 one-shot. Called only for opted-in sensorless startup. */
void lks_step_timer(uint32_t ticks);
void lks_step_cancel(void);
/** Select the actual floating phase against BEMF0_MID. */
bool lks_bemf_select(uint8_t phase, bool rising);
void lks_bemf_mask(void);
/** Configure and verify the protected T0 interrupt enable. */
bool lks_motor_pwm_boundary_irq(bool enable);
#endif
