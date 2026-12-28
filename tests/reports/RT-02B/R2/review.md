# R2 离线交付

基线 95ad34fd。[dma01 停机实测](bench-review.md)已归档。[dma02 停机实测](status/board16/review.md)已完成。T02 BLOCKED。

- [16 kHz](host-16.log) 和 [10 kHz](host-10.log) 主机回归通过，含保护 45 场景、CBC、UART DMA、采样抢占与扇区/STOP/FAIL 竞态。限流边界 Mock 覆盖 200 mA 等值与正负 201 mA 越界。每档正式和 TRACE 模拟从 AUTO_ALIGN 到开环斜坡，连续 3 个有效边沿接管，第四个检查占空比更新，漏过零 STOP。模拟时限 9600000 ticks，参数只供测试。
- [链接引用](call-sites.txt) 核对 ADC IRQ 改用 stream_read，前台 snapshot 构造完整帧。IRQ 仍检查事件、标志、ADC 空闲、周期、epoch、扇区、窗口和保护。版本冲突允许丢帧。dma01 的 ADC 函数内部最大 987 ticks，完整中断余量待测。
- Motor Control 使用 tools/automation/build_t01_trace.ps1。[16 kHz DMA](build-16.log)、[10 kHz DMA](build-10.log)、[16 kHz TRACE](build-trace16.log)、[R69](build-R69.log)、[U](build-U.log) 均为 0 错误 0 警告。[HEX 哈希和路径](sha256.txt)。后两组以 -NoTrace -OcSource R69 或 U 并指定 -GainCode 3 做编译覆盖，REF 比较仅供候选验证，未设实际过流动作点。禁止当作功率保护资格。
- 首测仅用外部 OC 默认 DMA 镜像，批准后先核对逐周期采样、STOP 和最大时延，再叠加 UART 负载。TRACE 数据单列，5 µs 完整余量需独立实测。16 kHz 下 90 000 rpm 对应每扇区约 111.1 µs、1.78 个载波周期。现有开环最短间隔 10 ms，且换相要撤销、提交、采样、再授权，当前链路仅用于低速逻辑验证。高速切换另行评审。
- TIMER1 分频 16 后分段唤醒，绝对时刻由已有时基复核。CMP0 当前取中断服务时刻，浮空相选路、比较极性、边沿到中断延迟、长间隔唤醒和真实换相延迟均需隔离验证。Mock 验证事件逻辑，未测真实寄存器行为。速度接口供独立周期调用，未实现整定后的闭环调速器。


## STATUS 分段候选 dma02

dma01 的首个 BASIC 窗口切回 TEXT 后，最后一次成功 STATUS 回应时为 IDLE，紧随的 RTSTATS 计数已冻结。诊断跨度 49758 ticks 含 ISR 抢占，具体子路径未被单独测量。STATUS 是优先验证的假设。

dma02 在收到 STATUS 时冻结状态和保护字段，后续每次非接收轮询最多编码、发送一行，继续交替服务 RX。主机用例在首行后修改采样计数，验证三行对应同一采集时刻。未调整采样、保护或调度限值。

[16 kHz 回归](status/host-16.log)、[10 kHz 回归](status/host-10.log)通过。Keil [16 kHz DMA](status/build-16.log)、[10 kHz DMA](status/build-10.log)、[16 kHz TRACE](status/build-trace16.log) 均零错误零警告。输出目录 ObjectsRT02BR2StatusPWM16KDMA。12 窗未复现超期，主动 STOP 通过。STATUS 高频 BUSY 和 BASIC 遥测缺帧仍在，完整截止余量待测。
