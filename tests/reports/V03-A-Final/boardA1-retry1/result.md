# A1 双通道预装载中止
基线 e50691e7 后本地 A1，HEX SHA-256 7831C31DD888FC7CC41987D8210217FD8EDF0EF02015150E8B305513121A64D9。J-Link 回读 27480 字节匹配。操作者确认物理隔离、UN/VP 两通道。COM8 115200，未发 AUTOSTART，未执行 A2。

capture1.jsonl 首次检查退出，RAW=2 为无首次故障快照。capture2.jsonl 收到 PWM 3 100 的 OK，仅表示入队。随后 STOP、MOE=0、sector=FF、无锁存。diag1.jsonl 的 STOPWHY=4，detail=0x4F79D2，按名义 48 MHz 为 108.511 ms。RTWINDOW 边界 5996，武装 4261，接收 4247。差 1735 周期约 108.475 ms，和等待时间相符，非逐次返回值计数。SAMPLEWHY=1 周期 4172，pending 或流间隔异常，不能以此认定 14 次差额同因或导致预装载超时。

motor_runtime.c 中 pending 在 apply_boundary 先撤流，MOTOR_STAGE_LATE 留待下一周期，其他失败直接 STOP_STAGE_REJECTED=7。expired 只覆盖外层。stage-asm.txt 中 0x45f2 调用，0x45fc 检查返回 2；0x3850 软件除法，0x38b2 读 CNT0，0x38bc/38c2 检查 -1500..-257，0x38c4..38c8 检查 T0。不能以整段 ISR 最大耗时代替提交点耗时。主机 test_motor_runtime.c 替身直接返回 APPLIED。

下一步建议仅在 MOE=0 条件下锁存首次迟到的入口及提交 CNT0、同次 IF0、迟到原因与累计次数，复测到 PWM 预装载为止。不得放宽 -256 或清除新 T0 强行提交。若证实计算超窗，在前台预算比较值和桥臂映射，原位保留实时安全检查。禁止自动重试。原始数据限本地，发布前剔除序列号、路径、回读固件。
