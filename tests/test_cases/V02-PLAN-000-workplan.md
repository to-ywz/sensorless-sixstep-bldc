# V0.2 — 采样可信性与硬件过流关断：阶段执行计划

## M4 执行记录（2026-11-28）

**2026-11-30 隔离台架专项收尾。** UP 单次恢复、隔拍限流、连续三拍升级、持续 OC 关断、CLEAR 拒绝和显式重启均已取得本阶段功能证据。独立严重级、六扇区真实电流覆盖、60 A 动作精度与功率级动态验证仍待后续，V0.2 功率级保持未放行。

本地 main 和本地 origin/main 跟踪引用均以 `426f1784ccdb7a6e582be2186e58b329cc8f88d3` 为基线。保留本地 main.c、M3 bench、Keil 配置和原构建产物的未提交改动。DEBUG-01 结束专项开发，运行遥测和串口性能留在 backlog。M4 使用无 UART 编译配置，实板观察采用 Keil Watch 和示波器。M2、M3 保持既定验收结论。

### M4-01 六扇区快速保护

依据[换相表](../../firmware/motor/commutation/sixstep_table.c)、[高侧 PWM/低侧常开实现](../../firmware/platform/lks32mc071/bench_sixstep_output.c)、[采样映射](../../hardware/boards/lks32mc071/sampling.md)。下表为理想稳态正向电流推导，换相重叠、回生及实际板上死区另行确认。高侧 PWM 关断而回流相低侧仍开通时，正常续流可经过源相低侧体二极管及回流相低侧，源相 shunt 的电流极性与其作为回流相时相反。

| 扇区 | PWM 源相 → 常开低侧回流相 | 浮空相 | 固定 U/OPA2 的可见范围 |
|---|---|---|---|
| 0 | U → V | W | 主导通期间 U 低侧无负载电流。关断续流时 U 低侧可能见反极性电流 |
| 1 | U → W | V | 同扇区 0，回流低侧换成 W |
| 2 | V → W | U | PWM 导通和正常续流均无 U 负载电流 |
| 3 | V → U | W | U 位于主导通和正常续流回路，窗口受边沿、换相及模拟链限制 |
| 4 | W → U | V | 同扇区 3，PWM 源相换成 W |
| 5 | W → V | U | PWM 导通和正常续流均无 U 负载电流 |

固定 CMP1/OPA2 明确缺扇区 2、5。扇区 0、1 的反极性续流不能保障主导通脉冲内截断，且需核查 OPA 共模、输出摆幅和单阈值极性。CMP1 内部仅可选 OPA2/OPA3 或外部输入。切换内部 MUX 无法访问 OPA0/OPA1，CMP0 留给 BEMF。M3 采样窗口及 ADC 重构用于旁证和诊断。

R69 经 OPA3 的差分 RC 估算为 2 ms／约 80 Hz，CE2 和 C25～C27 的局部回路还能旁路 R69。仅改 C7 不能解决回流覆盖。OC/P2.1 已有 M2 逻辑注入证据。图纸显示该网经 R24 接 PGND，R25 接 PGND/GND，另有 C9，因此仍需确认实装负载、电平、共模及信号归属。现有证据未显示有独立全相快速电流源接入 OC。

**总控决策项**。推荐保留 CMP0 BEMF、CMP1→FAIL1 路由，在现有 R15/R16/R17 上增加经共模和极性核定的高速检测及硬件合并，输出经电平/极性匹配送 OC/CMP1。验证源相/回流相交接、续流及反向电流。需要双极保护时使用窗口检测。严重级若要求独立异步动作，增加高阈值比较和独立锁存关断，或硬件锁住同一输出直至显式复位。三相 shunt 仍无法覆盖绕开低侧的故障路径。若这些路径也属于保护范围，再评估相线传感或驱动器独立过流关断。等待总控确认硬件路线后再深化接线和器件选型。

5 mΩ 在 60 A 产生名义 300 mV 分流压降。线性前端的比较阈值为实测零点加有符号增益乘该压降。核查实际 shunt 容差、脉冲额定和温漂、Kelvin 取样、增益/偏置、噪声裕量、OPA 共模/摆幅与饱和恢复、CMP 阈值分辨率及误差。仅计算 300 mV 不能确定 DAC 码或 60 A 动作精度。二级幅值阈值及连续异常周期数均待硬件和热/电气限值确定。

### M4-02 / M4-03 CBC 与锁存

复用 M2 的 CMP1 RAW→FAIL1 硬件截断及六路默认态证据。CNT0 在 FAIL 后继续计数。手册指向更新事件触发 TR0_AEC，同时清 FAIL0/1 EIF 并置 MOE。T0 是完整载波回卷，T1 是零点。手动 UPDATE、持续 FAIL 和更新同拍的优先级尚待测。建议首选 AEC 关闭，通过独占的受控恢复接口，在有确定输出安全区间的 T0 边界完成读回和恢复。错过边界、检测仍有效、换相未完成、STOP 或锁存时不得重新授权输出。若无法保证写入时序或独立锁存优先级，应维持关断。将 AEC 作为隔离试验候选时，必须证明二级还有独立硬件门控，且任何更新均无法覆盖它。

首轮方案使用 CMP 不开窗/不消隐建立对照。零分频仍约需 16 个滤波时钟，48 MHz 名义值约 0.333 μs，另有模拟和同步延迟。验证 RAW 在关闭窗口时的实际状态和窗口重开后的行为，再按波形决定最小消隐和滤波。用最短有效 PWM 导通脉冲校核盲区，严重源应保留独立关断能力。M3 的 ADC 采样资格不能直接复用成 CMP 开窗配置。

便携状态机见 [CBC 接口](../../firmware/application/protection/cbc_policy.h)。一级由硬件立即截断，状态机只在平台确认的后续安全边界评估恢复。持续有效的源或连续触发达到配置上限时升级。严重故障、观测无效或恢复不确定进入二级锁存。STOP 保持既有锁存。CLEAR 需输出关闭并复核硬件故障已清，只回待机，随后显式 RUN。平台应将严重事件和 STOP 放在边界恢复之前，使用单一输出权限所有者，捕获 EIF 后只 W1C 对应位并复核 RAW、EIF、MOE 和边界时限。待确认覆盖及恢复竞争前，便携逻辑未接入实际 PWM 运行入口，常规平台 RUN/CLEAR 门禁继续保持。

### M4-04 验证与放行

- 全量 GCC Mock 退出 0。原 `config_valid` 失败来自源码守卫把 `M2_P1_DYNAMIC` 实验分支也当成默认配置检查。现在仍执行默认分支的资格位、MOE、CLEAR、FAIL 和 bench 断言。45 个保护管理器用例、CBC 新用例及现有电流采样/输出/诊断回归通过。
- 按原 Keil 主 Target 源文件列表编译和链接，离线运行 Arm Compiler 6，使用现有 RTE、CMSIS 6.1.0 和 Linko LKS07x 1.2.0。为此次构建定义 `BENCH_TEST_CURRENT_SAMPLE`，省略 UART 宏。42 个编译/汇编单元，0 错误，SDK 仍报告 flash 头文件路径大小写警告。AXF Code 7108 B、RO 244 B、RW 4 B、ZI 1884 B。策略编入对象文件，由于尚无运行入口引用，未保留在 AXF。仅临时输出对象、MAP 和 AXF，未复制工程或覆盖原构建产物。AXF SHA-256 `964e0b9448c5bbb89307235610e52a4633fb662432450ab6eec938469a8b22f4`。
- 首轮隔离台架待单独授权。断电确认控制板与功率板的六路 HIN/LIN 物理隔离，主母线断开并确认储能释放，驱动无供电，电机断开。随后仅给控制板供电，先通过物理 STOP 验证默认输出停稳、解除 STOP 无自行启动。示波器同步留存注入源、PWM 边界和被测 pad 波形，Keil Watch 记录 RAW、EIF、MOE、CNT0、锁存和重试次数。使用合法输入幅度，遍历周期中段及 T0 前后短/长脉冲、持续输入、多周期重复触发、换相 UPDATE、严重级与 STOP 抢占恢复、CLEAR 后显式 RUN。六路分别覆盖。记录同周期无复通、恢复位置、关断延迟和最短可检脉冲。
- 下一阶段阻塞为全扇区快速硬件输入路线的总控决策，以及独立的隔离台架授权和 T0 恢复/锁存优先级证据。真实 60 A 阈值精度、功率级动态保护及带载属于后续分别授权和实测的证据，逻辑注入只覆盖 MCU 关断与恢复链。

