# Sensorless Six-Step BLDC

> **当前研发候选（2026-12-07）** V0.2.0-rc1 已完成离线构建。使用 Keil M5 Release，正式功率输出门禁关闭。见[开发规范](docs/development/coding_standard.md)及[总控审核记录](docs/development/v0.2.0-rc1-review.md)。

> **2026-11-09 LKS560极性缺陷更正：** HIN高有效、LIN低有效；板级关断输入为P低/N高。旧版“六路全低”“P/N同时高代表上下管重叠”只属于历史MCU逻辑假设，不适用于本板驱动器。STOP/MOE默认态及A1～A4输出已修复，A4三相及低侧功能回归已获用户确认；量化验收遗留项仍保留。测试时主母线断开；驱动电源关闭时先烧录并确认引脚，再按修复报告进行隔离供电复测。详见 `tests/reports/2026-11-09_FIX-LKS560-polarity.md`。

**无感 BLDC 六步方波电机控制系统**

面向电动工具的无感 BLDC 六步方波控制系统。首版先基于现有 LKS32MC071CBT8 控制核心板与对应三相功率底板完成硬件验证和算法实现；软件采用分层架构，为后续 MCU / 功率板移植预留边界。

> **当前状态（2026-11-16）：V0.1-A5 隔离台架的三相低侧、三相自举及高侧短包、复位后无持续误开启、停止状态六管电源循环已有实测/用户反馈；A5整体仍为PARTIAL PASS。** 输入峰值合规[HW-001](hardware/issues/HW-001-mcpwm-edge-ringing.md)、掉电关断[HW-002](hardware/issues/HW-002-powerdown-gate-discharge.md)、实际双VGS瞬态非重叠及板载固件指纹尚未关闭。详见[A5唯一进度表](tests/reports/2026-11-15_V01-A5-progress.md)。
>
> **当前保护/采样进度（2026-11-21）：M2核心功能关闭；M3方案商讨中，仅规划。** 外部CMP1→FAIL1、H1功能关断、H2保持、S1锁存、R1正常显式恢复及六路MCU pad安全态复用[既有M2证据](tests/reports/2026-11-18_M2-RTT-evidence.md)。H1最坏响应延迟和最小可检测故障脉宽转后续性能backlog；故障态复位为WAIVED_BY_USER / NOT VERIFIED，不重复安排。M3聚焦三相ADC/OPA测量可信性、PWM同步采样和六扇区电流可观测性，未经批准不执行硬件测试。当前总控、backlog及规划统一见[V0.2总计划](tests/test_cases/V02-PLAN-000-workplan.md)。M2关闭不等于V0.2整体、CBC或功率级验收通过，不接主功率母线或电机。

## 1. 项目目标（Target V1.0）

- 120° 六步方波换相，悬空相 BEMF 过零检测。
- 静止启动：ALIGN + 开环加速；IPD 为可选增强，须先验证目标电机的电感位置特征。
- 旋转启动：识别当前转速与方向，满足条件后同步接管；反向飞车不得盲目强制换相。
- 正转、反转管理；方向切换采用安全减速/停止流程。
- BEMF 过零检测、换相消隐、绕组去磁判断、换相定时。
- 速度闭环（速度估算 + PI + 输出限幅/抗饱和）。
- 保护：逐波过流（cycle）、堵转（stall）、母线欠压/过压（voltage）、过温（temperature）、缺相（phase）、超速（overspeed）、反转（reverse）。
- 首版先在 LKS32MC071CBT8 平台实现；通过 platform / board / motor 分层，为后续移植保留边界。

本项目基础方案为六步方波，不引入 FOC/SVPWM。IPD 使用适合六步桥的脉冲激励和响应判断，不要求实现 SVPWM。

## 2. 首版硬件基线

| 项目 | 当前基线 | 状态 |
|---|---|---|
| 控制 MCU | LKS32MC071CBT8 | 已确定 |
| 功率底板 | LKS_EVB_MVPOWPRE_V5.0（以实物复核） | 已指定，待审计 |
| 控制方式 | Sensorless Six-Step / 120° 方波 | 已确定 |
| 运行控制 | 速度闭环 | 已确定 |
| 母线电压范围 | TBD | 待原理图/器件额定值核实 |
| 电流采样拓扑、Rs、增益 | P-I三相低侧5mΩ；增益/标定TBD | [采样映射](hardware/boards/lks32mc071/sampling.md)；实物跳帽待核对 |
| BEMF 输入通道及参考方式 | TBD | 待硬件审计 |
| CMP 到 PWM 硬件关断链路 | 外部CMP1→FAIL1→三相六路pad | M2核心功能关闭；真实电流阈值/CBC未验收 |
| 温度传感器与输入通道 | TBD | 待硬件审计 |

**重要：** 不要将历史讨论中的示例电压、电阻、采样增益或阈值直接当作本板参数。所有电气参数以当前实物、原理图、BOM、芯片手册和测量结果为准。

## 3. 开发原则

1. **硬件先行：** 先完成 V0.0 硬件资源审计，再进行功率驱动和算法开发。
2. **分层实现：** MCU 外设访问留在 `platform/`；具体板卡参数留在 `board/`；电机算法放在 `motor/`。
3. **证据驱动：** 每项硬件能力和算法功能都标注状态，并保留波形、日志、测量条件和测试结论。
4. **安全优先：** 硬件快速保护优先于软件控制；首次上电和功率测试必须使用受控低能量工况、限流和适当防护。
5. **不提前泛化：** 第一版只实现当前 LKS32 平台；只定义必要接口，不为尚未验证的 MCU 预建复杂框架。

## 4. 软件分层

