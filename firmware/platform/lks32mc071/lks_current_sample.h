#ifndef LKS_CURRENT_SAMPLE_H
#define LKS_CURRENT_SAMPLE_H

#include "../../motor/current/current_sample.h"

typedef struct {
    CurrentTrigger trigger;
    uint32_t trigger_closed_at;
    bool boundary_at_close;
    bool trigger_closed;
    bool pending;
    bool needs_idle_init;
    bool streaming;
} LksCurrentSampler;

typedef struct {
    int16_t tick;
    bool boundary;
    bool compare;
} LksCurrentPwmEvent;

/* Last ADC finish attempt, retained for Watch after STOP. */
typedef struct {
    uint32_t finish_count;
    uint32_t stream_preparations, stream_channel_writes;
    uint32_t pwm_cycle;
    uint32_t adc_flags;
    uint8_t sector;
    bool attributed;
    bool adc_idle;
} LksCurrentDebug;

extern volatile LksCurrentDebug g_m3_adc_debug;

LksCurrentPwmEvent lks_current_pwm_event(void);
void lks_current_clear_pwm_events(void);
void lks_current_ack_pwm_event(LksCurrentPwmEvent event);
void lks_current_cancel(LksCurrentSampler *sampler);
/* Caller holds PWM outputs off. Sector selects the shunt via the six-step map.
 * Static frames use pwm_cycle = 0 because software triggers the conversion.
 */
bool lks_current_sample_stopped(LksCurrentSampler *sampler, uint8_t sector,
                                const CurrentCalibration *calibration,
                                CurrentSampleFrame *frame);
bool lks_current_recover(LksCurrentSampler *sampler);
/** Configure the sink channel while gated; no wait or trigger enable. */
bool lks_current_stream_prepare(LksCurrentSampler *sampler, uint8_t sector,
                                const CurrentCalibration *calibration);
/** Poll once with trigger gated or in a verified pre-trigger T0 window. Stale flags require fresh readback. */
bool lks_current_stream_ready(void);
/** Commit the applied sector after idle and flag checks, gated or before the center trigger. */
bool lks_current_stream_select(LksCurrentSampler *sampler, uint8_t sector, uint8_t sink);
/** Consume one completed streaming slot, preserving the original flag checks. */
bool lks_current_stream_read(LksCurrentSampler *sampler, uint16_t *word);
/** Enable the trigger after the caller has validated the first window. */
void lks_current_stream_enable(LksCurrentSampler *sampler);
/* On completion or error, mask TADC0 and snapshot timing before Finish. */
bool lks_current_close_if_ready(LksCurrentSampler *sampler);

/* Exclusive ADC0 and TMR0 ownership. Call with ADC idle, after MCPWM clock setup.
 * The board owner configures OPA and supplies the verified compare/window policy.
 * Serialize Init, Arm and Finish in one PWM timing owner.
 */
void lks_current_init(LksCurrentSampler *sampler, int16_t compare_tick);
/* Arm for a staged restart or an effective period, strictly before TADC0. */
bool lks_current_arm(LksCurrentSampler *sampler, uint32_t cycle, uint8_t sector,
                     bool in_window, const CurrentCalibration *calibration);
/* Call after the conversion deadline. Set before_next_compare only if no
 * subsequent TADC0 could have occurred. Failure to finish safely requires idle Init.
 */
bool lks_current_finish(LksCurrentSampler *sampler, uint32_t now_cycle,
                        bool before_next_compare, CurrentSampleFrame *frame);

/* Exclusive ADC0 ownership for foreground analog controls. Initialize only
 * when PWM synchronous sampling has no owner. Clock must already be running. */
void lks_knob_init(void);
bool lks_knob_read(uint16_t *position);

#endif
