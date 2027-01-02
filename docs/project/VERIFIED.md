# 验证成果与复用边界

排实验前先查对应行。确认板卡、配置、代码路径和要证明的行为是否一致。只有变化影响原结论或证据缺失时补测。出现反例时保留旧记录并说明失效范围。

| 编号 | 证据与结论 | 不能据此推断 |
|---|---|---|
| V01 | [M2 P2 实板](../../tests/reports/2026-11-18_M2-RTT-evidence.md) 外部 OC 注入，六路逐路关断、保持和恢复按报告范围通过 | 新版连续换相瞬态、实际 MOS 栅源电压或真实过流阈值 |
| V02 | [分相隔离记录](../../tests/test_cases/V02-PLAN-000-workplan.md) U 经 OPA2/CMP1/FAIL1，V、W 分别经 OPA1、OPA0 接 CMP0/FAIL0 | CMP0 用于 BEMF 时仍有三相同步覆盖 |
| V03 | [M3 禁能重采](../../tests/reports/V03-M3-ALIGN.md) 24 V、断开电机，每相 32 点，U/V/W 均值约 5.97/5.88/5.84 码。排除供电不明批次 | 有符号增益、方向或真实安培阈值 |
| V04 | [V0.3 M2 A2/B4](../../tests/reports/2026-12-12_V03-M2-offline.md) 隔离限时和扇区 3 两路撤销有实板记录 | 新固件已绑定独立限时、全扇区快速保护有效 |
| V05 | [RT-02B R2](../../tests/reports/RT-02B/R2/status/board16/review.md) 16 kHz 固定相禁能持续采样 | 换相时的完整 ISR 余量或带电采样精度 |
| V06 | [相邻换相 Mock](../../tests/reports/Adjacent/host16.log) 和 [寄存器 Mock](../../tests/reports/Adjacent/io.log) 覆盖相邻映射和中途 STOP/FAIL | 37 ticks 为注入值，不能作实际引脚延迟 |
| V07 | [V0.3-A](../../tests/reports/V03-A/review.md) 斜坡、标定接口、接管回退离线验证，三个镜像构建通过 | 实际启动获准、成功出波或电机已转 |
| V08 | [历史 CBC 隔离记录](../../tests/test_cases/V02-PLAN-000-workplan.md) 仅复用对应配置中的截断和锁存行为 | R69 前端可作可靠逐波调节或严重过流保护 |
| V09 | [LogicOnly 收尾](../../tests/reports/V03-A-Logic/review.md) 16 kHz 未标定原码启动、故障退出及双版接管 Mock，双频主机回归，两个 16 kHz 构建通过 | 无实物隔离证明、带电采样或六路波形，不能上电 |
| V10 | [正式运行增量](../../tests/reports/V03-Run/review.md) 双频主机、16 kHz 隔离斜坡 6 次相邻换相、限时读回 Mock、三份 Keil 构建 | 无六路实测、长窗截止或实际电流证明 |
| V11 | [运行整改 R1](../../tests/reports/V03-Run-R1/review.md) 16 kHz 两版构建、启动时序、关断失败保留截止及锁存回归 | 离线模拟。连续换相与独立截止动作均待实测 |
| V12 | [A 阶段收尾](../../tests/reports/V03-A-Final/review.md) 16 kHz 正式/A1/A2 构建、六脚关断与回退 Mock、10 个隔离场景通过 | 不能证明实际引脚无毛刺或截止动作。A1、A2 待授权实测 |

尚未实测的首转相关项目见 [交接](HANDOFF.md)。后续更新写明证据路径、硬件状态、固件基线与适用范围。

[实板增量](../../tests/reports/V03-A-Final/cloud-review.md) 仅证实 A1 预装载超时及 Stage1 提交点过晚，未验证旋转、连续换相或 A2。