### 隔离外部 OC 注入基线

原工程的 CMP/FAIL 台架新增实验配置，编译宏为 `BENCH_TEST_CMP_FAIL`、`M2_P1_DYNAMIC` 和 `M4_EXTERNAL_OC_BASELINE`，关闭 UART。复用 M2 一次只映射一个 PWM pad 的路径。M4 入口只接受外部 OC 刺激，不启动板内刺激脚，也不开放自动恢复。P2.12 物理 STOP、Watch 主动停止、超时或配置异常均终止本轮。STOP 释放不触发重新运行。Watch 使用 `g_m4_pad` 选择 pad，`g_m4_command` 写 1 开始、写 2 停止，观察 `g_m4_state`、`g_m4_physical_stop`、`g_m4_live`、`g_m4_first_trip` 和 `g_m4_after_stop`。每次复位仅运行一次。2026-11-29 台架迭代将未触发运行窗口由约 100 ms 延长至约 5 s。超时进入 M4_TIMED_OUT，物理 STOP 或 Watch 中止进入 M4_ABORTED，FAIL1 触发后的约 2 ms 观察窗口保持。无 UART Keil 离线重建通过，42 个编译/汇编单元，Code 4896 B。测试需由示波器捕获注入和 pad 波形，Watch 快照不能证明最短脉宽或事件先后。

第一轮先做物理 STOP，随后用 PWM 边沿触发外部信号源，在单个导通脉冲内送入并撤掉 OC 刺激，逐 pad 留存截断及保持波形。首个版本保留锁存作为对照；后续 CBC 版本按单次、隔拍、连续触发三组波形验收成功恢复的周期及锁存优先级。逻辑注入不需要 10 A 或 60 A 电流源。

全量 GCC Mock 退出 0。该无 UART 实验配置用原工程主 Target 的 42 个编译/汇编单元完成 Keil Arm Compiler 6 编译及链接，0 错误、0 警告（沿用工程的 SDK 路径大小写警告设置）。AXF Code 4900 B、RO 224 B、RW 4 B、ZI 2028 B。仅临时输出对象和链接产物。

#### 2026-11-29 隔离台架用户波形

用户上传 5 张示波器照片。图 1–2 为 STOP，图 3–4 为 OC，图 5 为 PWM 基线。按通道波形判读，CH2 为 PWM、CH3 为低有效 STOP、CH1 为 OC。

- 图 5 的 CH2 正常周期读数 99.287 µs，频率 10.071 kHz，高电平约 25 µs。图 4 触发附近的自动频率读数不作为正常 PWM 周期。
- 图 1–2 支持 STOP 功能通过。图 2 中 PWM 已经运行，STOP 拉低后后续脉冲消失。图 1 放开 STOP 后可见窗口内没有重新启动。图 2 光标未对齐 STOP 和 PWM 边沿，屏显 ΔX 不作为 STOP 延迟。
- 图 4 支持该 PWM pad 的 OC 单次截断。STOP 保持高，OC 上升时 PWM 正处于高电平，最后一个 PWM 脉冲比基线短。图 4 表明 OC 撤销后在截图可见的短窗口仍为低，未覆盖撤销后的完整 PWM 周期。图 3 是长时基总览。两张图不能给出正式关断延迟或最短可检脉宽。该轮未提供首次触发和停机后寄存器快照，FAIL1 置位、MOE 清零和保持按待补证据记录。
- 本轮为隔离锁存对照。下一张证据建议用 OC 上升沿单次触发，同时留出至少 3 个正常周期的触发后区间，保存 g_m4_first_trip 和 g_m4_after_stop。后续 CBC 版本在同样条件下验证同周期无复通与下一安全拍恢复。

补充波形与 Watch：首次触发 RAW=1、EIF=0x20、MOE=0、TCLK=0x44，CNT0 仍运行。软件 STOP 后 RAW=0、EIF=0x20、MOE=0、TCLK=0x04，CNT0 已停。均为 FAIL012=0x420、SDCFG=0、config_valid=1、hardware_qualified=0。补充波形为 CH1/OC 下降沿视图、500 µs/格，CH3/STOP 全程高，OC 下降后 CH2 保持低约 1.5 ms。OC 高电平约 2 ms，与软件 STOP 的约 2 ms 观察窗口接近，本图不能单独量化 OC 撤除后、软件 STOP 前的保持时间。结合前次短脉冲截断证据，确认本次单 pad 的锁存对照功能，下一阶段为独立 CBC 恢复验证。

隔离台架单次启动增加 P2.11（核心板 P1-26）低有效物理 START，带内部上拉和约 20 ms 消抖，必须先观察到稳定释放。START 与 Watch 启动共用许可检查，物理 STOP 优先。终止后仍需复位才能开始下一轮。暂用外部 OC 锁存对照模式，后续同步 OC 注入与 CBC 恢复单独验证。

用户确认物理 START 台架运行稳定。隔离锁存对照新增同步单脉冲选择：断电仅接 P0.0 到 OC、断开外部驱动源，g_m4_pad=0、g_m4_sync_enable=1 后按 START。每轮取样 CNT0，相位进入 UP 导通段时送约 10 µs 单脉冲，记录 g_m4_sync_phase 和 g_m4_sync_width_ticks，由示波器确认实际时序。默认 g_m4_sync_enable=0 仍接受外部注入。无 UART Keil 42 单元完成编译及链接；同步时序尚无实板证据，尚未开放 CBC 重开。

同步注入首测：用户按 START 后，CH1/OC 在 CH2/UP 为高时上升，UP 随即拉低。Watch 为 M4_ENDED、pad=0、physical_stop=0、sync_enable=1。10 µs/格截图估读 OC 高约 30 µs，屏显 37.4 µs 光标未对齐 OC 边沿。改为在有界 SysTick 循环内直接撤销 OC，循环内检查 STOP 并可终止本轮。42 单元无 UART Keil 编译和链接通过。用户复测新版 OC 高电平为 12.4 µs（名义设定 10 µs）。该读数作为下一轮 CBC 注入的实际脉宽记录。本次仅报告脉宽，OC 与 UP 相对相位沿用前轮证据并在 CBC 同屏复核。锁存行为保持，CBC 复通未启用。

