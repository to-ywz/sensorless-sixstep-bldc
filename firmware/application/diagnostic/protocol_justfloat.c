#include "protocol_justfloat.h"
#include <float.h>
#include <string.h>

typedef char JustFloatRequiresBinary32[
    sizeof(float) == 4 && FLT_RADIX == 2 && FLT_MANT_DIG == 24 && FLT_MAX_EXP == 128 ? 1 : -1];

void justfloat_store(uint8_t bytes[4], float value)
{
    uint32_t bits;
    unsigned i;
    memcpy(&bits, &value, sizeof bits);
    /* Map infinities and NaNs to the same zero used for unavailable values. */
    if ((bits & 0x7f800000u) == 0x7f800000u) {
        bits = 0;
    }
    for (i = 0; i < 4; ++i) {
        bytes[i] = (uint8_t)(bits >> (8u * i));
    }
}

void justfloat_channel(uint8_t bytes[4], const DiagnosticSnapshot *snapshot,
                       unsigned channel, uint32_t sequence)
{
    const CurrentSampleFrame *frame = &snapshot->frame;
    unsigned valid = snapshot->frame_current && frame->calibration_version ?
                     frame->valid_mask : 0;
    float value = 0.0f;
    if (channel < 3) {
        if (frame->raw_mask & (1u << channel)) {
            value = (float)frame->phase[channel].raw;
        }
    } else if (channel < 6) {
        unsigned phase = channel - 3u;
        if (valid & (1u << phase)) {
            value = (float)frame->phase[phase].microamps * 1.0e-6f;
        }
    } else {
        switch (channel) {
        case 6: value = (float)frame->sector; break;
        case 7: value = (float)(frame->pwm_cycle & 0xffffffu); break;
        case 8: value = (float)snapshot->running; break;
        case 9: value = (float)snapshot->frame_current; break;
        case 10: value = (float)frame->raw_mask; break;
        case 11: value = (float)valid; break;
        case 12: case 13: case 14:
            value = (float)(snapshot->sample_count ?
                            frame->phase[channel - 12u].status : CURRENT_MISSING);
            break;
        case 15: value = (float)(sequence & 0xffffffu); break;
        default: break;
        }
    }
    justfloat_store(bytes, value);
}

#ifndef BENCH_DEBUG_UART
void justfloat_startup_channel(uint8_t bytes[4], const DiagnosticSnapshot *snapshot,
                               unsigned channel, uint32_t sequence, uint32_t clock_hz)
{
    uint8_t valid=snapshot->startup_current_valid ? snapshot->frame.valid_mask : 0u;
    float ms_per_tick=clock_hz ? 1000.0f/(float)clock_hz : 0.0f;
    float value=0.0f;
    switch (channel) {
    case 0: value=(float)snapshot->motor_state; break;
    case 1: value=(float)snapshot->applied_sector; break;
    case 2: value=(float)snapshot->applied_duty_permille; break;
    case 3:
        if (snapshot->command_centihz)
            value=(float)snapshot->command_centihz*0.01f;
        else if (snapshot->sector_interval_ticks)
            value=(float)clock_hz/(6.0f*(float)snapshot->sector_interval_ticks);
        break;
    case 4: value=(float)snapshot->sector_interval_ticks*ms_per_tick; break;
    case 5: case 6: case 7:
        if (valid & (1u<<(channel-5u)))
            value=(float)snapshot->frame.phase[channel-5u].microamps*1.0e-6f;
        break;
    case 8: value=(float)valid; break;
    case 9: value=(float)snapshot->phase_elapsed_ticks*ms_per_tick; break;
    case 10: value=(float)snapshot->stop_reason; break;
    case 11: value=(float)snapshot->stop_detail; break;
    case 12: value=(float)snapshot->running; break;
    case 13: value=(float)snapshot->startup_elapsed_ticks*ms_per_tick; break;
    case 14: value=2.0f; break;
    case 15: value=(float)(sequence & 0xffffffu); break;
    default: break;
    }
    justfloat_store(bytes,value);
}
#endif
