# V0.3-A · A1 预装载超时，暂停 A2

基线 e50691e7 有条件通过。[总控审核问题](../../tests/reports/V03-A-Final/cloud-review.md)。先看[接线、镜像与操作卡](../../tests/reports/V03-A-Final/review.md)。操作者确认隔离及 UN/VP 两通道，A1 烧录回读通过。PWM 3 100 入队后 STOP_STAGE_TIMEOUT，未发 AUTOSTART，MOE=0。A2 未执行。见[A1 诊断](../../tests/reports/V03-A-Final/boardA1-retry1/result.md)。[Stage1 单次诊断](../../tests/reports/V03-A-Final/stage1/result.md) 确认 1640 次均计数过晚，ADC 无异常。当前板上为拒绝启动的 Stage1，STOP、MOE=0。预计算只是备选，待总控裁决首次预装载时序，禁止直接重试。严禁接功率级。异常即停，保留现场，禁止自动重试。软件停止不算 A2 通过。

T02 BLOCKED。下一阶段先开环首转，再稳定启动，再 CMP0 接管。正式 power 缺实测三相换算、真实快速跳闸及互锁、允许电流和能量时限。不恢复历史专项，不用未验证 R69 代替保护。需要更长时间才评估 B07。保留既有 RTE 修改。
