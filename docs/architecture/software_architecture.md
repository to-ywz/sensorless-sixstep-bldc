# 软件架构与接口边界

现行增量见[正式运行收敛](../../tests/reports/V03-Run-R1/review.md)。优先完成正式开环首转。隔离版复用运行链，由操作者管理物理条件。TIMER0/CLU0→FAIL0 独立限时和 CMP1→FAIL1 快速关断并用待实测。正式功率版仍禁能，以下既有阶段记录按原范围继承。

## 首转路线与证据继承

V0.3-A 输出接管、标定和电压启动集成 → B 低能量开环首转 → C 启动加速调试 → D 真实 BEMF 观测与过零 → E 闭环接管及持续运行。历史验证按配置与覆盖范围继承，仅增量验证变化部分。开环可独立运行。预定位缓升、保持后由 TIMER1 强拖，频率和占空比独立设定并线性增加，按开环目标保持时间或 BEMF 接管条件退出，始终受独立试验上限约束。16 kHz 是唯一现行开发载波，未经明确要求不恢复 10 kHz。启动曲线与调试安全截止分别管理，超出独立截止能力拒绝运行，不压缩曲线或用 CPU 续期。模型只用于初估，实流、占空比和加速参数按实测整定。首次运行要求可靠快速关断、锁存和人工复位。R69/C7/CE2 实测留待安全运行后。ST 多段启动、电流模式、DAC 参考、峰值调节与严重故障分离、CBC、IPD 和高速优化均后置。


## V0.3 正式架构约束

V0.3 正式换相只允许相邻扇区保持公共桥臂，先退出再进入。禁止正常换相全桥关一周期、撤 MOE、停载波、重新授权或等待 ADC。STOP、FAIL、紧急停机仍全关。COMM-01 全关方案仅作历史证据。未经总控重新批准不得恢复被否决路径。

定位后 TIMER1 唯一执行强拖与加速换相，CMP0 观察浮空相，连续有效沿接管后仅按过零推算半扇区延时，丢沿或超期停机。MCPWM 16 kHz 持续触发 ADC，按实际回流相归属，歧义帧无效且限流保留。Protection 独占许可与锁存，CMP1/R69/OPA3 仅 CBC 候选，UART DMA 非阻塞，前台负责参数、状态与诊断。


## 1. 分层职责

### Application
用户命令、目标速度、方向请求、参数装载、诊断输出和产品级接口。

### Motor Core
状态机、运行模式、启动流程协调、换相流程协调、故障状态协调。不得包含芯片寄存器访问。

### Algorithm
- startup：ALIGN、IPD、open-loop ramp、flying start。
- commutation：六步扇区和换相调度。
- bemf：过零检测、滤波、消隐和去磁判定。
- estimator：速度和方向估算。
- control：速度 PI、斜坡、限幅。
- protection：软件故障检测和恢复管理。

### Board
当前功率板的引脚映射、采样转换系数、比较器配置、驱动器使能极性和硬件能力声明。

### Platform
LKS32MC071 的 MCPWM、ADC、CMP、Timer、GPIO、IRQ、Watchdog 等外设适配。

## 2. 依赖规则

~~~text
Application -> Motor Core -> Algorithm Interfaces
                         -> Board Interfaces
Board -> Platform
Platform -> MCU SDK / Registers
~~~

Algorithm 不得依赖 Platform 头文件或寄存器定义。Platform 不得包含电机策略。

## 3. 建议接口（概念层，非最终 API）
- pwm_apply_sector(sector, duty, mode)
- pwm_output_enable(enable)
- pwm_force_safe_state()
- adc_get_phase_voltage(phase)
- adc_get_bus_voltage()
- adc_get_current()
- timer_get_timestamp()
- comparator_get_fault_status()
- board_get_motor_parameters()
- board_get_sensing_parameters()

实际接口在 V0.0 硬件审计和 V0.1 驱动设计后冻结。

## 4. 参数分组
- Board Config：PWM 极性、死区、ADC 通道、比例、偏置、CMP 阈值。
- Motor Config：极对数、相序、方向、电机电气参数、允许电流和速度。
- Algorithm Config：ALIGN 时间、IPD 参数、加速曲线、消隐、滤波、PI 参数。
- Protection Config：阈值、滞回、延时、重试次数。

所有参数必须标注单位、有效范围、来源和是否已实测。

## 5. ISR 与主循环边界
- PWM 更新、CMP 故障、关键时间戳捕获可由 ISR 完成。
- ISR 只做有界、确定性工作；复杂策略放到可控调度上下文。
- 对跨 ISR / 主循环共享的计数器和结构体，明确原子访问策略。
- 故障关断不依赖软件事件队列或主循环轮询。