隔离 CBC 单次恢复实验已离线集成。默认仍为锁存对照，选择 g_m4_pad=0、g_m4_sync_enable=1、g_m4_cbc_enable=1 才启用。记录首次 FAIL 后清旧 T0 标记，等待后续 T0，在 UP 下一活动段前的限定 CNT0 区间，要求 OC 已撤除且 STOP 未断言，单次 W1C FAIL1 并复核后尝试置 MOE，AEC 保持关闭。重触发或复核失败即结束，成功恢复后约 2 ms 主动结束。用 CH1 OC 上升沿单次触发，CH2 UP，50 µs/格，比较恢复首个 UP 上升沿与故障前约 100 µs 周期。观察 g_m4_cbc_result 和最终 M4_RETRY_DONE。无 UART Keil 42 单元编译、链接通过，Code 5748 B。该模式仅供隔离 UP 单次恢复实测。连续逐拍限流、严重级独立门控和实板恢复竞争保持待验证。

UP 单次 CBC 隔离实板功能通过。用户波形 CH1=OC、CH2=UP，50 µs/格，CH1 下降沿触发。正常周期 99.283 µs，正常高脉冲约 25 µs，触发拍提前截短至约 6–7 µs，OC 回落后同拍未复通，下一 UP 上升沿距被截短拍的原上升沿约 99 µs。Watch 为 M4_RETRY_DONE、PROTECTION_OK、physical_stop=0；首次故障 EIF=0x20、MOE=0、TCLK=0x44、RAW=0（采样时注入已释放）；结束 EIF=0、MOE=0、TCLK=0x04。SDCFG=0。仅覆盖这个 pad 的这次同步短脉冲和受控恢复，连续逐波、持续超限及二级锁存优先级仍待验证。

隔拍及连续三拍隔离 UP 实验离线集成。沿用 P0.0→OC、pad=0、sync_enable=1；cbc_enable=2 计划隔一拍注入三次、允许三次恢复，期望 M4_RETRY_DONE。cbc_enable=3 计划连续三拍注入，前两次恢复，第三次保持 FAIL1 并终止进入 M4_SEQUENCE_LATCHED，不接受 START 复通。Watch 保存 pulse_count、trip_count、retry_count 和 after_stop；示波器用 CH1 OC 上升沿单次触发，CH2 UP，100 µs/格，以健康拍和脉冲间距直接判定。若错过计划相位或前次硬件动作异常则中止。三拍为台架参数，严重级独立硬件通路和产品门限待确认。Arm Compiler 6 无 UART 42 单元编译/链接通过，Code 5980 B。

多拍首测两种模式均为 pulse/trip/retry=1/1/1、M4_ABORTED，STOP=0、CBC 恢复结果 OK。首拍恢复成功，后续注入未发出。修订为在恢复后直接轮询 CNT0，模式 2 清旧 T0 并等待一次新回卷，模式 3 在本次恢复的载波内执行下一注入，移除依赖 SysTick 名义间距的窄重合条件。记录 g_m4_sync_missed 与 g_m4_sync_missed_phase。修正版 42 单元离线编译链接通过（Code 6056 B），待实板复测。

修正版多拍复测。模式 2 Watch 为 M4_RETRY_DONE、PROTECTION_OK、pulse/trip/retry=3/3/3，物理 STOP=0。所给 50 µs/格波形只显示一次注入和下一健康拍，隔拍全序列波形待补。模式 3 Watch 为 M4_SEQUENCE_LATCHED、pulse/trip/retry=3/3/2、物理 STOP=0。100 µs/格波形显示 OC 连续三次约隔 100 µs，三个 UP 脉冲均提前截断，第三次后可见多个周期内无 UP 脉冲。模式 3 连续三拍升级锁存功能通过本次隔离 UP 台架，独立严重级、长持续异常和生产解锁路径仍待验证。

模式 2 隔拍 CBC 全景补证通过。CH1=OC、CH2=UP、100 µs/格。图内三次 OC 注入相隔各约 200 µs，对应 UP 高脉冲均被截短，两次注入之间有一完整健康拍，第三次注入后可见正常 UP 恢复。CH2 正常周期读数 99.249 µs。结合前次 M4_RETRY_DONE 和 pulse/trip/retry=3/3/3，隔离 UP 的单次、隔拍和连续三拍升级均有实板功能证据。全六扇区实际电流、独立严重级关断、显式清除和功率级仍待验证。

隔离 UP 显式 CLEAR 及重启实验离线实现。模式 3 到 M4_SEQUENCE_LATCHED 后保持原现场，不复位，先按 START 确认维持锁存。OC 释放、STOP 松开后在 Watch 写 g_m4_command=3，复用保护管理器和平台的故障清除，期望 M4_CLEARED、g_m4_clear_result=PROTECTION_OK、g_m4_after_clear 的 RAW=0、EIF bit5=0、MOE=0、CNT0 已停。若按住 START 发 CLEAR，仍须松开后重新按下才允许再次启动。独立启动后进入 M4_RESTARTED，约 5 s 正常 UP 无自动注入，STOP 可提前终止。原首次/末次故障快照与三拍计数保留。无 UART Keil Arm Compiler 6 离线编译链接完成 42 单元，Code 6520 B。此步骤为软件升级锁存清除的隔离验证，严重级独立硬件关断和六扇区覆盖仍待硬件路线。

CLEAR 首轮未进入锁存：模式 3 在注入/故障/恢复 2/2/2 后，第三拍相位 -103 超过实验截止 -120，进入 M4_ABORTED；写 CLEAR 正确返回 PROTECTION_INVALID。将台架 OC 注入最晚相位调整到 -40，仍在 UP 高电平段，保留仅允许 M4_SEQUENCE_LATCHED 执行 CLEAR 的门禁。42 单元离线构建通过，待复测。

显式 CLEAR 复测：模式 3 的 pulse/trip/retry=3/3/2，sync_missed=0，Watch 显示 M4_CLEARED 和 g_m4_clear_result=PROTECTION_OK；用户确认随后按物理 START 可重新输出 PWM。已获得清除和显式重启的隔离 UP 功能证据。CLEAR 后、再次 START 前的 UP 保持低状态及 g_m4_after_clear 寄存器快照未随本次截图提供，单列为待补证据。

持续 OC 隔离实验离线完成：pad=0、sync_enable=1、cbc_enable=4。按 START 后自动起一次连续 OC，首次 FAIL 后保持约 2 ms（约 20 拍），持续检查 RAW=1、EIF bit5=1、MOE=0，结束时先 STOP/锁存再释放 OC。无触发在约 200 µs 内中止，物理 STOP 优先。期望 M4_SEQUENCE_LATCHED、注入/故障/恢复=1/1/0，撤除后按 START 仍无 UP，显式 CLEAR 再独立 START 才恢复。用 CH1 OC 上升沿触发、CH2 UP、500 µs/格，将触发放在靠左位置以覆盖 OC 回落。无 UART Keil 42 单元编译链接通过，Code 6636 B。2 ms 为台架时间，独立硬件严重关断仍待验证。

模式 4 持续 OC 隔离 UP 实测功能通过。CH1 为 OC、CH2 为 UP，CH2 上升沿触发，500 µs/格。OC 约在 2.390 ms 上升、4.535 ms 下降，光标差约 2.145 ms。UP 在 OC 前正常输出，OC 有效期间及撤销后可见窗口内均无复通。前轮 Watch 为 M4_SEQUENCE_LATCHED，注入/故障/恢复=1/1/0，作为同配置独立证据。该结果仅覆盖持续模拟 OC 的单 pad 隔离试验，独立严重过流硬件和全扇区真实覆盖仍待验证。

