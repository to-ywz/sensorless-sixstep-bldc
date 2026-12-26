# RT-02B-R1 offline review

Base `2cb4a4d`, candidate worktree `review/v03-rt02b-runtime`. T02 BLOCKED.

## Implementation

Carrier startup prepares the first sink channel, gain and calibration with ADC TRIG and IE gated. TRIG is the hardware source-enable register. The first verified boundary enables that source after idle/flag and window checks. Steady T0 only advances sample ownership. A sector request records the sink from the six-step map. Only a successfully applied sector can reach the subsequent gated ADC commit, which edits the CHN0 slot only when the sink changes. Busy conversions and stale W1C flags require a later fresh read. A first readiness or late-enable failure consumes the idle recovery allowance. A second before a timely raw frame stops sampling. Active late-arm faults retain the existing stop path.

## Evidence

- `host-16.log` and `host-10.log` record the formal and TRACE host runs, including 1024 consecutive simulated completions, no repeat full preparation and the two-boundary stale-conversion stop. Existing STOP, FAIL, sector/epoch races and UART DMA tests pass.
- `build-16.log`, `build-10.log`, `build-trace16.log` record Motor Control builds and image SHA-256. Each has zero errors and warnings.
- Debug counters `g_m3_adc_debug.stream_preparations` and `stream_channel_writes` count actual adapter calls/writes per initialization. Stationary steady state expects both flat after the first configuration. Keil Watch after STOP preserves these counters.
- TRACE-only `segment_max` records PWM entry in service through staging, first/resume commit, ADC validation, finish, and publication in SysTick ticks. These successful-path maxima include probe overhead, exclude wrapper/exception overhead and can originate on different cycles.

## Pending board acceptance

With separate authorization and isolated output, verify first T0 and continuous 16 kHz completion before adding communication load, then repeat at 10 kHz. Record RTWINDOW/RTSTATS deltas, hardware reference, post-enable margin and complete ADC exit to the next deadline. Separate TRACE from DMA results. For 48 MHz nominal, 5 us corresponds to 240 ticks. Independent timing evidence, actual config counts and loaded throughput remain pending. Keep MOE=0.
