# 自动化工具

## T01 时序诊断（历史版本）

> **当前 RT-01R 源码注意**：下列 T01 和 RT-01 的老构建目录、版本条件为历史记录；同名脚本已更新，当前构建请使用页末 RT-01R 说明，不能将旧目录 HEX 当作最新固件。

下列命令从工程根目录执行。构建和分析可离线运行。串口采集只在另行获得实板授权、已烧录对应诊断版且确认为 IDLE 后手动运行。工具没有烧录、启动、清故障或功率控制命令。

```powershell
.\tools\automation\build_t01_trace.ps1 -UV4 E:\embedded_designer\keil\UV4\UV4.exe
$d = 'tests\reports\2026-12-14_V03-T01'
python -B tools/automation/analyze_t01.py "$d/timing.log" "$d/idle-214154.log" "$d/stream-214241.log"
python -B tests/unit/test_t01_trace.py
```

脚本临时生成同目录 Keil 配置。默认只给 Motor Control 增加 MOTOR_TIMING_TRACE，输出到 ObjectsT01Trace02 和 ListingsT01Trace02。加 -NoTrace 构建无探针 lock01，输出到 ObjectsT01Lock01 和 ListingsT01Lock01，不提供 ARMTRACE 和 ARMWINDOW。日志在各自输出目录的 trace-build.log。原工程配置和历史镜像保留。

另行批准后，使用以下命令采集并导出。采集默认核对历史 trace01，复测 trace02 时显式传入 -Version trace02 并更换输出文件名。每次使用新文件名，串口必须空闲。

```powershell
.\tools\automation\capture_t01.ps1 -Port COM8 -Output "$d/trace01.jsonl" -Samples 40
python -B tools/automation/analyze_t01.py "$d/trace01.jsonl" | Set-Content "$d/trace01.csv" -Encoding utf8
```

采集全程复用一个 115200 8N1 会话。检查版本、IDLE、MOE、运行和锁存状态，结束保留 TEXT 并释放端口。JSONL 保存 UTC 请求时间、端口、指令和原始回复字节的 Base64。Samples 是查询次数，非异常次数。NO TRACE 表示尚无记录或复制时碰到新记录。依次查询 ARMTRACE、ARMWINDOW，后者读取前者固定的副本。仅保存最近一次原因 3/4，序号间隔显示未观测记录数。不要把查询数当作异常率分母。

每行 4 个十六进制字段。TR0 和 TR3 为同一序号、cycle、原因、条件。TR1 为入口、武装前、武装后 SysTick 以及已完成 PWM IRQ 数。TR2 为三个有符号 CNT0 和异常路径读取的 ADC IF。TRP、TRS、TRA 分别是 Protection_Process 内部、状态任务后半段和 ADC ISR 的窗口，字段为起止时间戳、打包的 CNT0（低 16 位起点，高 16 位终点）、结束时已完成 PWM IRQ 数。时间戳低 24 位为递减 SysTick，位 31 表示 PWM 时钟可读，位 30 表示观察时 T0 已挂起。

CSV 中 flags 的 1 表示武装后 CNT0 非负，2 表示新边界，3 表示两者同时成立，4 表示前两项均假且周期超时，8 表示武装返回失败。遵守原短路顺序。entry_to_arm 和 arm_ticks 为 SysTick 差值。每个窗口的 age 以已完成 PWM IRQ 数计，gap 是窗口结束到本次入口的时间差，仅对近期窗口给出。duration、gap 取模 2^24，单位为内核 ticks。优先看 age=0 且 pending_in=0、pending_out=1 的跨界记录。若进入时已挂起，该窗口可能增加延迟，不能单独归因。窗口打点位于临界区或 ISR 内侧，未覆盖函数序言、临界区进出及异常返回的全部开销。

phase 为假设 T0 未丢失时的名义相位，按 cycle × 4801 mod 48000 计算。仅在共享周期原点、未回卷且未重启的捕获间合并。标准错误输出原因 4 的最短覆盖弧。原始日志保留作复核依据。


## 其他接口约定

先用人工流程跑通第一套参考案例，再按实际需要实现 build / flash / capture / report 接口。

| 接口 | 未来输入 | 未来输出 |
|---|---|---|
| build | 固件提交、工具链版本、目标、测试宏/配置 | 产物、校验值、构建日志、退出状态 |
| flash | 板卡标识、构建产物、下载器配置、人工供电确认 | 下载/校验结果、工具日志 |
| capture | 用例 ID、Board Profile 版本、仪器/通道/探头/触发配置、单位和采集条件 | 原始波形/CSV/日志、截图、仪器设置、时间戳 |
| report | 执行 ID、用例版本、板卡/固件版本、实测值、判据及证据引用 | PASS/FAIL/BLOCKED、缺项、不确定性和报告位置 |

共同保留操作者、时间、前置条件、停止原因和错误信息；失败或超时不得继续进入下一危险步骤。接口不得自动跳过接线、首次上电或功率测试的人工安全门禁；判据缺失时返回 BLOCKED，不能猜测 PASS。未来机器格式以成熟人工记录为基础再定，本次不冻结 schema。

### lock01 停机回归

经单独授权后，使用 capture_t01.ps1 的 -Version lock01 分支。固定执行 7 个短窗口及 BASIC、TEXT 两个长窗口，忽略 -Samples，结束保持 TEXT。仅切换遥测，不发电机操作。复算已有数据无需打开串口。

```powershell
$d='tests/reports/2026-12-14_V03-T01'
python -B tools/automation/compare_t01_idle.py $d "$d/lock01-run1/idle.jsonl"
```

