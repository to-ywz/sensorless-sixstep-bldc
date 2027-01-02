# Stage1 仅预装载 · 已停机

e50691e7 后本地诊断镜像 V03-PWM16K-a1-stage1。build_t01_trace.ps1 -NoTrace -LogicOnly -StageProbe。见 ../Stage1.log，HEX SHA256 AB769AFCFB7BB059A09675694A8EC216EE9D90A5F2AF50FB6D9AD029B10ABCFE，verify.log 回读 23904 字节匹配。仅该镜像拒绝 request_start，链接器移除 Protection_RequestRun。COM8 115200 capture.jsonl 为 UTC 和原始 Base64。J-Link 日志、脚本及回读二进制仅本地留存。

PWM 3 100 单次入队，STOPWHY 4，0x4B1B18 / 48000 = 102.5445 ms。STAGEWHY 六步预装载 0 成功，过早 0，晚 1640，窗口内新 T0 0。首次事件读取 CNT0=-1399，检查点 -130，同次 IF0=0x38FE，bit0=0。两读数相差 1269 ticks（名义 26.44 µs），首次超出 -256 边界 126 ticks。拒绝范围 -200..+677。按计数优先分类，不代表每次 IF0 均清零。5899 边界减 4259 武装正好等于 1640，接收 4259，无采样异常。末态 STOP、MOE=0、无锁存，未发启动命令，A1 波形及 A2 均未执行。

仅证明诊断版检查点过迟。探针改变代码布局，不能反推原版精确耗时或除法独占耗时。原 A1 同类超时另见 ../boardA1-retry1/result.md。建议仅将宽度除法与扇区 IO 编码前移至入队前，保留提交时真实 STOP、FAIL、MOE、CMP、载波、CNT0 与 IF0 检查，保持 -256 不变。先复测停机预装载，不自动重试。
