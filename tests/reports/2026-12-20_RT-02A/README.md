# RT-02A 离线审核

基线 53eae7b，16 kHz。正式 Motor Control 源码保持原样，独立候选由同一 Keil 工程生成，取代临时工程中的入口及 Runtime。当前板上为 RT-02A 逐周期候选，已确认停机。T02 BLOCKED。

## 实施结果与依据

| 问题 | 手册及 SDK 证据 | 候选与待测 |
|---|---|---|
| 周期硬件触发 | Linko LKS32MC07x UM v1.30 §12，MCPWM0_TMR0 相等产生 TADC[0]，ADC0_TRIG 位 0 选择该事件。单段采样完成后返回空闲。ADC_CFG.CSMP=0 时每次转换等待事件，CSMP=1 会在首次触发后自由运行 | 单段、DAT0、CSMP=0。第一次 T0 写 TRIG，之后成功路径无 TRIG 重写。芯片上的持续接收、触发至 SF1 延迟待测 |
| 标志与忙时行为 | §12.2.8 的 SF1_IF、HERR_IF、SERR_IF 分别为位 0、6、5，W1C。忙时同类硬件触发产生 HERR，手册未给可依赖的排队语义。SDK ADC_ClearIRQFlag 直接写 IF | 仅 SF1 且 FSM_RS 读回空闲才读 DAT0，随后 W1C。忙、错误、重复或漏样停止。未验证跨时钟域的清除可见性及中断重入行为 |
| 通道/增益 | 手册要求触发前选定通道，转换完成前保持。SDK ADC_CHN_GAIN_CFG 写 CHN 与 GAIN。FSM_RS 读忙、写 1 请求状态机复位 | 固定 ADC_CHANNEL_2、3.6 V，启动时配置一次。后续换相设计应撤 TRIG、停止接纳帧、等待有界空闲、清 IF/挂起、再提交新通道及不可变扇区归属。过渡中的旧帧应丢弃，不能按新扇区发布。候选无换相入口 |
| 硬件降采样 | ADC_CFG.TCNT [7:4] 位表给出 0 对应每次，1 对应每两次。仓库手册同章示例将 TCNT=4 表述为四次，编码表述不一致。TROVS 是跨触发平均，物理转换语义不同 | 两个镜像分别写 TCNT=0/1。隔周期的计数、首次相位以及撤销后的分频器复位均待测。两组分别要求 32768/16384 样本 |
| 安全撤销 | ADC0_TRIG=0 关闭新触发源，无法凭此认定在途取消。保留独立 FAIL 与 Protection | PWM/ADC 同级。STOP、FAIL/MOE 异常及保护失败冻结结果，撤 TRIG、IE，隔离在途数据。固定相原码仅供 Watch，禁止用于控制。资格保持 0。后续事件架构范围为 PWM→ADC，ADC ISR 处理电流和必要占空比，CMP 过零，Timer 换相，FAIL 独立保护 |