输出 CSV 和按原版模式时长加权的速率。STATUS 的 count 是采样完成处理次数，不表示有效电流帧数。

### lock01 控制变量对照

在停机实板授权范围内，capture_t01.ps1 增加 -Version lock01 -Contrast 可执行三轮 TEXT、QUERY、SLOW、OFF、BASIC，忽略 -Samples。结束设定 TEXT、RATE 20、STREAM 0。指定全新 -Output JSONL 文件。仅离线复算用以下命令，在数据旁重新生成同名 CSV、SVG。

```powershell
python -B tools/automation/contrast_t01.py tests/reports/2026-12-14_V03-T01/lock01-contrast/rounds.jsonl
```

fps 表示异常数/秒，frames 统计 JustFloat 帧尾，非电流有效帧。每窗仅取后读的最近异常。RTSTATS 为累计峰值。

### trace02 停机配对

授权后 capture_t01.ps1 的 -Version trace02 -Contrast -Samples 16 分支使用单串口会话交替安排 16 对 TEXT/OFF。指定全新输出路径。复算命令如下，重写同名 CSV、SVG，不改原始 JSONL。

```powershell
python -B tools/automation/trace_pairs.py tests/reports/2026-12-14_V03-T01/trace02-contrast/pairs.jsonl
```

margin_ms 是由 RTSTATS 插值的事件距最近窗口边界时间，负值表示在窗外。usable 要求余量大于 20 ms 且未重复。lock01 的 contrast_t01.py 也给出距起止两端的估计量，估算依赖周期计数连续性。

## RT-01 离线构建（历史版本）

f5c42aba 当时的脚本：-NoTrace 生成 ObjectsRT01DMA，额外添加 -IrqTx 生成 ObjectsRT01IRQ；未传 -NoTrace 则输出 ObjectsRT01Trace。以下参数在当前 RT-01R 源码下会生成新的 RT01R 目录，并不重建该历史固件。

```powershell
.\tools\automation\build_t01_trace.ps1 -UV4 E:\embedded_designer\keil\UV4\UV4.exe -NoTrace
.\tools\automation\build_t01_trace.ps1 -UV4 E:\embedded_designer\keil\UV4\UV4.exe -NoTrace -IrqTx
```

## RT-01 dma01 停机复核

另行授权后 capture_t01.ps1 使用 -Version dma01 和全新 -Output 路径，复用 lock01 窗口。STATUS、SAMPLEWHY 遇 BUSY 保留每次回复，最多共查询 5 次。离线复算命令如下，在第二份输入旁输出同名 CSV。内部序号缺口按窗口统计。

```powershell
python -B tools/automation/compare_rt01.py tests/reports/2026-12-14_V03-T01/lock01-run1/idle.jsonl tests/reports/2026-12-16_RT-01-dma01/idle.jsonl
```

## RT-01R 离线构建（当前脚本）

基于 RT-01R 审核基线 17c61a5，原工程 `Motor Control`，脚本只构建，不连接目标、不下载、不复位。所有目录位于 `firmware/projects/keil/lks32mc071/`；构建日志为对应 Objects 目录的 `trace-build.log`。

| 参数 | 宏 | Objects / Listings | VERSION 中的标识 |
|---|---|---|---|
| -NoTrace | 无专项宏 | ObjectsRT01RDMA / ListingsRT01RDMA | V03-RT01R-dma01 |
| -NoTrace -IrqTx | RT01_TX_IRQ | ObjectsRT01RIRQ / ListingsRT01RIRQ | V03-RT01R-irq01 |
| 默认 | MOTOR_TIMING_TRACE | ObjectsRT01RTrace / ListingsRT01RTrace | V03-RT01R-trace01 |

```powershell
.\tools\automation\build_t01_trace.ps1 -UV4 E:\embedded_designer\keil\UV4\UV4.exe -NoTrace
.\tools\automation\build_t01_trace.ps1 -UV4 E:\embedded_designer\keil\UV4\UV4.exe -NoTrace -IrqTx
.\tools\automation\build_t01_trace.ps1 -UV4 E:\embedded_designer\keil\UV4\UV4.exe
```

核对对应 `MotorControl.hex` 的 SHA-256 和报告中的构建身份，不能从历史输出目录选取 HEX。源代码变化、工具链变化或注释影响调试信息时，须以实际构建和指纹为准。历史构建摘要见 [RT-01R 报告](../../tests/reports/2026-12-16_RT-01.md#rt-01r-离线审查--2026-12-18)。

### RT-01R 停机对照（待授权）

采集脚本仍保留老版本检查。当前停机对照使用 `-Version r_dma01` 配合全新 Output 路径；跟踪配对使用 `-Version r_trace01 -Contrast`。脚本仅允许已获授权、已确认镜像版本、IDLE、MOE=0 的板上只读/诊断采集。不得将下列参数视为烧录或上电授权。只比较同类窗口，区分探针开销。

离线复算（以下新文件名是示意，须替换为实际采集文件；未产生前不得认为有新证据）：

```powershell
$newIdle = '实际新 idle.jsonl 路径'
$newPairs = '实际新 pairs.jsonl 路径'
python -B tools/automation/compare_rt01.py tests/reports/2026-12-16_RT-01-dma01/idle.jsonl $newIdle --rt01r
python -B tools/automation/trace_pairs.py $newPairs --rt01r
python -B tests/unit/compare_rt01r.py
```

最后一项需本地 Git 可访问 f5c42aba，且具备脚本所需 host 编译环境。它仅比较静态寄存器解码，不证明异步 FAIL 时序或全局最长屏蔽。停止对照和实机功率准入分别判定；T02 仍 BLOCKED。
