# RT-02B 停机实测

候选工作树基于 79c302f。COM8 115200 8N1。先烧录 16 kHz 后烧录 10 kHz，结束时板上为 10 kHz 并已 STOP，电机隔离，T02 BLOCKED。

| 指标 | 16 kHz | 10 kHz |
|---|---:|---:|
| HEX 有效字节逐地址核验 | 21224 | 21216 |
| 统计范围 | 启动至自动 STOP | 12 个有效窗口，77.136 s |
| 处理 T0 | 202592 | 776591 |
| 窗口过期 | 0 | 0 |
| 迟到 / 成功建立采样窗口 | 202592 / 0 | 0 / 776591 |
| ADC IRQ / 接纳样本 | 0 / 0 | 停机累计 ADC IRQ 2984117，窗口接纳 776591 |
| 最大 PWM / ADC 内测 ticks | 1988 / 无 ADC IRQ | 2018 / 2129 |
| STOP | 调度超期，detail 52980 ticks | 软命令应答正常，载波/MOE 关闭，两次 PWM/ADC 计数一致 |

16 kHz 在 TEXT 起已持续原因 4，最近观测在中心后 167–169 ticks。BASIC 中转 STOP，中止矩阵。启动与失败重试仍通过 PWM ISR 内的 stream_prepare/stream_enable，prepare 内调用 current_trigger 和 ADC_CHN_GAIN_CFG。反汇编确认调用，未给各段独立耗时。数据指向持续触发尚未建立，不能用于判断 16 kHz 稳态 ADC ISR 时序。停机后只读核对无 FAIL 锁存，MOE=0。

10 kHz 的 TEXT、BASIC、OFF、QUERY 分别接纳 205683、199451、187632、183825 样本，约 10067.78 samples/s，与逐周期一致。BASIC 捕获 105 帧，窗内序号缺 149；STATS 起止全零。首次 STATUS 连续 BUSY 后在同镜像、同次上电补测五个未完成窗口，使用有界错相重试。保留两段原始日志，统计文件仅选取七个完整首段窗口及五个补测窗口。首个触发使能后测得余量 625 ticks，不能用作完整 ISR 余量。10 kHz 通过停机采样计数与 STOP，通信可用但有 BUSY 和遥测缺号。

当前没有四通道独立触发与完整 ISR 证据。ADC_TRIGGER0 已确认引脚与 STOP1 共用。5 µs 完整截止余量、真实带载换相/FAIL 竞态未验收。未实施额外固件修改。

[镜像哈希](sha256.txt) · [16 kHz 负载原始](board-16/idle.jsonl) · [16 kHz STOP 原因](board-16/stop-after-abort.jsonl) · [16 kHz 调用点](board-16/call-sites.txt) · [10 kHz 原始](board-10/idle.jsonl) · [10 kHz 补测与 STOP](board-10/idle-resume.jsonl) · [10 kHz 窗口统计](board-10/windows.csv)
