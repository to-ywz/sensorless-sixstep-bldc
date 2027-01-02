# V0.3 正式运行增量 · fe50a573 后

仅离线。正式功率镜像无实测板级参数，`board_trial()` 返回空，拒绝输出。隔离镜像能驱动真实引脚，无带电限流，严禁接入功率级。T02 BLOCKED。

## 执行链与检查边界

- 板级安全 GPIO → motor_runtime_init → Protection_Init → LksProtection_Init。保留 CMP1→FAIL1，存在试验参数时预置 TIMER0 CH0→CLU0 锁存→FAIL0。启动前检查计数器静止，启动后检查使能及计数未越界，不再要求未启动的计数器已经运行。
- 操作者管理母线、驱动隔离和电机连接。去除证据编号及虚拟隔离输入。控制层校验状态、斜坡、时限、占空比和 sample_usable 的采样年龄及回流相。功率版还核对三相标定版本、零点、有符号比例、原码限值和板级真实互锁。隔离版只接纳当前扇区新鲜原码，电流有效掩码保持零。
- 显式 AUTOSTART → request_start → Protection_RequestRun → LksProtection_SetMoe → take_outputs。Protection 读取 board_trial_live。核对安全电平、极性配置、死区、触发、STOP 和故障，P1.4–9 切 AF3，读回后启动限时，再核对后置 MOE。异常退回安全电平，保留故障。运行中检查两路 FAIL。STOP 先撤 MOE，再停限时器。本配置启动限时后每次复位最多一次，不自动重开。
- 定位缓升与保持 → TIMER1 驱动相邻换相，共用桥臂保留，MCPWM 持续触发 ADC。CMP0 闭环默认关闭。硬件上限与软件运行时限独立。48 MHz / 128 × 150 ms = 56250，TH=65535。M2 短窗证据不覆盖该分频、实际钟差、双路并用及长窗锁存。寄存器读回也不能证明时钟在走或模拟链可靠。

## 24 V 离线试算，未下发

一对极，线间 3.23 Ω、360 µH，静止、理想零电压续流、无反电势，τ=L/R≈111.5 µs。T≈62.5 µs，稳态平均值≈24D/R，峰值≈(24/R)(1−exp(−DT/τ))/(1−exp(−T/τ))。100‰ 和 120‰ 分别约 0.74/0.94 A、0.89/1.13 A（平均/峰值）。模型不含换相残流、驱动延迟、饱和和母线偏差，不能作保护上界。[RL 模型](https://openstax.org/books/college-physics/pages/23-10-rl-circuits)

建议 S3 从 100‰ 经 10 ms 到 105‰，保持 10 ms；开环 110→120‰，上限 120‰，8→10 电 Hz 用 50 ms，48→60 次换相/s，单扇区 20.83→16.67 ms，同步 480→600 rpm。保留 10 ms 下限。软件总窗 140 ms，启动预算 20+3×20.83+50+1≈133.5 ms。硬件候选上限 150 ms。仅覆盖约一电周，未证明能定位或跟转。软件采样限值试算 1.2 A，较理想峰值约高 6%，待额定值、噪声、采样位置、器件 SOA、硬件关断延迟和过冲预算确认，不能直接放行。100‰ 下中心到边沿仅约 3.13 µs，须核实有效回流窗口。

## 下一次隔离增量检查，另行授权

1. 操作者先确认无母线、储能已释放、驱动与电机断开、探头共地安全。只测 MCU 侧。核对隔离 HEX 哈希、初始安全电平、STOP、MOE=0、无锁存。任何条件不明即停。
2. 使用现有 TEXT 接口，复用 test_logic_start.c 的 ramp 用例（隔离上限 200‰、电流字段 0，非功率参数）。LIMITS、ALIGNCFG、RAMP 后 IDLE、PWM 预置 S3，确认新鲜原码再单次 AUTOSTART。禁止自动重试。
3. DHO914 四通道每次两相上下管，分 UV、VW、WU，同一定位边沿对齐，分次单发，重新检查后复位。核对高侧高有效、低侧低有效、同臂无重叠、公共臂不中断、退出先于进入、实际周期和六次换相。保存波形及同期串口状态。分次波形不能证明六路同时关系。另核 STOP 后无重开，任何异常即停。
4. 软件按时退出不能证明硬件到期。另审无功率隔离的截止见证，记录比较事件、FAIL0 锁存、MOE 及输出撤销，检查 FAIL1 仍可抢占。不得在带电环境停用软件保护。

## 证据

[16 kHz](host16.log) 与 [10 kHz](host10.log) 主机回归各 45 个 Protection 场景，正式标定 Mock、启动与闭环回归通过。仅 16 kHz 的 9 个隔离场景通过，试算斜坡 6 次换相，原保持用例 9 次。[双版接管](mux.log)、[相邻换相](io.log)、[限时回读与拒绝重启](cutoff.log) 为模拟寄存器，未模拟物理波形。复现用 tests/unit 下 run_lks560_tests.py（对照加 --pwm10k）、check_trial_mux.py、check_adjacent_io.py、check_run_cutoff.py。

Keil Motor Control 均 0 错 0 警告。使用 tools/automation/build_t01_trace.ps1 -NoTrace，隔离加 -LogicOnly，对照加 -Pwm10k。目录相对 firmware/projects/keil/lks32mc071。

| 目录及日志 | MotorControl.hex SHA-256 |
|---|---|
| [ObjectsV03RunPWM16KDMA](build16.log) | `0A3CEC1A55CCEE4F0E50850C0BFE1985836B800DB768CD78E3600F01DD63056B` |
| [ObjectsV03RunPWM16KDMALogic](buildLogic.log) | `C97C90035A4438D094296730601265067BDEEAFF6A5F8098AA01035896805CC5` |
| [ObjectsV03RunPWM10KDMA](build10.log) | `CE2AB009EE99C65C7934268B34E5E587AC1EF7001B59FFA2659651B40D241815` |
