# COMM-01 · 72f513fa 增量 / 离线

## 执行及依据

- SDK 随附 user_manual/13_MCPWM.md 的影子寄存器表列出 TH00…TH51、TMR0…3、TH0/1、CNT0/1。UPDATE=0x3F 只提交三对比较值。IO01/23 的 PS/NS、SCTRL、极性等按立即生效处理，不能证明与 TH 原子同步。软件强制需要软件死区，48 ticks 配置不能证明跨扇区互锁。FAIL 或 MOE=0 对应 CH_DEF 默认电平，未证明 FAIL 与 UPDATE 同拍的引脚细节。默认 FAIL1_EN=0、hardware_qualified=0，禁止据此推断保护已生效。
- 连续候选按 TIMER1 绝对截止或 T0 兜底接收一次请求，旧 ADC 完成仍归原扇区。T0 要求未挂起、空闲、无陈旧标志，全关并回读。全关中心一次仅计数，不发布有效帧，运行 Mock 仍检查原码限值。下一 T0 复查、提交 TH、核对后写 IO 并回读，仅回流相变化时写 CHN0，再核对采样窗口。任一检查失败停机。无 ADC 重启、忙等或新增全局屏蔽段。STOP 取消排队，FAIL 走原锁存，候选不写 MOE。默认目标继续旧路径。
- step.requested/off/committed/confirmed 分别记录请求、全关回读后、开始提交和回读后时刻。confirmed 只界定寄存器状态，无法测得实际桥臂边沿。理论全关约一载波，16/10 kHz 约 62.5/100 µs，请求至新映射约 1～2 周期另加响应偏差。MOTOR_STAGE_LATEST=-256 是计数检查，不能证明完整余量 ≥5 µs。
- Mock 以确认时刻选择悬空相，经过消隐且获得新样本才接受正确相位和方向的单次过零，连续合格后用半周期延时。CMP0 读 ISR 时间，SDK lks32mc07x_tim.h 提供 CAP_SRC_CMP0，现有配置没有启用硬件捕获。PWM/ADC/CMP/TIMER1 同优先级，正在执行的 ISR 会推迟软件时间戳和到期响应。TIMER1 与 PWM 不重复消费，超期一周期停机。未测最大抖动。
- 初始与斜坡分别保留 10 ms 下限。闭环暂取 5 ms（离线保守值），另检查四个载波周期和一对极 90 krpm 对应 5334 ticks 下限。定位、斜坡预算、接管边数预算、单次过零丢失独立检查。旧 start_timeout_ticks 始终用作有限试验硬上限，闭环不受斜坡预算限制。启动入口传空配置，BEMF 默认关闭。

## 证据和复现

- host16.log / host10.log 对应 python tests/unit/run_lks560_tests.py 和追加 --pwm10k。各含 45 个独立保护场景及 release/trace Runtime。12 步两圈，6 次换相需要改变回流相，12 个全关样本弃用。覆盖旧转换、STOP 前中后、FAIL 锁存、回卷、重复到期、过零过滤与丢失。连续接管 Mock 9 个合格沿，9600000 ticks 试验预算分别在 9601699 / 9604400 ticks 观察到停机。软件检查有载波粒度，不能代替独立硬限时。
- default16/10.log、isolated16/10.log 末行是 HEX SHA-256。tools/automation/build_t01_trace.ps1 -UV4 <UV4.exe> -NoTrace，隔离加 -Comm01，10 kHz 加 -Pwm10k。Motor Control 输出位于 firmware/projects/keil/lks32mc071/ObjectsCOMM01IsolatedPWM{16|10}KDMA/MotorControl.hex。主机替代寄存器访问，Keil 仅编译链接。

## 待另批的最小实板验证

1. 无母线、电机断开、驱动电源与输入物理隔离，核实无回灌和默认关断。先 16 kHz，10 kHz 对照。隔离镜像首个完成后每 10 ms 排一次映射，10% 比较值，12 步后 STOP，禁止 START/CLEAR。读 step、ADC debug、窗口统计、STOP 原因，核对两圈、6 次通道变化、12 次弃样、无迟到和错误归属。MOE 始终为零，不能测六路切换。
2. 仅在另批逻辑输出条件及专用镜像后，用同步六路逻辑采集配合 DHO914 分组复测三对引脚，按实际反相极性解码，覆盖六个边界。对齐请求、全关、导通、中心触发和完成，量最短无重叠时间、最大延迟与 ADC 剩余窗口。分别在提交前、中、后验证 STOP 和已核实的 FAIL 输入，任何重叠、重开、错相、超时或余量不足即停止。禁止用软件伪造资格。
3. 首转前仍需实际电流标定、独立快速过流及限时证据、硬件资格审核、有限能量参数与单独功率授权。未验证任何带载行为。