按总控决定，本轮推进 OC 有效时拒绝 CLEAR，STOP 与恢复竞争测试暂不安排，独立严重级另行推进。新增隔离 UP 模式 5：pad=0、sync_enable=1、cbc_enable=5，START 后触发一次 FAIL1，停止 PWM 计数并锁存，OC 最多保持约 10 s。sync_state=2 时写 command=3，期望 PROTECTION_INVALID、M4_SEQUENCE_LATCHED，after_clear 中 RAW=1、EIF bit5=1、MOE=0。保存证据后写 command=2 或等超时释放模拟 OC，仍锁存；sync_state=3 后再次写 3，期望 PROTECTION_OK、M4_CLEARED、RAW=0、EIF bit5=0、MOE=0。再按独立 START 才恢复 UP。无 UART Keil 42 单元编译链接通过，Code 6848 B，待隔离实板。

用户报告模式 5 第 1 项测试完成。截图同屏显示 cbc_enable=5、M4_SEQUENCE_LATCHED、g_m4_clear_result=PROTECTION_INVALID、pulse/trip/retry=1/1/0、STOP=0、sync_missed=0，支持 CLEAR 被拒绝且锁存维持；同次 g_m4_after_clear.raw 和 OC 释放后二次 CLEAR 未截图，按用户报告与截图证据范围记录。允许条件下的 CLEAR 和独立 START 已由前次模式 3 证据支持。第 2 项暂不安排，第 3 项独立严重级仍待硬件路线。

2026-11-30 总控决定：第 3 项独立严重过流硬件关断本轮跳过，保留待验证。维持隔离台架 P0.0→OC 既有接线，不追加焊接或第二路注入。BKIN0→FAIL0 保留为候选，独立关断及其对 CBC 恢复的优先级未验收；生产六扇区真实覆盖、60 A 阈值与功率级验证继续保留待办。

## M4 启动前总控状态（2026-11-27）

本节保留 M4 启动前的项目状态、M3 验收及性能 backlog。M4 当前进度见上文，原阶段计划和 2026-11-17 检查点按各自时点保留。

依据：用户在「项目审核」接受M2核心关闭和H1性能项后移，并在本次仓库一致性更新中再次确认；实测事实复用[既有M2证据](../reports/2026-11-18_M2-RTT-evidence.md)，软件证据复用[WP1 Mock 45/45](../reports/2026-11-18_V02-01-software-mock-regression.md)、[WP2主Target构建](../reports/2026-11-18_V02-02-keil-primary-build.md)及[WP3-A静态审核](../reports/2026-11-18_WP3-A-protection-chain-static-review.md)。本次复用 M2 结论并登记 M3 软件证据。

| 项目 | 当前结论 | 范围/依据 |
|---|---|---|
| M1保护链静态审核 | 已完成，复用 | WP3-A；不要求重审 |
| M2硬件保护链 | **核心功能关闭（CORE CLOSED）** | 外部CMP1输入→FAIL1、H1功能关断、H2保持、S1锁存、R1正常显式恢复及六路pad安全态已有证据 |
| H1定量性能 | **DEFERRED，见下方backlog** | 最坏响应延迟、最小可检测故障脉宽未确定，不阻塞M3规划 |
| 故障态复位 | **WAIVED_BY_USER / NOT VERIFIED** | 用户明确豁免，不记PASS，不重复安排 |
| M3电流采样 | **软件 ACCEPTED / 实板部分完成** | V02-02、V02-03 软件验收通过；三相静态响应与回零、无母线固定扇区同步取码已有实板证据 |
| DEBUG-01 UART 遥测 | **软件验收通过 / 实板收尾未通过** | 停机串口功能实测通过；115200 运行对照中 B 组 UART 无输出，STOP 时序及运行显示待复验 |
| M4快速过流保护 | **可进入准备** | 复用 M2 关断证据，先确认 CMP1 扇区 2、5 的覆盖方案与无母线验证边界 |
| V0.2整体 | **未完成、未放行** | M2关闭不等于三相真实过流、CBC、功率级或电机运行验收通过 |
| A5功率级安全 | 既有PARTIAL PASS及风险保留 | HW-001/HW-002、实际双VGS非重叠等不因M2关闭而消失 |

M2关闭是明确的项目范围调整，**不是追认原R1全部判据已实测通过**。R1中的恢复竞争等完整边界覆盖未由本次重新核实；正常恢复与二次故障结论只适用于既有UP记录。M2-A/B/C/D原计划保留，不分别补造全面PASS或补签RTT READY。RTT早期NOT READY与后续实测并存的历史留痕不被改写成一次完整的正式就绪签署。

### DEBUG-01 UART 遥测（2026-11-27）

DEBUG-01 是 M3 与 M4 之间的独立支撑任务。基线为 `16f2a60f5d1999e6c1b2e25278c9607aec8414ae`。M3 可选 UART0 中断传输、20 Hz JustFloat 遥测与只读文本诊断。115200 为默认正式 UART 配置，3 Mbps 保持实验配置。配置、协议、资源核查和实板验收范围见 [DEBUG-01 UART 接口](../../firmware/application/diagnostic/README.md)。

主机 DEBUG-01、M3 及 A0–A4 独立 Mock 通过。Keil 主 Target 默认、M3 无 UART、M3 有 UART 三套完整重建为 0 错误、0 警告。M3 UART 相比原始提交的无 UART M3 构建增加 4,836 字节 Flash 和 592 字节静态 RAM。默认全量 Mock 仍退出于既有 `config_valid` 静态断言，检查原样保留。合入本地工作区后，115200 双向串口实测通过，用户确认 VOFA+ 显示正常。独立的 3 Mbps 实验档在 PWM 停止时连续 15 秒校验 301 个完整帧，序号连续、无坏帧，文本命令和恢复遥测通过，四项通信统计均为 0。M3 运行时的漏采、采样归属、STOP 延迟、电气裕量及持续满速收发仍为 **NOT VERIFIED**。最终修订增加遥测失效代次，避免编码期间发生 STOP 或换相重启、状态标志又恢复原值时发送旧快照。已入队帧根据采集时状态解读。最终修订后复跑三套专项 Mock，四套 Keil 配置离线重建均为 0 错误、0 警告。用户烧录最终修订的 3 Mbps 实验版后，COM8 在 PWM 停止时复验 5 秒，校验 101 个序号连续的完整帧，无坏帧，文本往返和模式恢复通过，四项通信统计均为 0。

115200/20 Hz 与无 UART 已完成各三次约 10 秒稳定窗口，两组时序故障增量均为 0，软件 STOP 功能通过。B 组运行期间 UART 无输出，停机后恢复；物理 STOP 延迟和 UART 发帧重叠未取得可复核波形。实板收尾未通过，数据见接口文档。100 Hz、3 Mbps PWM 运行、高速录波、DMA 和自研上位机统一延期。全量回归问题保留为独立待办，原 M4 路线及 V0.2 放行条件继续按本计划执行。

### M3 软件交付与验证

沿用本文件V02-02与V02-03工作包，不另建重复M3方案或测试报告；M3是V0.2内部里程碑，不是V0.3启动阶段。

