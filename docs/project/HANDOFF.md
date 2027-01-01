# 最新交接 · 16 kHz 隔离输出

上轮 [V0.3-A 报告](../../tests/reports/V03-A/review.md) 对应固件 `f77aa8ac`。离线回归通过。尚未收到本轮本地改动或实板结果。先检查本地差异，已有修复只审增量。

## 当前任务

1. 追踪 [board_trial()](../../firmware/board/lks_evb_mvpowpre/board_init.c)、[board_trial_live()](../../firmware/board/lks_evb_mvpowpre/board_trial.h)、[request_start() 和 sample_usable()](../../firmware/application/motor_runtime.c) 及 [take_outputs()](../../firmware/platform/lks32mc071/lks_protection.c)。当前空记录阻断两版，隔离版还依赖功率标定。
2. 在可确认无母线、驱动及电机物理隔离的范围内，使逻辑测试与功率标定解耦。保留原码与时序检查、显式启动、限时、STOP、FAIL 和失效关断。不能确认隔离时保持禁能。禁止伪造标定、常真联锁或让正式版接受隔离资格。
3. 复用正式换相和斜坡。核对 100‰ 起点与采样窗口，检查 1 ms 斜坡计算的关中断范围。实机参数未定，禁止沿用 Mock 数值放行。

## 交付和停止条件

- 用完整启动路径覆盖允许、拒绝及故障退出，验证不自动重开。报告两种 16 kHz 镜像、哈希、操作顺序、尚缺的实物条件。缺少有效联锁时指出具体信号缺口。
- 下一次获准的隔离台架只补新版接管、不同载波相位下相邻换相、斜坡与退出行为。沿用 [已验证范围](VERIFIED.md)。
- 24 V 首转仍需落实真实快速关断源、限时、门极互锁、电流换算与参数边界。此处仅交接离线工作，烧录、上电和电机激励须另行授权。

下次交接覆盖本页，保留基线、已完成、未同步、下一动作及未放行项。历史查 Git。
