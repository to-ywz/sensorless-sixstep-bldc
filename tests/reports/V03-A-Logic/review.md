# 16 kHz 逻辑隔离增量 · 24dff3ad 工作树

- 16 · `firmware\projects\keil\lks32mc071\ObjectsV03APWM16KDMA\MotorControl.hex` · SHA-256 `80FE49A63EF6B33BE148A5AC911132222FF6BC422365CB64BB6B149AA2DBB76B`
- Logic · `firmware\projects\keil\lks32mc071\ObjectsV03APWM16KDMALogic\MotorControl.hex` · SHA-256 `C01669BA89A8F88D39FEDAB5142C1BA8ECD646592E95A94E3A6D648FFBAF54F5`

Motor Control 以 tools/automation/build_t01_trace.ps1 -UV4 <UV4.exe> -NoTrace 重建，隔离版追加 -LogicOnly。上述镜像均未绑定板级记录，不能出波。绑定后须重新构建、复核哈希和另行审批。

- host16.log、host10.log 对应 tests/unit/run_lks560_tests.py 及 --pwm10k。16 kHz 的 test_logic_start.c 通过真实 TEXT 解析器、Runtime、Protection、模拟计时和外设验证 8 个场景。无标定完成 15 次换相并限时退出。STOP、FAIL、联锁或限时丢失、饱和、迟到、漏样在第 6 次换相后注入，均无重开。缺记录、资格错配及无新鲜样本拒绝。mux.log 对应 check_trial_mux.py，单独执行正式接管函数，每版 8 个寄存器 Mock 场景。未测引脚、门极、实际中断延时。
- 100‰ 仅为当前可预置下限。3001 ticks 四舍五入得 300 ticks，TH 为 −150/+150，中心触发距比较边沿各 3.125 µs（标称 48 MHz）。48 ticks 死区设置不证明实际导通窗口。开关延迟、模拟建立及 ADC 采集均需落入实测有效窗口，不能把禁能原码当作带电电流。接管复核 TMR0=0 和 ADC 触发源。1 ms 斜坡插值在临界区外，状态及帧代次一致才提交。
- 隔离版明确要求电流参数为 0，表示不提供安培值，不代表允许功率运行。无效标定位保持无效。正式版拒绝零电流限制、隔离记录和缺失标定。联锁由 Protection 周期复核，软件轮询不替代独立关断。

## 后续获批后的顺序

1. 先确认无母线、驱动与电机物理断开并核实无回灌。board_trial() 仍为空。需提供与实物一致、失效返回假的 interlock_ok（上述三项）及 cutoff_armed（独立截止已武装）读回，明确输入来源、有效电平及断线状态。缺少信号、证据编号、时限或占空比边界即停止。禁止常真替代。
2. 绑定专属记录并复审后，另批烧录与隔离上电。核对 STOP、MOE=0、六路默认态。TEXT 下按已批参数设置 LIMITS 1 <最大千分比> 0 <总毫秒>、ALIGNCFG、六参数 RAMP、IDLE、PWM <定位扇区> 100。确认原码、时序及门禁后显式 AUTOSTART。不得将测试数值用于实板。
3. DHO914 分组看 U/V、V/W、W/U 的上下桥臂，以相同边沿触发，核对接管、公共相保持、先退出后进入、不同载波相位换相、斜坡、STOP/FAIL 及到时退出。分组测量不能证明同一瞬态六路。异常重叠、错相、时序失效、故障后重开立即停止。只补本次变化，不重复 V01–V08。