- **V02-02**。便携接口按手册第 11 章解码 12 位补码左/右对齐数据。每相微安数为 `(raw - zero_code) * microamps_per_code`，增益符号支持极性校正。触发快照保存已生效的扇区、周期、窗口判断和完整校准；帧含 raw 掩码、有效掩码及逐相原因。标定版本 0 表示未建档。
- **V02-03**。SDK V3.16 和手册第 11、13 章规定 MCPWM0 CNT0 匹配 TMR0 产生 TADC0，ADC0 从 DAT0 返回左对齐结果。按六步表的 0–5 编号选择回流相 V、W、W、U、U、V，对应 OPA1、0、0、2、2、1。独立入口用固定 250‰ 占空比与计数中心比较点，只验证软件时序。实际 OPA 配置、标定和模拟有效窗口仍待实板验证。
- **独立 Bench 入口**。在同一 Keil 工程为主 Target 构建时选用互斥宏 `BENCH_TEST_CURRENT_SAMPLE`。默认主 Target 仍使用既有 M2 宏，无 Bench 宏仍进入 A0。共享 A4 平台后端在 CNT0 暂停且准备重启时提供回调。M3 在此清理旧 PWM 事件并准备首周期，只有后端确认重启才发布。后续以 CNT0 的 T0 边界计数，使用 TMR0 匹配、CNT0 位置和 SysTick 时间上限共同判定 ADC 归属。错过服务时限或无法辨认的转换标为漏采，恢复前关触发、确认 ADC 空闲，并按手册等待 ADC_IF 的 20 个总线周期清除上限再回读。
- **软件调试接口**。在 `bench_current_poll` 入口断点暂停 CPU，先写 `g_m3_requested_sector`（0–5），再写 `g_m3_command=1`，然后恢复运行。软件 STOP 同样在入口暂停后写 `g_m3_command=2` 并恢复运行。每条命令消费一次。软件或物理 STOP 先关闭 PWM 输出，再取消 ADC 及待完成帧。暂停时读取 `g_m3_frame`，只有 `g_m3_frame_current` 为真才按该帧的有效位解释，STOP 和换相重启后保留的历史帧不作为当前数据。无板级标定时版本为 0，提供原始码，电流状态为未标定。
- **主机证据 PASS**。`python tests/unit/run_lks560_tests.py --current-only` 通过采样模块和真实 M3 Bench 调度两套 Mock。覆盖两种对齐的全码域、逐相校准、旧标志延时清除、六扇区、延迟初始边界的首周期、跨换相前完成和未完成样本归属、回绕、重复事件、漏采、过期、饱和、窗口外及软件和物理 STOP。共享 A0–A4 输出 Mock 通过。默认全量入口仍在 `config_valid` 静态断言失败，从基线提取原脚本和原保护源码可独立复现，本轮保留该检查。
- **离线目标证据 PASS**。同一 Keil 工程的 `Linko 07x Project` 使用 Arm Compiler 6.22 分别以默认宏和 M3 宏完成整工程重建与链接，两次均为退出码 0、0 错误、0 警告。M3 MAP 确认 `main` 调用 `bench_current_poll`。项目文件保留基线默认宏。
- **实板部分完成**。静态注入约 100 mA 时，U/V/W 原码从 6 分别升至 10、8–9、7–8，撤除注入后均回到 6。母线断开、电机未接、固定扇区 0 时，实测 PWM 周期约 99.18 µs，TXD0 在多个周期内随软件接收 ADC 原码帧翻转。TXD0 临时补丁已撤回，常规 M3 主 Target 重编链接为 0 错误、0 警告。
- **延期补验 / NOT VERIFIED**。逐相增益、实际量程、硬件采样窗口、带载动态精度和真实功率电流路径，待具备受控负载与独立电流参考后集中验证。
- **M4 准备**。沿用 M2 已验证的异步关断证据，优先明确固定 U 相监测在扇区 2、5 的覆盖缺口及验证方法。60 A 为名义保护动作值，归 M4 全扇区快速保护。V0.2 功率级仍未放行。

| 方向 | 方案需明确的内容 | 拟交付/待冻结判据 |
|---|---|---|
| 三相ADC/OPA测量可信性 | U=R15/OPA2、V=R16/OPA1、W=R17/OPA0；核对实际ADC通道、参考、零点、增益、极性、共模、饱和、线性和串扰 | 每相校准表、原始码到电流公式及误差预算；数值指标TBD |
| PWM同步采样 | MCPWM→ADC触发、计数位置、采样保持/转换时长、边沿后建立时间、消隐及不同占空比下窗口 | 触发时序图与有效窗口定义；时序/占空比范围TBD |
| 六扇区电流可观测性 | 按现有六步表区分导通、关断、续流、换相重叠与盲区；逐相标记有效/无效数据 | 六扇区×PWM状态的可观测矩阵、适用条件与盲区处理；不能把ADC重构当异步OCP覆盖 |

规划输入统一引用[采样映射](../../hardware/boards/lks32mc071/sampling.md)和[保护资源限制](../../hardware/boards/lks32mc071/protection_chain.md)：P-I三电阻方案已确认，但P5/P6/P7实物跳帽、OPA前端串联电阻/增益、ADC实际映射及动态响应仍需确认。R69/OPA3约2ms/80Hz是简化电路估算，不是带宽实测，更不代表完整母线瞬时电流；CMP1一次仅选一路，不能推定三相硬件OCP覆盖。

**当前授权覆盖软件开发与离线验证。** 实板阶段仍需冻结适用配置、判据及现场条件，并取得用户批准。既有M2授权不延伸到M3。CBC实现、真实功率级/电机运行以及A5全面整改不扩大为本轮M3规划任务；V0.2双级保护长期目标保留。

### 后续性能优化backlog（无执行排期）

| ID | 状态 | 已有证据与待完善内容 | 依赖/边界 |
|---|---|---|---|
| H1-PERF-01 | DEFERRED，非M2关闭/M3规划阻塞项 | 最坏响应延迟：UP脉冲24.49→19.49µs证明提前截断；550ns仅为既有游标间隔，非正式最坏值 | 后续性能优化时先冻结参考取点、时限与必要相位/重复条件；另行批准测试 |
| H1-PERF-02 | DEFERRED，非M2关闭/M3规划阻塞项 | 最小可检测故障脉宽：现有UP两点9.66µs与9.60µs通过；9.60µs不是最小边界 | 后续明确脉宽/相位覆盖与检出标准；复用已有两点，不重跑整套M2 |

故障态复位属于豁免记录，不进入待补测backlog。上述性能结论仍须在后续正式保护性能验收前完善；M2核心关闭不放宽V0.2最终安全要求。

### 本次仓库一致性扫描记录

- 基线：默认分支main，扫描前HEAD `05468ef361bf191c04e7d03c6cc01870355736eb`，提交 `test(protection): checkpoint V0.2 M2 hardware validation`，北京时间2026-11-20 23:16:51。
- 范围：完整递归文件树（响应未截断）、98份项目Markdown（排除SDK/厂商手册正文），重点核对README/CHANGELOG、架构/需求、路线与V0.2计划、测试用例/报告、板卡采样/保护/信号映射及硬件问题。未进行固件代码审查、构建或硬件复测。
- 远端可见分支：main与`work/v02-01-implementation-20261116`（`2049c6e7be4b673873adf4d21b75a75998633029`）；只核对分支头，不将旧分支自动合并或删除。Issues查询（全部状态）及开放PR查询均返回空；GitHub Milestones端点不受当前连接器支持，无法确认平台上的里程碑状态，本文M1/M2/M3为项目文档状态。
- 本地当前目录本身不是Git仓库。`v02-audit-repo`位于旧HEAD `d99888d66480160f12bec898ee9389797048b2ac`，有未提交Keil工程/构建/RTE与未跟踪日志等文件；`v02-doc-review`位于`44dfabed03338bee537468c0079c0d6beec0dcef`，相对本地origin/main领先1个提交，工作树干净。该比较基于本地缓存，未冒充远端最新关系。两者均未修改。其他导出/构建目录及仓库外的实际Keil工作区状态未全面核实。
- 发现并修正：README/总计划/入口仍停留“未实现/未测试”；RTT页首历史NOT READY误作当前结论；缺M2核心关闭、豁免及H1后移记录；缺M3规划边界及backlog入口。更新现有入口和历史说明，不新建平行进度表，不搬迁或删除原始报告。
- 保留事项：架构文档为目标架构，无需为本次进度变化改写；CBC尚未实现/未验证的最终验收要求保留；A5/HW-001/HW-002及下一版PCB候选保留。旧设计与检查点正文作为历史归档，仅增加适用时点说明；供应商资料冲突仍按原审计记录保留，不因特定配置功能通过而全量关闭。
- 证据限制：本次复用仓库脱敏文字、哈希/截图索引与用户确认，未重新查看或核验全部私有原始波形、最终板载固件指纹；不推测生产硬件资格，不把M2结论推广到真实电流阈值、全部异常竞争边界或功率级。



