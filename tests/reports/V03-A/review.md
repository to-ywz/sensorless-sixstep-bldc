# V0.3-A 离线记录

正式 Motor Control 和 LogicOnly 共用 TIMER1、PWM、ADC 与 Protection。build_t01_trace.ps1 使用 -NoTrace，隔离加 -LogicOnly，对照加 -Pwm10k。build16/Logic/10.log 末行为 HEX 哈希。host16/10.log 为 Runtime、保护、UART 等主机回归。无实板数据。

- 仅 STOP 可载入递增版本的实测 CurrentCalibration，三个有符号 µA/code 含方向，零点为有符号 ADC 码。重载使旧帧和限值失效。未使用理论增益放行。board_trial() 当前无记录，两版均拒绝输出。后续需将审核后的板号对应记录、最大电流/占空比/总时间与实际联锁、独立限时读回绑定并重建。逻辑版仅接受隔离记录且禁止 BEMF 接管，正式版拒绝隔离记录。配置宏本身不授权。
- 经批准后在 STOP 依次设 LIMITS、ALIGNCFG、RAMP，IDLE 后以定位扇区及 100‰ 预置，核对采样后才允许 AUTOSTART。RAMP initial_hz target_hz ramp_ms initial_permille target_permille rise_ms。后 3 项省略沿用固定占空比。扩展模式从既有最小 100‰ 缓升至定位值，保持后在首扇区过渡到启动值，按同一斜坡时基增加电频率与占空比。1 ms 前台计算，T0 提交，频率在换相事件更新。10 ms 最小扇区间隔下整数最高 16 Hz，一对极同步约 960 rpm。Mock 数值不是实机参数。三参数模式不代表已批准首转配置。
- 继承 V03-M3-ALIGN.md、24 V 禁能采样每相 32 点（U 5–7、V/W 5–6 码）、V02 计划中的分相隔离、外部 OC、STOP 和锁存证据，RT-02 持续采样与相邻换相记录。U 的 CMP1 和 V/W 的 CMP0 是分配置证据，不能合并为当前三相覆盖。外部 OC→CMP1→FAIL1 可作为关断输入，不能凭注入证明实际电流检测。R69 的 CE2 旁路和 C7 延迟待核。首次带电仍须有实际快速检测源覆盖、独立截止和人工复位，未放行 CBC。
- 后续另批隔离验证。确认无母线、驱动与电机断开，核对安全默认高低电平和回灌。DHO914 以同一换相边沿为触发，分组观测 U/V、V/W、W/U 各两对，按 HIN 高有效、LIN 低有效解码。核对 6 个相邻切换的公共相、先退出后接入、互锁、定位斜坡、实际换相间隔、STOP 与 FAIL 后不重开。分次采集不能证明六路同一次瞬态。任何重叠、超期、误归属或重开均停止。未授权上电及烧录。
