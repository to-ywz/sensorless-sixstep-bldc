# RT-02A 逐周期停机实测

16 kHz 固定相，TCNT=0。镜像 SHA256 为 2C0C693628EC359E779800C7241D63780A0457B2C289BFB201B49D4345E98B8D。J-Link 150711155，SWD 400 kHz，逐地址核对 HEX 有效字节 6648 个全部一致。一次烧录、一次显式复位运行。运行中读回 g_rt02a_adc 两次，相隔约 500 ms，112 字节完全一致。

| 指标 | 读回 |
|---|---:|
| T0 / ADC IRQ / 接受样本 | 32768 / 32768 / 32768 |
| SysTick 观测跨度 | 98336766 ticks |
| PWM / ADC 函数内部最大 | 269 / 498 ticks |
| ADC 读 DAT0 前 CNT0 | +264 至 +269 |
| ADC 清标志后 CNT0 最大 | +361 |
| result / reason | 2 / 2 |
| stop_status / stop_confirmed | 0 / 1 |
| ADC TRIG、IE、CFG、IF 与尾部标志 | 0 |
| MCPWM FAIL012 / TCLK / EIF | 0x420 / 0x4 / 0 |
| hardware_qualified | 0 |

ADC 清标志后读点距下一 T0 名义约 1139 ticks（23.7 µs），还需执行后续代码及异常返回。现有读点和 ISR tick 统计不能作为完整 ISR 时序。逐周期固定相计数和停机读回通过。独立硬件边沿、完整 ISR 余量及带探针波形待测，隔周期对照尚未执行。板上保留本镜像并停机，T02 BLOCKED。

[解码](evidence.json) · [J-Link 日志](jlink.log) · [固件读回](readback.bin) · [冻结证据](evidence.bin) · [复读](evidence-again.bin)