## 历史归档：2026-11-17 时钟专项与实现检查点

依据：[MCPWM FAIL滤波时钟专项审计](../reports/2026-11-17_V02-01-clock-path-audit.md)。历史结论保留；本文旧有“时钟门控未确认/FCLK门控冲突”的笼统描述按以下三项分别理解：

- **MANUAL + SDK：SYS_CLK_FEN bit10为MCPWM0模块门控，已确认；bit4属于TIMER0。** 不得开启bit4作为MCPWM使能。
- **MANUAL：图14-6内部链路已确认**：`FCLK → MCPWM0_TCLK.CLK_EN[2] → CLK_DIV[1:0] → TCLK → FLT.FLT_CLKDIV[7:0] → filter clock → 16周期滤波器`。时基另受BASE_CNTx_EN[6/7]控制；CLK_EN不是独立滤波时钟源选择。
- **INFERENCE / OPEN：** 图14-6的FCLK无编号；其与FCLK[10]为同一网络属于较强推断，尚缺厂商直接确认。正文FCLK[4]高度疑似笔误但证据不足。图14-6二级方框1～16与位表1～256、图14-3/14-6门控位置差异均保持MANUAL INCONSISTENCY / OPEN，不自行裁定物理实现。

专项静态审计已完成归档；厂商确认与必要实测待处理，不能将模块门控、内部链路、入口编号统一写作“门控未确认”。P1仍BLOCKED：入口编号关系、CMP窗口关闭语义、模拟量程/共模/极性及持续FAIL恢复条件等未决项未关闭；不新增或执行硬件测试，不修改硬件配置，不解除安全门禁。

当前状态：DESIGN完成 / IMPLEMENTED PARTIAL / 三个新增C模块语法检查先前已通过 / Mock未执行 / NOT BUILT / 烧录未执行 / P0～P4全部NOT RUN；config_valid仍为0，RUN仍BLOCKED，A5不修改。旧文“尚无Bench入口/未实现”和旧检查点“compiler validation outstanding”属历史状态，以本段为准；当前Bench仅阻塞诊断入口，非完整注入测试实现。

本专项未发现需立即修改的MCPWM时钟配置错误。当前源码已有部分平台有效性保护（仅静态核对，未运行验证）：SYS_CLK_FEN快照、MCPWM0 bit10使能/读回、初始化前访问保护、关闭态配置读回与硬件资格分离、CMP_RAW无效占位保护。`config_valid`和`hardware_qualified`仍为0，RAW仍无效，RUN/MOE置1仍BLOCKED；详见[平台接口README](../../firmware/platform/lks32mc071/README.md)。

未完成项仍包括CMP/DAC初始化、FAIL1_EN、EIF W1C清除、真实Bench注入序列、Mock测试和完整Keil构建。

**CLOCK PATH STATIC AUDIT DOCUMENTED / V02-01 IMPLEMENTED PARTIAL / NOT BUILT / NOT HARDWARE TESTED**。专项审计执行本身只读；后续提交`6dc46f3`同时包含部分固件实现与文档更新。


- **规划日期：2026-11-16**
- **Status（2026-11-16规划时点）：V02-00 STATIC REVIEW COMPLETE / SOURCE CONFLICTS OPEN；V02-01 DESIGN PREPARED / IMPLEMENTATION NOT STARTED / NOT BUILT / NOT RUN；后续阶段 NOT STARTED。当前状态以本文2026-11-17归档摘要及实现检查点为准。**
- **审计依据与当前下一任务：** [2026-11-16 V02-00记录](../reports/2026-11-16_V02-00-static-audit.md)。V02-01接口/状态机设计见[独立设计文档](V02-01-platform-interface-state-machine.md)。附件全文、原版窗口图、FCLK编号冲突及AEC更新事件仍开放；本轮不执行硬件动作。
- **范围**：LKS32MC071CBT8 + LKS_EVB_MVPOWPRE_V5.0；先无主母线逻辑级保护，再验证低能量模拟采样；最后依据A5和硬件条件决定是否开展功率级验证。**本计划不是已完成的测试报告**。
- **当前已知**：A5隔离台架低/高侧基础功能有证据，但[整体仍PARTIAL PASS](../reports/2026-11-15_V01-A5-progress.md)，HW-001/HW-002及实际双VGS非重叠安全门槛未关闭。**不连接电机，不给主功率母线上电，不以短路制造过流。**
- **隔离约束**：首轮称作“控制板逻辑级”仅在**MCU输出与未供电LKS560 HIN/LIN之间确认物理隔离并保留断电通断证据**时成立。不能一边给MCU上5V驱动高电平，一边让仍相连的LKS560 VCC=0V；否则可能超过未供电输入额定、反灌驱动器。不得在带电状态拆插两板。

## 0A. V0.2 正式设计基线：逐波限流为主，故障锁存兜底（2026-11-16 决策确认）

**最终交付不是“发生一次过流就停机”，也不是“只要CMP1能触发FAIL1就算逐波限流实现”。** 本阶段采用两级保护目标：

| 保护级别 | 触发性质 | 硬件动作 | 恢复规则 | 当前实现状态 |
|---|---|---|---|---|
| **一级：Cycle-by-Cycle（CBC）逐波限流** | 每一有效PWM周期内经可信模拟电流路径达到限流条件 | **截断本周期的有效导通**；不得等CPU轮询才停 | 仅在设计并实测的**安全PWM周期边界**、保护条件允许且没有二级故障时重新允许下一周期；不能让持续故障造成失控反复导通 | **设计目标；NOT IMPLEMENTED / NOT TESTED** |
| **二级：严重故障锁存（Latched Fault）** | 严重峰值、持续多个周期受限、保护源异常/不可信、关键供电或驱动安全异常等**候选**条件 | 关闭危险驱动请求并保持故障态；禁止自动重启 | 先确认故障源撤除及安全态，再明确清故障、显式重新RUN；不得随下一PWM周期自行恢复 | **软件状态机骨架 IMPLEMENTED PARTIAL；硬件FAIL锁存/清除链 NOT IMPLEMENTED / NOT TESTED** |

**执行顺序与最终架构不同**：V02-01先以**故障锁存模式**验证`CMP1_RAW → FAIL1 → CH0/1/2`的硬件异步关断能力、物理输出安全态及显式恢复；这是安全基础实验，**不是把锁存停机选为最终主要限流策略**。随后V02-02/03验证模拟链及六扇区覆盖，V02-04才研究CBC本周期截断和受控周期恢复，并把二级锁存集成进故障状态机。

