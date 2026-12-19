# RT-01R-PWM16K 离线审核 · 2026-12-19

V0.3 默认 16 kHz。离线通过，未放行实时性，未操作实板。以 review/v03-rt01r-dma01 的 17c61a5e 为代码基线，核对 origin/docs/v03-doc01-review01 的 c630239，未合并。该分支的 Runtime 和保护头变更属于注释。保留 main a60ca70 及工作区。补丁基于审核树，非 main 全量差异。

[代码补丁](PWM16K.patch) 含 12 个文件，已用基线独立索引执行 git apply --cached --check。未改变正式工程目标或 SDK。 [基线常量检索](constants.txt) 覆盖仓库中 C、头文件、汇编、脚本等源文件，另核对工作区与历史隔离配置。

## 参数归属

| 项目 | A 回退 | B/C 研发 |
|---|---:|---:|
| Motor Control 的 TH0 | 2400 | 1500 |
| T0 周期，含端点 | 4801 | 3001 |
| 48 MHz 名义周期 µs | 100.0208 | 62.5208 |
| T0 到中心触发 ticks | 2400 | 1500 |
| 允许处理的 CNT0 | −2400 至 −257 | −1500 至 −257 |
| 完成及触发关闭年龄严格小于 | 4800 | 3000 |
| 帧龄严格小于 | 9602 | 6002 |
| 1 ms 相位漂移 | 10 周期多 10 ticks | 16 周期多 16 ticks |

- lks_motor_pwm.h 默认 1500，MOTOR_PWM_10K 回退。lks_protection.c 正式 TH0 已引用半周期。宽度沿用完整周期乘千分比四舍五入，负端取负半宽，正端补奇数。100‰ 和 500‰ 分别由 480/2401 变为 300/1501 ticks。此为比较值，不推断实际门极脉宽。
- Runtime 采样资格、边界失效和诊断快照三处 9602 统一为两周期。保留一次周期归属上限、换相迟到一周期、中心比较 0、IDLE 每两周期一次采样。服务 PWM 边界、关闭 ADC、到期回收均沿用原序。lks_current_sample.c 静态转换超时 4800 ticks 和清标志等待不跟随载波。
- MOTOR_STAGE_LATEST −256 保留约 5.33 µs，死区 48 ticks、1 ms 保护与状态任务、启动/定位/换相绝对期限、UART 超时和保护滤波不缩放。CBC 初始化 3 个连续故障周期，周期语义不变，若逐周期触发其等效时长随载波缩短，未改变策略或声称实机已覆盖。M2_P1_DYNAMIC、M4_EXTERNAL_OC_BASELINE、motor_isolated 及各 bench 的 2400/4800 均保留。
- PWM、ADC 继续同级串行，UART RX 低优先级、CH3 TX DMA 不变。未新增全局屏蔽。Protection_Process 与 motor_state_task 后半段是相邻的独立屏蔽区，不能简单相加。ADC 在途会推迟 PWM，PWM 过长亦可推迟 ADC 完成。ISR 时长包含监测点之间的处理，不含完整向量入口和返回。

## 实时性证据与风险

[历史 10 kHz 探针](../2026-12-19_RT-01R/README.md) 的异常样本中保护打点 640 ticks，PWM 入口至武装后按 CNT0 差约 1568 ticks，超过 16 kHz 半周期 68 ticks，即使不计入口延迟亦有风险。不同读点不能机械累加。未将该数据外推为 B 或 C 的实测结果。正式路径实际余量未知，C 可能因探针开销恶化。

- 新增 RTWINDOW，前台按 IRQ 修订计数校验，失败回 BUSY。ticks 为累计核心时间，boundaries 为软件确认处理的 T0，expired 为 CNT0 超出处理窗口提前返回，独立于 timing_faults。armed 为通过时限校验并启用 ADC 中断的次数，late 为原因 4，received 为及时且有原码的帧，不含仅错误关窗。STATUS 的 sample_count 仍含到期收尾。原因 3 及其他异常继续查 SAMPLEWHY 和总增量。min 为自启动以来通过校验的最小负 CNT0 绝对值，0 表示无成功武装。该读点在写入硬件触发后、启用 ADC 中断前。
- RTSTATS 独立给出 PWM/ADC IRQ 次数和最高观测耗时。两条命令的窗口不完全对齐，按各自时间计算。硬件周期估计为 Δticks/period，与已服务边界之差受两端相位影响，不能当作精确丢失数。持续差值、异常 IRQ 比例或无成功原码均须审核。T0 标志合并时无独立硬件计数。串口时间估算的是服务频率。实际载波需在 MOE=0 下用已有可观测同步信号和独立时间基准复核。若无引出，记录为未测，不解除门禁。
- BASIC 第 16 通道序号仅统计窗口内部缺号，首尾损失不可见。零帧不能按零丢帧通过。ARMTRACE 只在拒绝时发布，快照可能重复或落在窗口外，按 serial 去重并核对事件时间。TRP/TRS 为当前捕获的内部区间，无法给出全局最长屏蔽上界。无异常时无快照不得填零。

## 离线与后续矩阵

| 组 | 构建开关 | 采集 Version | RAM / Flash B | 日志 |
|---|---|---|---|---|
| A | -NoTrace -Pwm10k | PWM10K-dma01 | 2944 / 21180 | [A](PWM10KDMA.log) |
| B | -NoTrace | PWM16K-dma01 | 2944 / 21180 | [B](PWM16KDMA.log) |
| C | 无附加开关 | PWM16K-trace01 | 3280 / 21892 | [C](PWM16KTrace.log) |

使用 tools/automation/build_t01_trace.ps1 -UV4 指定 UV4.exe。输出目录在 Keil 工程下，依次 ObjectsPWM10KDMA、ObjectsPWM16KDMA、ObjectsPWM16KTrace，均 0 错误 0 警告。[镜像哈希](sha256.txt)。A 含新计数，并非旧版相同二进制，原始回退镜像保留。

[10 kHz](host10.log) 和 [16 kHz](host16.log) 分别运行 tests/unit/run_lks560_tests.py --pwm10k 和默认全套，含 45 项保护、CBC、STOP、FAULT、MOE、采样归属、过期、回卷、启动换相、串口及门禁。Runtime 双频测试覆盖全部 401 个允许占空比的宽度计算、两周期帧龄边界、过期及武装迟到。主机 Mock 不模拟硅片执行时间。[分析测试](analysis.log) 含三组模拟窗口及周期冲突拒绝。仅采集脚本语法检查，无串口实测。

后续须分别获得烧录、上电及停机验证授权。每组同样冷启动，电机断开，IDLE、MOE=0，无故障。调用 tools/automation/capture_t01.ps1 -Port COM8 -Version 对应版本 -Output 全新 JSONL。每组 TEXT、BASIC 20 Hz、OFF、QUERY 各三轮，第二轮逆序，每窗约 4.55 s，QUERY 每 0.5 s 查询一次共 8 次。用 python -B tools/automation/analyze_pwm.py 原始文件输出 CSV，检查原始 STATS 及 BUSY。C 单列，analyze_t01.py 按 VERSION 识别周期，裸日志需指定 --period 3001。停止原因用 STOPWHY 观测，主动 STOP 会改变状态，不在窗口中触发。若需实测 STOP 应在获准后另设末尾步骤，禁止自动恢复。

总控需决定正式版最小可接受余量、实际频率外部测点和是否批准后续矩阵。未得到可解释的正余量与周期完整性证据前，不能仅凭 timing_faults=0 放行。若超期则保留 A，报告阻塞，不降低保护频率或放宽判据。T02 禁止输出。
