# RT-02A 离线审核

基线 53eae7b，16 kHz。正式 Motor Control 源码保持原样，独立候选由同一 Keil 工程生成，取代临时工程中的入口及 Runtime。当前板上仍为上一轮 B 镜像。T02 BLOCKED。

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

## 关键变更及验证

- [候选源](../../../firmware/tests/rt02a_adc_probe.c) 仅使用 T0 ISR 作为周期见证，ADC ISR 处理原码；拒绝相位过期、错槽、双报、漏报、计数间隔异常。运行 32768 个周期后自动关闭触发。Watch 读取 g_rt02a_adc，result=2 表示完成，其余终态按源码枚举解释。应核对 samples=expected、adc_irqs=samples 和 ADC 完成相位上界。ISR tick 最大值为函数内部测点，含保护冲突的独立硬件周期及触发边沿仍需外部证据。
- [构建脚本](../../../tools/automation/build_rt02a.ps1) 使用 -UV4 指定 UV4.exe，-Divider 1/2，产物分别在 ObjectsRT02ADiv1/2。两个版本均 0 错误、0 警告，RAM 1976 B，Flash 6284/6292 B。见 [镜像哈希](sha256.txt) 和两份 build 日志。
- [主机用例](../../unit/test_rt02a_adc_probe.c) 执行真实 ISR 源码。分别通过 32768 和 16384 个模拟样本，覆盖 24 位回卷、忙错误、重复、漏转换、STOP、FAIL、边界遗漏及终态禁止发布。GPIO、ADC 及触发时序由模型注入。见 [主机日志](host.log)。

## 待总控决定

批准停机烧录与观察后，先执行 TCNT=0，记录独立硬件触发及 ISR 时间，再决定执行 TCNT=1。可评估手册所述 GPIO AF9 的 ADC_TRIGGER 翻转信号，须先确认板上实际引脚和复用可用性，当前候选未改引脚。软件 T0 计数与 SysTick 间隔可检测明显遗漏，硬件事件合并及最坏中断延迟仍需独立证据。需要与 A/B 的 CPU 负载做同口径对照，候选无串口遥测。完整在途换相归属需后续另测。本阶段无硅片实测，未烧录、未上电、未提交或推送。

