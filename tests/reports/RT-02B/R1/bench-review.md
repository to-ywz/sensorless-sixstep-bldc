# RT-02B-R1 停机实板验证

基线 2cb4a4d 加 R1 离线候选改动。COM8，电机隔离。顺序为 16 kHz DMA、16 kHz TRACE、10 kHz DMA、恢复 16 kHz DMA。每次烧录后逐地址对照 HEX 数据记录与 J-Link 回读，DMA 两档各 21384 字节，TRACE 22272 字节，均一致。各自 HEX SHA-256 在对应 build 日志末行。采集工具增加 FirstWindowOnly 以便在负载测试前检查状态。

| 工况 | T0 | 成功武装 / 迟到 | 及时接纳 | PWM / ADC 内测最大 ticks |
|---|---:|---:|---:|---:|
| 16 kHz DMA，从启动至自动停机 | 4 | 2 / 2 | 0 | 2635 / 2068 |
| 16 kHz TRACE，从启动至自动停机 | 4 | 2 / 2 | 0 | 3153 / 2280 |
| 10 kHz DMA，12 个窗口增量；耗时为启动后最大值 | 769778 | 769778 / 0 | 769778 | 1127 / 2134 |

16 kHz DMA 两次启动结果一致。配置和通道写入各 1 次，2 次 ADC IRQ，完成处理计数 2。最后一次完成属于 cycle 3，ADC 标志 1、idle=1；停机保存的 Runtime frame 前三字为 3、0、0x200，即 sector=0、raw_mask=2、valid_mask=0。标定版本 0。对照 service_adc，完成后的时效复核是最后这帧在原码存在时仍未进入 adc_received 的定位点；具体是 T0 标志、计数相位或 elapsed 门限触发，现有终态不区分。最后 SAMPLEWHY=4 记录的是 cycle 4 的恢复武装，已过中心 92 ticks。STOP reason=6 detail=4。首次建立窗口的使能后最小余量为 618 ticks，不能代表完成路径余量。

独立 TRACE 镜像的分段最大值为 PWM 至 staging 572 ticks，启动提交 457，ADC 前置核验 262，finish 1461，发布段无成功记录。固定配置和通道写入各 1 次。名义 48 MHz 时 finish 约 30.44 µs，中心触发至下一 T0 预算约 31.25 µs。该段包含读数、清标志、调试记录和 current_sample 帧处理，尚未拆分各项。计数起止受探针影响；各段最大值不可相加。5 µs 完整余量未通过，16 kHz 未进入负载矩阵。

10 kHz 在 TEXT/BASIC/OFF/QUERY 各 3 个窗口、合计 76.444 s，吞吐约 10069.9 samples/s。各窗口过期、迟到和时序异常增量均为 0。BASIC 原始数据捕获 55 帧，窗内帧序号缺 184。STOP 应答、载波和 MOE 回读及计数冻结经现有分析工具复核。停机 Watch 为 1272803 次完成、1 次完整配置、1 次通道写入。

最终板上为 16 kHz DMA，自动 STOP、carrier=0、MOE=0、无锁存故障，保留故障证据。T02 BLOCKED。建议下一轮由总控决定是否专项拆分 finish 的原码读出、时效核验及成帧开销。独立示波器完整 ISR 及带载验证均未执行。

## 原始证据

- [16 kHz DMA](board16/first.jsonl)，[恢复后复核](restore16/final.jsonl)，[正式版终态 RAM](restore16/watch.log)
- [16 kHz TRACE](trace16/first.jsonl)，[分段最大值与配置计数](trace16/watch.log)
- [10 kHz 首窗口](board10/first.jsonl)，[矩阵原始数据与 STOP](board10/matrix.jsonl)，[逐窗 CSV](board10/windows.csv)，[配置计数](board10/watch.log)
- 镜像 SHA-256：[16 kHz](build-16.log)、[TRACE](build-trace16.log)、[10 kHz](build-10.log)。各实板子目录含 jlink.log 和 readback.bin。
