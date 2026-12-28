# RT-02B-R2 dma02 停机回归

16 kHz 外部 OC，COM8。基线 95ad34fd 加 R2 STATUS 分段候选，镜像 SHA-256 90EF190FF653DC2B809E89E5FD58CE654D6AA0EF38A464956110FC975D794411。[构建](../build-16.log)、[烧录](jlink-public.log)、[回读](readback.bin)与 HEX 数据逐地址核验 23152 字节一致。

[首窗口](first.jsonl)确认 IDLE、MOE=0。[原始矩阵](matrix.jsonl)含 TEXT、BASIC、OFF、QUERY 各三轮及主动 STOP。[逐窗 CSV](windows.csv)由 tools/automation/analyze_pwm.py 生成。12 窗累计 129.861 s，T0 和武装均 2092793，及时接纳 2092792，约 16115.6 次/s。24 个端点武装减接纳均为 0 或 1，端点在途净差为 1。窗口过期、武装迟到、timing_faults 增量全零。

STOP 应答 OK、reason=1。两次载波和 MOE 均为零，无故障锁存。PWM IRQ、ADC IRQ 和样本累计均为 3187070，计数冻结。[RAM 只读](watch-public.log)中 overrun.valid=0，ADC 完成 3187070，完整配置和通道写入各 1 次。PWM、ADC 函数内部最大 1166、987 ticks，前台最大轮询间隔 32860 ticks。首次触发使能余量 587 ticks。上述数据不能确定完整 ISR 最小余量。

dma01 在 BASIC-1 后出现调度超期，dma02 本轮未复现。矩阵停机前 STATUS 331 次中 281 次 BUSY，50 次有效。错相重试拉长查询间隔。BASIC 三次模式区间累计约 13.13 s，仅捕获 12 帧，按各窗口内部序号合计缺 160。未验证满额遥测负载，不能推断调度超期根因已消除。T02 BLOCKED。
