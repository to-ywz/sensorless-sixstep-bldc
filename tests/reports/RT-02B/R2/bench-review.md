# R2 16 kHz DMA 停机实板

95ad34fd 加本地 R2，外部 OC，COM8。镜像 SHA-256 E75851DDE96DD48DC72C84CB2A136BDEF307628CD63C613F21AA95361987C248。[烧录](board16/jlink-public.log)后逐地址核对 [回读](board16/readback.bin) 23144 个 HEX 数据字节一致。无功率输出，T02 BLOCKED。

- [首次查询](board16/first.jsonl)连续 5 次 STATUS BUSY。仅主机只读查询改为最多 24 次错相尝试。[短窗口](board16/window.jsonl)两次 IDLE、MOE=0。两端分别相差一个在途样本和零个在途样本。
- [负载原始记录](board16/matrix.jsonl) TEXT-1 的 RTWINDOW 间隔 8.326 s，T0、武装、及时原码均新增 134151，按主机时标约 16113 次/s。BASIC-1 返回 TEXT 后出现调度超期，最后完成的 STATUS 仍为 IDLE，此后 RTSTATS 已与停机计数相同。两条模式命令合计只收到 OK TEXT，未捕获完整 JustFloat 帧。矩阵共 32 次 STATUS BUSY，5 次 SAMPLEWHY BUSY，1 次 RTWINDOW BUSY。该窗含停机时间，排除吞吐统计。OFF、QUERY、后续轮次及主动 STOP 未执行。
- [停机复核](board16/stopped.jsonl)两次 STOP，carrier=0、MOE=0、无锁存。累计 PWM IRQ、T0、武装、ADC IRQ、及时接纳均为 3118579，过期、武装迟到、timing_faults 均 0。首次启用后余量 587 ticks。PWM/ADC 函数内最大 1166/987 ticks，ADC 较 R1 的 2068 降低约 52.3%。没有独立完整 ISR 余量证据，未判定 5 µs 通过。
- [停机只读 RAM](board16/watch-public.log)依据当前 Keil map，g_m3_adc_debug 位于 0x200003c0，完成 3118579，配置和通道写入各 1 次。overrun 位于 0x200000c8。STOP reason=3，迟到 49616 ticks，允许 48000。冻结间隔 55397，上一调度段 2699，diagnostic_poll 跨度 49758，区间含 PWM/ADC 各 18 次中断，函数内累计 13518/17766。各耗时重叠，不能直接相加。诊断调用跨过调度期限，具体子路径未测。优先区分 STATUS 成帧、回复编码与遥测调度。未清故障或重启。
