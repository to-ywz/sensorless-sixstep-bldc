# f985cd18 后运行整改 · 16 kHz

## 运行增量

- 正式固件、构建和回归仅 16 kHz。保留旧记录解析、独立历史实验和 SDK。VERSION 分别为 `V03-PWM16K-runr1-dma` 和 `V03-PWM16K-runr1-logic`。
- TIMER0 结构清零，SDK 默认初始化后显式禁能。相关 GPIO、MCPWM、CLU 结构也清零。TIMER1 仍由换相驱动直接配置。MOE 撤销失败时不冻结载波；已启动截止后必须确认 MOE、载波、引脚复用和关断电平安全才停 TIMER0。异常返回 I/O 错误，保留 EIF，由 Protection 锁存。
- ALIGNCFG 设定位保持，RAMP 设定位缓升、起止频率、加速与电压。新增 `TIMING open_hold_ms transfer_timeout_ms`，限 STOP/IDLE，毫秒值必须能转换为小于半回卷的 ticks。开环独立运行时从实际进入目标阶段开始保持，到期 STOP。启用 BEMF 时改用接管超时，丢沿仍可提前停机。零分别表示保持至试验上限、沿数推导超时。LIMITS 末项是软件总上限，接管不重置。AUTOSTART 校验最坏启动预算及显式尾段，超限拒绝。140 ms 仅为旧用例，150 ms 仅为隔离配置。
- 当前 TIMER0 以名义 48 MHz / 128、TH=65535、CMP0 向下取整，最大允许比较计数 65534，名义约 174.76 ms。该值未计时钟偏差与关断延迟。无软件续期。TIMER1 已用于换相，不重分配。需要更长时限时先核实可直达 FAIL 的更长独立硬件时基，未确认前拒绝超窗试验。
- 正式板级参数已接入，静态完整性与带电互锁实时检查分开。无实测标定、可靠互锁输入和已定幅值、时限时返回空。继承 M2/M3/M4/RT-02 的通道、禁能零点、隔离路由、停机采样及锁存证据，见[索引](../../../docs/project/VERIFIED.md)。外部 OC 注入不能证明实流覆盖。需要 U/V/W 零点与有符号增益、有效采样窗、真实快速故障源与互锁、过冲及能量预算。24 V、100–105‰、110–120‰、8–10 Hz、1.2 A 仅为待整定候选。

## 离线证据

[主机](host16.log) 45 个保护场景、10 个隔离启动场景通过。5 ms 目标保持用例 5 次换相，原斜坡 6 次，接管超时 2 ms 用例 96032 ticks，闭环仍受试验总截止约束。Mock 的长时间用例不代表物理计时能力。[双版接管和关断](trial_mux.log) 每版正常关断及 MOE、载波、引脚电平、复用、时钟五种失败注入均通过。[截止回读](run_cutoff.log)、[相邻换相](adjacent_io.log)、[工具](tool.log) 通过。复现使用 tests/unit 下 run_lks560_tests.py、check_trial_mux.py、check_run_cutoff.py、check_adjacent_io.py、test_t01_trace.py。

Keil Motor Control 使用 build_t01_trace.ps1 -NoTrace，隔离加 -LogicOnly。均 0 错误、0 警告。MotorControl.hex SHA-256 如下。

- [ObjectsV03RunR1PWM16KDMA](build16.log) `A2735CBAEDB8D1245D7E6B1094C028C7E630B27636FC34F28303E61992AB0C73`
- [ObjectsV03RunR1PWM16KDMALogic](buildLogic.log) `B425EE8C1C0A292297D360147B8C21F6129CFB1E22D2715DC8EB8B9917E583A9`

## 仅准备两项实板增量，须另批

操作者确认无母线且储能已释放、驱动隔离、电机断开和安全共地。核对隔离版哈希、VERSION、初态 MOE=0。禁止将逻辑镜像接入功率级。

1. DHO914 同一接线观察公共桥臂及退出、进入相，用已测 ramp 用例快速检查启动斜坡和相邻换相。保存波形、STATUS 及停止原因。
2. 复用接线单次观察独立截止，记录实际输出时长、FAIL0 EIF、锁存和输出撤销。每次重新启动须复位并复查。普通 140 ms 软件停止先于硬件，不能证明截止。需另行确认隔离见证条件，例如在批准的限时内使测试比较点先于软件退出，保留所有保护。若软件先停、未见 FAIL0 或输出未撤销，记未证实或失败，停止检查，不自动重试。
