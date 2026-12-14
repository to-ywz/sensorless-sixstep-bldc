#ifndef PROTOCOL_JUSTFLOAT_H
#define PROTOCOL_JUSTFLOAT_H

#include "../../motor/current/current_sample.h"

enum { JUSTFLOAT_SIZE = 68, JUSTFLOAT_CHANNELS = 16 };
typedef struct {
    CurrentSampleFrame frame;
    uint32_t sample_count;
    uint32_t timing_faults;
    uint32_t frame_epoch; /* Internal invalidation generation, omitted from wire format. */
    bool running;
    bool frame_current;
#ifndef BENCH_DEBUG_UART
    uint8_t motor_state;
    uint8_t applied_sector;
    uint16_t applied_duty_permille;
    uint32_t command_centihz;
    uint32_t sector_interval_ticks;
    uint32_t phase_elapsed_ticks;
    uint32_t startup_elapsed_ticks;
    uint32_t stop_reason;
    uint32_t stop_detail;
    bool startup_current_valid;
#endif
} DiagnosticSnapshot;

void justfloat_channel(uint8_t bytes[4], const DiagnosticSnapshot *snapshot,
                       unsigned channel, uint32_t sequence);
#ifndef BENCH_DEBUG_UART
/** Encode one STARTUP channel using the same frame sequence as other groups. */
void justfloat_startup_channel(uint8_t bytes[4], const DiagnosticSnapshot *snapshot,
                               unsigned channel, uint32_t sequence, uint32_t clock_hz);
#endif
void justfloat_store(uint8_t bytes[4], float value);
#endif