资料以 [Linko 英文手册 v1.30](https://www.lksmcu.com/static/upload/file/20230113/LKS32MC07x_User_Manual_EN_v1.30.pdf#page=155) 和仓库 SDK user_manual/11_ADC.md、13_MCPWM.md、Include/lks32mc07x_adc.h、Source/lks32mc07x_adc.c 互证。

## 现有瓶颈复核

[归档 C 快照](../2026-12-19_PWM16K/idle/C/trace.csv) 的 10 条异常中，入口至武装前 784 ticks，武装段 1031 ticks。按同一 PWM CNT 两段合计 1777 ticks，超过 1500 ticks。[B 反汇编](../2026-12-19_PWM16K/idle/B/timing.asm.txt) 中，0x3632 条件调用 recover，含 TRIG=0、空闲复核及有界清标志。0x201e 调 current_trigger，内复制 28 B 标定，0x2028 复制 36 B 触发结构，0x2066 每次调用 SDK 通道增益设置，0x207c 写 TRIG，0x365a 随后读 PWM 事件。lks_clock_now 在 0x34fa 取边界时基，0x366e 的年龄检查只在相位和边界检查通过后执行。TRIG 写入时刻、单项耗时和首次失败均未在历史快照测到。首次从 ADC 初始化的 needs_idle_init 读回决定是否 recover，原因 4 取消后下一次必走该分支。新候选消除了逐周期这批工作，未实测负载收益。

## 终态与离线复核

- ISR 先锁存结束原因，撤销 TRIG/IE。此后 PWM 和 ADC ISR 不再写采集证据。前台屏蔽两个 NVIC 源、关 T0 外设中断、请求 Protection 停机，限次排空 ADC，保存并清除尾部标志，再读取 ADC 和 MCPWM 停机寄存器。
- Watch 以 g_rt02a_adc.result 为唯一发布标志。result=2 且 stop_confirmed=1 才表示成功。reason 保存最早结束原因。停机读回失败、ADC 状态无法确认或保护停机返回 IO_ERROR 时发布 SHUTDOWN_FAILED。若原因为 COMPLETE，尾部 ADC 标志、STOP 或 FAIL 均取消成功。终态后可在前台空闲循环读取整块证据。
- 针对改动重跑两个主机模型，各模拟 32768 周期，分别得到 32768/16384 样本。覆盖终态发布顺序、停机后再次进入 ISR、尾部完成标志、ADC 持续忙、载波停机失败及尾部 FAIL。两个 Keil 镜像均 0 错误、0 警告，RAM 2024 B，Flash 6644/6660 B。[主机日志](host.log) · [镜像哈希](sha256.txt) · [构建 1](build-div1.log) · [构建 2](build-div2.log)

## 停机实板验证方案

1. 获授权后先验证 16 kHz、TCNT=0。固定 ADC_CHANNEL_2，电机断开、MOE=0，记录镜像哈希、TCNT/通道配置、起止外设寄存器及 Watch 终态。验收 32768 个完整周期、32768 个独立转换完成、零额外 ADC IRQ、零 HERR/SERR，停机确认有效。逐周期通过后，用 TCNT=1 对照。预期同样周期内 16384 个完成，并核对首样本和奇偶槽。
2. 独立触发证据优先使用手册 ADC_TRIGGER 的 GPIO AF9 翻转输出，先核对板级引脚、电气可达性和复用冲突。每个边沿计一次，不以完整方波周期计数。另用独立硬件载波参考对齐周期，或在已批准的外部测点不可用时将该项保留待测。逐周期核对每个触发边沿只对应一次完成，隔周期同时保存原始参考与 AF9，先确认 AF9 位于分频前还是分频后，再解释边沿数。记录启动和停止边界，独立时基覆盖完整运行窗口。禁止为了引出信号开启功率通道。
3. 另审仅用于计时的隔离镜像。在 MCPWM0_IRQHandler 与 ADC0_IRQHandler 各自的向量入口尽早置独立 GPIO，并在异常返回指令之前清除，示波器四路同步采集硬件周期参考、触发边沿及两个 ISR 标记。分别报告 T0→PWM 入口、触发→ADC 入口、两 ISR 的完整持续时间、ADC 退出→下一 T0 / 下一触发的最小余量。触发→ADC 入口含转换与 IRQ 等待，若没有独立 SF1 输出，只报告组合值。利用反汇编分列 GPIO 外指令、异常入栈/返回及尾链，核查总线等待和 GPIO 标记开销。无法实证的部分以范围或待测列出，不能用 C 函数内部最大时间充当完整 ISR。保留 Protection 正常 1 ms 检查，覆盖相位漂移，核对保护冲突及最小余量。
4. 无计时探针候选用 Watch 复核总量，计时镜像用外部捕获核对边沿、峰值与负载。分别记录两者哈希及探针扰动，不能将固定相停机的结果直接外推至正式 Runtime 或带载。可按同一 PWM/ADC ISR 覆盖范围计算 ISR 占用率，未采集的前台与保护开销独立列出。

提请总控确认独立触发与载波测点，并审批计时镜像与逐周期停机实测。T02 BLOCKED。

逐周期停机实测已归档，固定相计数和停机读回通过。ADC 排空后的最终保护复核已在后续隔离构建中修正，实板仍为旧镜像。完整 ISR 及独立触发测量待补。[实测报告](board-div1/README.md) · [收尾与 RT-02B 实施审批](implementation-review.md)