**尚未证明的架构条件（必须在V02-00/03确认）：**
1. 现有CMP1一次只选一路输入；三电阻采样不等于六扇区硬件OCP覆盖。CMP0仍保留给BEMF，不能未经审核挪用。
2. 两级保护**逻辑上分开**，但不能预设有两路独立模拟比较器、能同时设置两种阈值，或一条FAIL1既天然CBC又天然锁存。严重故障触发源、阈值检测、锁存通路与CBC恢复机制，须依据LKS32MC071真实寄存器/板卡资源实测选型；资源不足时**记录硬件限制，评估额外保护器件或下一版PCB**，不能用软件中断假冒异步保护。
3. `TR0_AEC`等自动恢复能力、故障极性、Fail输出模式与计数器同步语义尚未验证；CBC启用前必须证明**本周期不会再次开通、下一安全周期才允许恢复**。
4. CBC阈值、严重故障阈值、持续次数、blanking、延时和恢复条件均为**TBD**；不在当前文档硬编码经验值。
5. 二级故障优先级高于CBC；锁存期间禁止任何周期性自动重开。CPU可记录和管理状态，但**首级真实过流截断不能依赖CPU响应时序**。

**验收边界：** V02-01锁存逻辑测试通过，只能标`INTERNAL_FAIL_PATH_PASS`（若确有实测）；V0.2整体通过还需可信电流感知、六扇区覆盖、真实CBC截断/恢复以及严重故障锁存的互斥与升级策略证据。详见[最终逐波保护验收](V02-PROT-001-cycle-current-limit.md)。

## 0. 设计原则：先证明“能关”，再证明“凭什么关、何时关”

```text
内部可控测试激励（候选 DAC0 / REF；必须实核）
        ↓
   CMP1 RAW 实际翻转
        ↓
 MCPWM0_FAIL012.FAIL1（来源选择、使能、极性、mask）
        ↓
 CH0/CH1/CH2 物理输出进入 LKS560 安全逻辑态
        ↓
 [后续另测] 驱动器和真实 VGS
        ↓
 [再后续] 可信且覆盖六扇区的模拟电流链
```

- 分工不变：**CMP0 给 BEMF，CMP1 优先给 OCP**；不恢复旧“拆Hall电阻/电容、BEMF改接CMP1”的错误路线。候选内部通路是 `CMP1_RAW → MCPWM0_FAIL012.FAIL1 → CH0/1/2`，参见[硬件保护链](../../hardware/boards/lks32mc071/protection_chain.md)。
- **双级目标已确定**：常规可控过流优先采用逐波截断/安全周期恢复；严重或持续异常采用锁存保护。**首阶段以锁存方式证明硬件能关断**，自动按PWM周期恢复仅作为后续独立实验，不得预先开启。
- 采样有效性先于保护阈值。当前三相 5mΩ 低侧分流电阻与公共R69均有**不同的导通/续流可见窗口**；CMP1一次只选一个输入，不能默认一条OPA2-U链保护全部六扇区。没有完整覆盖方案时须记录阻断项，不能将单相测试升级为全桥硬件OCP。
- 任何安全阈值、故障延时、blanking、ADC采样时刻须依据正式手册、MCU时钟、功率器件额定及受控实测后冻结；**本阶段不编造ns阈值或mV/A放大倍数**。

## 1. 分阶段工作包与验收门槛

| 阶段 | 目标与任务 | 测量/证据 | 过关标准与失败处理 |
|---|---|---|---|
| **V02-00 资源/接线冻结** | 核对芯片修订与原版寄存器；CMP1 RAW、DAC0/REF 的实际选项；FAIL1_SEL、FAIL1_EN、极性、故障输出默认、mask、TR0_AEC、引脚复用；断电核对 P5/P6/P7 选P-I和 R69/PGND/GND 回路 | 寄存器-手册-源码交叉表、断电照片/通断结果、信号映射 | 每个设置有来源；不确定的硬件供电/默认态不进入动态注入 |
| **V02-01 内部比较器+FAIL链** | 单独Bench入口；驱动电源禁用且MCU到未供电驱动器输入已可靠隔离、主母线0V、无电机；先DAC/REF使CMP1 RAW翻转，后启用FAIL1并有限时逻辑PWM；验证无需软件先STOP即可关断 | CMP RAW、FAIL/MOE寄存器、MCU六路引脚分组波形、故障/清除状态、构建指纹 | 注入前后逻辑态对应，故障时物理输出为**HIN=0、LIN=1**；不依赖主循环/中断。无效输入或失效路径立即停止测试并定位，不飞线兜底 |
| **V02-02 ADC/OPA静态可信** | 不接电机、无功率输出；校验ADC参考/零点/增益/极性/转换公式；逐个核对OPA2(U)、OPA1(V)、OPA0(W)与OPA3(R69)映射、饱和/共模；DM_In不是主BUS读数 | 已知受控安全小信号与ADC原始码、OPA原始值、DMM对照、校准表 | 每条链实测线性与零点、单位和采样基准；误差容限先经器件分辨率及应用要求定义。若失真，停止基于该通路计算阈值 |
| **V02-03 PWM采样窗口与六扇区覆盖** | 按120°六步状态逐扇区建“通路可见/盲区/续流/消隐”矩阵；审计R15/R16/R17、R69与CE1/CE2的电流回路；验证ADC触发与实际PWM计数同步、采样保持时间 | 6×(导通/关断/续流)采样有效表、真实或经验证的受控低能量注入数据、时间戳 | 能区分有效窗口和盲区；CMP1可见的保护通路**必须覆盖每个危险扇区**，否则本轮不能宣称三相逐波保护，需评审硬件/调制方案 |
| **V02-04 CBC逐波截断 + 二级锁存策略** | 先确认严重故障锁存/显式恢复，再证明CBC触发后仅截断本PWM有效段、在安全周期边界受控恢复；验证持续限流、升级锁存及锁存优先级；禁止一开始自动恢复 | 故障状态表、受控模拟时序、异常恢复/故障保留回归 | 严重故障锁存时绝不自动重启；普通CBC按安全周期边界恢复，且不出现同周期再开启或异常连续重开；任一条件不具备即不放行CBC |
| **V02-05 功率级门槛（仅预留）** | 需先关闭A5有关安全门槛并建立可靠保护和供电/限流；另立低能量功率试验计划 | 实物安全审核签署、VGS与电流同步证据 | **当前BLOCKED**；未经明确验收，不安排电机、母线带电、负载或真实短路试验 |

> 资源映射以[采样链路文档](../../hardware/boards/lks32mc071/sampling.md)为准：U=R15/OPA2、V=R16/OPA1、W=R17/OPA0；R69=OPA3。P5/P6/P7是P-X/P-I信号选择，**不是**单/双/三Shunt功率拓扑切换。下一版PCB可选模式见[next_revision](../../hardware/boards/lks32mc071/next_revision.md)，不混作本版V0.2能力。

## 2. V02-01 首轮操作拆分（优先执行）

按[详细的内部保护链P0-P4计划](V02-PROT-001-internal-path-plan.md)执行；下面是交付验收的最小阶段门槛。

