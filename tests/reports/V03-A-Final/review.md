# V0.3-A 收尾 · e50691e7 后离线增量

## 关断复核及证据

正常撤 MOE 后复用回 GPIO。若 MOE 卡住，停机和接管回滚均先将 GPIO 锁存器预置为 HIN=0、LIN=1，屏障后核对 PDO。错误则不切换，保留硬件截止。正确时 P1.4 至 P1.9 依次撤销 UP、UN、VP、VN、WP、WN 的 AF 控制。每步只把一个输入替换为无效电平，未切换脚仍由 MCPWM 控制，不能排除它们的原有 PWM 边沿。SDK 的 OUT 关闭 PIE，运行链改 IO 同时保留 POE、PIE，接管前和截止撤销前核对方向、锁存及引脚。MOE、复用或电平回读失败不停止 TIMER0，不清 EIF，保留 Protection 锁存。软件模型不证明物理复用无毛刺。

[三版关断 Mock](mux.log) 覆盖逐脚无新增导通、预载错误、MOE 卡住及接管回滚。[逻辑回归](logic.log) 10 项通过。复现用 tests/unit/check_trial_mux.py 与 run_lks560_tests.py --logic-only。Keil 16 kHz Motor Control 均 0 错误 0 警告。tools/automation/build_t01_trace.ps1 -NoTrace，A1 加 -LogicOnly，A2 再加 -CutoffWitness。以下目录位于 firmware/projects/keil/lks32mc071，哈希为 MotorControl.hex 的 SHA-256。

- [A1](A1.log) ObjectsV03A2PWM16KDMALogic `7831C31DD888FC7CC41987D8210217FD8EDF0EF02015150E8B305513121A64D9`
- [A2](A2.log) ObjectsV03A2PWM16KDMALogicTrip50 `DE6FFD77880CBA4727C091446E1D3F52873D84A2F8171459B4F225F5CF78E5EC`
- [Formal](Formal.log) ObjectsV03A2PWM16KDMA `E3BC15FA745BDDFC79D604EC30A8225B59C859A08C0DC76848CA24FB7B529A34`

## 仅待批准后执行，不是实测记录

- 断电确认主母线断开且电容已放电，驱动输入与 MCU 物理断开，电机断开。只接 MCU 侧。DHO914 CH1=P1.5 UN，CH2=P1.6 VP，CH3=P1.8 WP，CH4=P1.4 UP。无丝印先核对连接器与通断，禁止猜测焊盘。地夹只接已确认可接保护地的同一逻辑 GND，不跨接 PGND 或相线。[RIGOL 安全说明](https://eu.rigol.com/eu/Images/DHO900_UserGuide_EN_tcm30-6003.pdf#page=17)
- 10× 探头与通道匹配、DC、1 V/div，20 ms/div，预触发 10%，单次 CH1 下降沿，阈值取实测逻辑摆幅中点。建议实际采样率 ≥10 MSa/s，记录 ≥180 ms，采后放大边沿。只用控制侧电源。每次核对 HEX、VERSION、STATUS，初态 MOE=0、无锁存、UN 高、三路高侧低。任何不符停止。
- COM8 TEXT，按 tests/unit/test_logic_start.c 的 ramp 场景逐条确认 LIMITS 1 200 0 140、ALIGNCFG 3 105 10、RAMP 8 10 50 110 120 10、TIMING 0 0、IDLE、PWM 3 100。确认 S3、原码新鲜、输出仍禁能再单次 AUTOSTART。仅限物理隔离，电流字段 0 不可用于功率运行。异常 STOP 并停止试验，不清故障、不自动重试。保存原始波形和启动前后 STATUS、STOPWHY。
- A1 `V03-PWM16K-a1-logic`。观察定位缓升、加速和约 140 ms 软件停机。S3→S4 应见 UN 持续低，VP 退出、WP 接入，随后 UP 参与循环。核对无额外整周期全关或重新启动迹象。四通道不能直接证明内部授权次数，结合 Mock 及状态判读。
- A2 `V03-PWM16K-a2-trip50`。A1 正常后另换镜像，同一接线和软件设置。仅将硬件比较提前至 18750 计数，名义 50 ms，落在 S4，早于 UN 正常退出和 140 ms 软件限时。量 CH1 首次下降到回高并核对高侧撤销、MOE=0、FAULT latched=1、首次 EIF 的 bit4 置位及无重启。记录钟差与持续时间。如 FAIL1 同时出现、软件先停或证据不全，不判通过。

## V0.3-B 准备

开环定位→保持→TIMER1 强拖→电压和频率渐增→保持。默认不开 BEMF。板级 power 需实测 U/V/W 零点、版本及有符号 μA/code，按 (原码−零点)×比例核对方向和有效回流窗口；真实快速故障源、关断覆盖与驱动互锁，电流、占空比、母线储能和独立时限边界。24 V、10%–12%、8–10 Hz、1.2 A 均未放行。后续另批后用 CP2100A 记录档位、比例和箭头方向，与 DHO914 相电流、逻辑边沿及串口扇区、原码、故障信息按首个输出沿对齐保存。未转、反向、失步或异常电流立即 STOP，核对撤销，禁止重试。开环不具备可靠自动失步识别，不能依赖操作者替代快速保护。
