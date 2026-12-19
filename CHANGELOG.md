# Changelog

项目文档、架构、硬件和固件的可追溯变更记录。**Unreleased不是已发布版本；本轮未创建版本Tag/Release。**

## Unreleased

- 2026-12-19（DOC-01）：统一当前阶段入口、候选/实板基线、文档与实际 RT-01R 构建/协议口径；仅文档和源文件注释整理，不改变固件行为或试验授权。
- 2026-12-18（RT-01R，17c61a5）：缩短保护快照及 STATUS 临界路径，保留保护策略和 PWM/ADC 优先级；主机及 Keil 离线验证见[报告](tests/reports/2026-12-16_RT-01.md#rt-01r-离线审查--2026-12-18)。本版实板时序待测。
- 2026-12-16（RT-01，f5c42aba）：UART0 TX CH3 DMA + 前台查询，诊断使用可丢弃的有界一致快照；dma01 停机通信及模式切换实测通过，采样时序异常与 JustFloat 连续性缺口仍开放。T02 BLOCKED。
- 2026-12-10～16（V0.3）：M1 关闭输出实板、M2 A2/B4 无母线隔离、M3 ALIGN 软件及禁能 ADC 基线；M4 固定低频序列与 M5 自动启动离线验证结项。真实转子定位、同步旋转、重复启动与功率资格未完成。正式目标 `Motor Control`，最新阶段见 [V0.3 总计划](tests/test_cases/V03-PLAN-000-workplan.md)。

- 2026-12-09：M5 runtime12 完成关闭输出实板验证。修正 PWM 边界中断使能、PWM/ADC 中断职责和扇区提交后的首次采样时点，上电采用静默文本诊断。六扇区、ADC 归属、START 门禁、三组遥测和串口 STOP/IDLE 通过。实体 STOP 逻辑通过 Mock，板上按键、电流标定和带电安全门槛仍待验证。详见[审核记录](docs/development/v0.2.0-rc1-review.md)。

- 2026-12-07：完成 V0.2.0-rc1 初始研发候选，采纳项目开发规范，增加固定周期调度、PWM/ADC 中断和三组诊断，物理隔离专项源文件。板端调试待审核。

- 2026-12-06：新增 M5 Release 正式软件目标，保留 UART、JustFloat 和故障快照。台架步进及注入入口由隔离目标提供。

- 2026-11-30：M5 新增 Motor Debug 正式入口、连续载波下的关闭态换相、同步采样及 UART 诊断。M4 隔离专项结束；功率试验待硬件门槛与总控批准。

### DEBUG-01 UART / JustFloat（2026-11-27）

- M3 Bench 可选启用 UART0 诊断，提供非阻塞整帧发送、16 通道 JustFloat-M3/1 和只读文本命令。默认通信 115200、8N1、20 Hz。
- 增加可选 3 Mbps 实验档。115200 双向串口和 VOFA+ 显示通过。3 Mbps 在 PWM 停止时通过 15 秒 20 Hz 遥测、命令往返及模式恢复。
- 最终修订加入内部失效代次，跨 STOP 或换相重启的在编码快照于入队前丢弃，整帧入队后按历史快照送出。3 Mbps 修订版在 PWM 停止时复验通过，5 秒校验 101 帧。
- 最小实板 A/B 对照各完成三个稳定窗口，时序故障增量均为 0，软件 STOP 功能通过。115200 组 PWM 运行期间 COM8 无数据，停机后恢复。实板收尾未通过，物理 STOP 时序待复验。
- 主机专项与 Keil 离线构建通过。默认全量 Mock 仍受既有 `config_valid` 断言阻塞；运行时采样时序和 STOP 延迟待测。[接口与验收记录](firmware/application/diagnostic/README.md)

### Milestone / documentation（2026-11-21）
- 按用户确认关闭M2核心功能，复用外部CMP1→FAIL1、六路安全态、H1功能关断、H2保持、S1锁存及R1正常显式恢复证据；不把范围调整写成原R1全部判据实测PASS。
- H1最坏响应延迟及最小可检测故障脉宽转后续性能优化backlog；故障态复位记WAIVED_BY_USER / NOT VERIFIED，不重复安排。
- M3方案商讨中，仅规划三相ADC/OPA测量可信性、PWM同步采样和六扇区电流可观测性；未经批准不执行硬件测试。当前总控、backlog和扫描记录集中于[现有总计划](tests/test_cases/V02-PLAN-000-workplan.md)，[既有M2报告](tests/reports/2026-11-18_M2-RTT-evidence.md)保留历史证据。
- 本次仅更新文档状态/入口/历史适用说明，无固件代码、构建、烧录、上电或硬件测试；V0.2整体/CBC/功率级仍未验收。下列早期条目按原日期作为历史变更保留。


### Design decision（2026-11-16）
- 用户确认V0.2双级保护架构：**一级CBC逐波限流**负责本PWM周期截断和后续安全周期受控恢复；**二级严重故障锁存**负责持续/严重异常的停机与显式恢复。V02-01先在锁存模式验证CMP1→FAIL1异步硬件关断，不能将其当作CBC或V0.2最终PASS。
- CMP1仅一路输入和FAIL自动恢复实际能力仍需核实；两级故障源、阈值与同步恢复机制均TBD，尚未写入固件/上板验证。更新[总计划](tests/test_cases/V02-PLAN-000-workplan.md)、[首轮保护链](tests/test_cases/V02-PROT-001-internal-path-plan.md)、[完整逐波验收](tests/test_cases/V02-PROT-001-cycle-current-limit.md)。

### Documentation / planning（2026-11-16）
- 将A5验收用例整理为单一状态矩阵：[A5验收](tests/test_cases/V01-A5-driver-interface-gate.md)与[当前证据表](tests/reports/2026-11-15_V01-A5-progress.md)。保留原始分阶段报告/截图哈希，不合并或覆写历史证据。
- 分清U/V/W HIN/LIN输入非重叠、Gate对地约202µs、复位稳定VGS、六管**停止状态**电源循环和U相下管**导通中**掉电；这些不是同一次/同一种测试。
- 保留[HW-001](hardware/issues/HW-001-mcpwm-edge-ringing.md)；新增/整理[HW-002](hardware/issues/HW-002-powerdown-gate-discharge.md)跟踪失电VGS渐降与供电残压。
- 新增[V0.2采样与CMP1→FAIL1阶段工作计划](tests/test_cases/V02-PLAN-000-workplan.md)；PROT-001内部逻辑链仍**NOT IMPLEMENTED / NOT TESTED**，不放行主功率母线和电机。

### A5 current evidence
- 2026-11-12～16：U/V/W低侧、三相自举、高侧短包、输入逻辑交接、复位后无持续误开启及六管停止状态电源循环取得功能性证据；时序Watch诊断与以前约200～202µs波形近似一致。
- U相下管导通中关闭DM_In，观测到供电轨/VGS缓降、最终VGS接近0，拔除J-Link后现象仍在；约5秒15V残压1.2V、5V残压0.2V。HW-002尚未定位根因。
- 2026-11-16的A5隔离构建有报告，但不能证明此前实测板载固件与该HEX完全一致；A5安全验收整体仍**PARTIAL PASS**。

### Earlier foundation
- 建立Target V1.0需求、LKS32MC071硬件审计、V0.0～V1.0路线和测试模板。
- 建立A1～A5独立台架及共享安全输出极性修复；详细源码/测试变更以各阶段Git提交和报告为准。

### Not verified / open gates
- 全六扇区真实电流采样、比较器实流过流阈值和带功率 cycle-by-cycle 恢复；M2/M4 已有隔离功能证据，定量性能见当前 Backlog。
- LKS560输入尖峰电气兼容、复位/失电纳秒瞬态与实际双VGS非重叠、功率级安全放行。
- 尚无经过本项目完整验证的无感闭环电机控制固件。