```text
Application
    |
Motor Manager / State Machine
    |
    +-- Startup Manager (ALIGN / IPD / Open-loop / Flying Start)
    +-- Commutation & BEMF
    +-- Speed Estimator & Speed PI
    +-- Protection Manager
    |
Board Configuration / Board Support
    |
Platform Driver (LKS32MC071)
    |
MCPWM / ADC / CMP / Timer / GPIO
    |
Gate Driver / Three-phase Power Stage / Motor
```

- `platform/`：芯片外设、寄存器和中断适配。
- `board/`：引脚映射、采样比例、比较器阈值、驱动器使能与板级连接。
- `motor/`：六步换相、启动、BEMF、速度估算、PI、保护策略。
- `application/`：用户命令、参数装载、运行模式和诊断接口。

## 5. 迭代路线

| 版本 | 目标 |
|---|---|
| V0.0 | 硬件资源审计与安全边界确认 |
| V0.1 | 六步基础驱动、PWM 与安全停机 |
| V0.2 | 电流/电压/BEMF 采样与硬件逐波保护验证 |
| V0.3 | ALIGN + 开环静止启动 |
| V0.4 | BEMF 过零检测、消隐与去磁判断 |
| V0.5 | 开环到无感闭环换相接管 |
| V0.6 | 速度估算与速度 PI |
| V0.7 | IPD、飞车启动、反拖与方向管理 |
| V0.8 | 完整保护、故障注入与恢复策略 |
| V1.0 | 工程化验证、文档与可复用版本 |

详细验收标准见 [`docs/roadmap/iteration_acceptance.md`](docs/roadmap/iteration_acceptance.md)。

## 6. 仓库结构

```text
docs/          需求、架构、算法设计、决策记录、路线图
hardware/      板卡说明、引脚/信号/采样/保护链路、测量资料索引
firmware/      固件分层和平台适配框架（初期不放未经验证的算法代码）
tests/         测试计划、测试用例、故障注入、报告模板
tools/         波形、日志和仿真辅助工具说明
.github/       Issue / Pull Request 模板
```

## 7. 状态标记

- `CONFIRMED`：已由原理图、数据手册或实物确认。
- `INFERRED`：根据现有资料推断，尚未验证。
- `TBD`：待确认。
- `TESTED`：已按记录的测试条件通过验证。
- `FAILED`：测试未通过。
- `BLOCKED`：受硬件、资料或安全条件限制。

**不要把 `TBD` 或 `INFERRED` 写成已实现功能。**

## 8. 公共仓库资料策略

本仓库为 Public。公开前请确认资料的版权、供应商许可和保密属性。

默认不提交：
- 未获公开授权的原理图、PCB 源文件、BOM、Gerber、固件库和厂商手册。
- 带有个人、客户、公司或设备序列号的信息。
- 未脱敏的原始示波器截图、生产数据和现场日志。

优先提交：
- 自行编写的接口说明、硬件资源映射和测量方法。
- 不含敏感信息的波形、测试数据与分析结果。
- 可公开引用的芯片/器件资料链接及版本信息。

## 9. 当前阶段入口

| 项目 | 当前状态 | 入口 |
|---|---|---|
| A4 六步逻辑 | 主要功能已测，定量项保留 | [A4报告](tests/reports/2026-11-09_V01-A4-six-step-logic.md) |
| A5 驱动台架 | 主要功能正常、**安全验收开放** | [A5当前证据矩阵](tests/reports/2026-11-15_V01-A5-progress.md)、[A5验收要求](tests/test_cases/V01-A5-driver-interface-gate.md) |
| 硬件遗留问题 | HW-001记录保留，HW-002开放 | [问题列表](hardware/issues/README.md) |
| V0.2 / M5 | **M2、M3 沿用已有验收，M4 隔离专项结束；M5 Release 正式软件基线已离线构建，功率门禁关闭** | [唯一总计划与backlog](tests/test_cases/V02-PLAN-000-workplan.md)、[M2既有证据](tests/reports/2026-11-18_M2-RTT-evidence.md)、[采样映射](hardware/boards/lks32mc071/sampling.md) |
| 自研下一版PCB | 单/双/三Shunt兼容为候选，不代表当前跳帽可改变功率拓扑 | [下一版板卡设计评审](hardware/boards/lks32mc071/next_revision.md) |

**放行规则：** A5未关闭的安全风险不妨碍V0.2控制板**隔离逻辑级**研究；未取得保护闭环及功率级安全证据前，不接主母线/电机。V0.2逻辑级测试必须避免MCU向**未供电且仍相连的LKS560输入**施加超允许电压。

## 10. 许可证

当前未选择开源许可证。Public 仓库不等于自动授予他人复制、修改或分发权限。确定许可证前，请不要在 README 中宣称项目采用 MIT / Apache-2.0 等许可证。

## 11. 历史进展与长期能力

本节仅保留历次记录入口，**历史“下一步”不再代表当前计划**，以第9节为准。

- A3互补PWM逻辑：[报告](tests/reports/2026-11-08_V01-A3-three-pair-complementary.md)。
- A4六步逻辑及极性修复：[实测](tests/reports/2026-11-09_V01-A4-six-step-logic.md)、[LKS560修正](tests/reports/2026-11-09_FIX-LKS560-polarity.md)、[A4后续修正](tests/reports/2026-11-11_FIX-A4-internal-requests.md)。
- A5台架各阶段的低侧、自举、高侧、交接、复位、失电、测时与构建归档统一从[证据索引](tests/reports/2026-11-15_V01-A5-progress.md)进入。
- 项目长期目标：建立可复现、可交接、可供未来自动化调用的硬件研发与验收流程，[P0-P4验证流程](docs/validation/README.md)与 A0-A5 台架测试相互独立，不替代V0.0～V1.0迭代验收。