1. **只读核查**：V1.70手册原始表、SDK V3.16、芯片修订和当前MCPWM默认设置；先校验FAIL1选择的是CMP1 RAW，不受SDK错误注释影响，明确有效电平及触发后的真实输出。
2. **构建安全Bench**：互斥入口`BENCH_TEST_CMP_FAIL`及诊断骨架已加入；目前只输出阻塞状态/快照，真实DAC注入、有限逻辑PWM和完整P0–P4测试序列**尚未实现**。任何后续硬件测试仍要求驱动器不通电且逻辑输出与未供电HIN/LIN物理隔离、主母线0V、无电机。平台层负责CMP/DAC/FAIL寄存器，Bench层管理注入与状态，复用已有LKS560物理关断极性，禁止复制六步电机控制逻辑。
3. **P0 只验证CMP1翻转**：不打开PWM时，测RAW随着两档受控参考的变化及恢复；若DAC0/REF路径、共模/量程无法确认，先停下用可读寄存器查因，不用未核对的高压外部信号强行注入。
4. **P1 验证硬件切断**：有限时逻辑PWM运行时触发RAW，先观测MCPWM的物理 HIN/LIN 是否进入0/1；记录硬件动作与软件安全兜底的先后，不让CPU中断/轮询先代替保护。普通双通道探头分U/V/W逐次检查，**同次测量时将一通道用于故障可见参考**，否则不能量化真实硬件延时。
5. **P2-P3 错误与恢复**：三相六路逻辑态、持续故障RUN拒绝、故障撤销但未清除仍拒绝、显式清除后方允许下一次RUN；动态自动恢复不在首轮放开。
6. **P4 隔离逻辑归档**：继续保持六路MCU输出与LKS560输入物理断开，仅归档逻辑重复性、边界与恢复证据；本轮不安排驱动/Gate或功率级供电。未来扩展必须另立计划。

### 必须避免的误判

- `CMP1_RAW_DATA`翻转 ≠ 已成功关断PWM；`MOE=0` ≠ 已测到正确物理脚电平；软件执行STOP ≠ 硬件异步保护。
- `VGS`最终0V ≠ 电源缓降期间快速安全关断；HIN/LIN无双请求 ≠ 六管真实VGS非重叠。
- `Vol_ADC`测到DM_In ≠ 当前P3断开状态下真正+48V BUS电压。
- 单次DAC模拟触发 ≠ 已标定ADC、测到真实过流或证明所有六步扇区覆盖。
- R69的RC约2ms（理想差分近似、截止频率约80Hz），不能在没有额外带宽实测的情况下承担逐PWM快速保护。

## 3. 软件结构（方案，不是已提交代码）

```text
firmware/
  platform/lks32mc071/  CMP1 / DAC / MCPWM FAIL 寄存器适配
  board/lks_evb_mvpowpre/   HIN/LIN默认态、模拟通道、阈值标定配置
  tests/bench/              独立 V02-01 注入控制、状态报告与超时STOP
  tests/unit/               RAW极性、故障优先级、锁存/恢复、超时/互斥回归
  motor/                    后续正式过流保护策略（此阶段不改电机闭环）
```

产品代码与台架共用**平台保护配置接口**，Bench不直接散布寄存器魔数。仅加入必要诊断变量，例如RAW、FAIL、MOE、stage、fault、completed、timing_valid；这些字段的最终命名以实现时审查为准。**不要为诊断复制现有MCPWM控制后端，也不要修改A5已确认波形的参数。**

## 4. 交付清单与版本策略

| 交付 | 是否已有 |
|---|---|
| 方案文档与测试矩阵 | 本文为**计划** |
| PROT-001内部Fail P0-P4计划 | [已有准备稿](V02-PROT-001-internal-path-plan.md)；计划已归档，诊断入口IMPLEMENTED PARTIAL，真实注入序列NOT IMPLEMENTED / NOT TESTED |
| 芯片寄存器与保护极性审计记录 | [静态审计已归档](../reports/2026-11-16_V02-00-static-audit.md)；来源冲突开放，非硬件验收 |
| V02-01 平台接口/锁存状态机设计 | [设计已归档](V02-01-platform-interface-state-machine.md)；平台/Manager/Bench已有部分代码，IMPLEMENTED PARTIAL / NOT BUILT / NOT TESTED |
| Keil隔离构建及编译/HEX SHA | TODO |
| P0 CMP RAW、P1-P3三相逻辑保护波形与状态 | NOT TESTED |
| ADC/OPA标定及六扇区采样/故障覆盖矩阵 | TODO |
| 周期内关断与恢复、功率级低能量验证 | BLOCKED（前置未满足） |

完成每个工作包再提交对应文档与测试证据；可在V0.2范围内做开发快照，但**不能对V0.2整体打PASS/Tag放行**，直到保护、采样、恢复和安全门槛均得到真实验证。原始波形默认留私有raw，公开仓库只提交脱敏文字、参数和哈希。

**下一步具体行动：先补齐Protection Manager/Platform的Mock回归（状态优先级、故障与RUN竞争、CLEAR失败、重复初始化等），再完成隔离输出目录下的完整Keil构建/链接并归档日志。并行向厂商确认图14-6入口FCLK编号；CMP窗口关闭语义、DAC0/REF量程/共模/极性及持续FAIL恢复优先级仍须单独关闭。P0–P4目前全部NOT RUN；P1保持BLOCKED，未满足物理隔离与前置证据前不启动实机测试。** 不需要为了“赶V0.2”上主功率母线。

## V02-01 implementation checkpoint (2026-11-17)

Status: DESIGN retained / IMPLEMENTED PARTIAL / NOT BUILT / NOT TESTED.

New platform: `lks_protection.h/.c`; application: `protection_manager.h/.c`;
independent entry: `BENCH_TEST_CMP_FAIL`, `bench_cmp_fail.h/.c`.
SDK and A5 backend files are unchanged. Existing user Keil settings are retained.

The platform uses SDK MCPWM initialization and existing board off defaults.
It saves boot EIF before SDK initialization clears it. Defaults are CH_DEF[5:0]=0x15,
CH_MASK[5:0]=0x3F, CLK_DIV=0, FLT=0, AEC=0, AUEN=0, CNT0=0, MOE=0.
FAIL1_SEL=1 is prepared, but FAIL1_EN remains zero. No SYS_CLK_FEN bit4 write.
Sources: SDK `Source/lks32mc07x_mcpwm.c`, existing `lks560_pwm_defaults.c`,
manual MCPWM FAIL012/CH_DEF/CH_MASK/TCLK/SDCFG/EIF/PRT tables.

FCLK numbering, disabled-window bypass, qualified analog reference/polarity,
and sustained-FAIL restart semantics remain BLOCKED. Platform RUN and event-clear
return BLOCKED; no unqualified DAC code or CMP initialization is applied.
W1C hardware clear, qualified CMP/DAC setup and actual injection sequences are
NOT IMPLEMENTED. Bench reports each hardware case BLOCKED via debugger-visible
`bench_cmp_fail_report`; it is a blocked diagnostic entry, not a completed P0-P4 bench.

Manager provides BOOT_SAFE, CONFIGURING, DISARMED, RUNNING, FAULT_LATCHED and
CLEAR_CHECK; synchronous requests serialize with saved/restored PRIMASK.
Fault latch takes precedence over RUN and STOP; reinitialization cannot erase it.
CLEAR does not start output. Platform configuration blocking prevents DISARMED/RUN.
Mock regression tests are still outstanding. The three new C modules passed ARM Compiler C99 `-fsyntax-only` syntax checks; this is not a full Keil build or link. Full Keil build/link and hardware validation remain outstanding.
All P0-P4 hardware tests remain NOT RUN; no programming or hardware power actions.
Do not interpret this checkpoint as V02-01 acceptance or hardware protection qualification.
