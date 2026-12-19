# 电机状态机

> **Target V1.0 状态机设计。** 下述包含未来状态，不能直接作为当前 Runtime 状态编码或功能验收。

## 1. 状态流

~~~text
INIT -> IDLE -> PRECHECK -> ROTOR_DETECTION
                              |
                 +------------+-------------+
                 |                          |
              STATIONARY                  MOVING
                 |                          |
             ALIGN / IPD              FLYING_START_CHECK
                 |                          |
                 v                          v
             OPEN_LOOP_ACCEL <--------- SYNC_CANDIDATE
                 |
          BEMF_VALIDATION
                 |
          CLOSED_LOOP_RUN
                 |
             STOPPING
                 |
               IDLE

Any state -- unrecoverable fault --> FAULT
~~~

## 2. 状态定义
- INIT：外设初始化，PWM 保持安全关闭。
- IDLE：等待启动命令。
- PRECHECK：检查母线、电流偏置、故障输入和参数有效性。
- ROTOR_DETECTION：判断静止、同向旋转或反向旋转。
- ALIGN：静止转子预定位。
- IPD：可选脉冲式初始位置检测。
- OPEN_LOOP_ACCEL：按受控频率/换相周期斜坡强制换相。
- FLYING_START_CHECK：验证 BEMF 连续性、方向和转速是否可接管。
- BEMF_VALIDATION：验证过零序列与开环扇区/相位关系。
- CLOSED_LOOP_RUN：BEMF 同步换相和速度闭环。
- STOPPING：受控停止并关闭驱动。
- FAULT：按故障等级锁存或等待恢复条件。

## 3. 转换约束
- 未通过 PRECHECK 不得启动 PWM。
- ALIGN/IPD/Open-loop 期间仍受硬件逐波过流保护约束。
- BEMF 未连续有效前不得切换到闭环换相。
- 方向不一致时不得直接接管。
- 方向切换必须走安全停止流程，除非未来单独设计并验证动态反转策略。
- FAULT 清除必须检查故障原因已消失。
- 启动重试次数有限，禁止在堵转状态无限重复冲击。

## 4. V0.3.0-dev 现行 Runtime 编码（motor_runtime.h）

| 编码 | 状态 |
|---:|---|
| 0 | MOTOR_INIT |
| 1 | MOTOR_IDLE |
| 2 | MOTOR_STARTUP |
| 3 | MOTOR_RUN |
| 4 | MOTOR_STOP |
| 5 | MOTOR_FAULT |
| 6 | MOTOR_FIXED_SECTOR |
| 7 | MOTOR_ALIGN |
| 8 | MOTOR_OPEN_LOOP |
| 9 | MOTOR_AUTO_ALIGN |
| 10 | MOTOR_AUTO_OPEN |
| 11 | MOTOR_RAMP_UP |
| 12 | MOTOR_OPEN_LOOP_READY |

自动启动离线流程为固定占空比 ALIGN → AUTO_OPEN → RAMP_UP → OPEN_LOOP_READY。READY 仅代表达到目标指令频率，并非实际转速或转子同步，更不代表无感闭环。有效匹配标定电流、STOP、保护及超时等门禁继续适用，正式输出资格未完成。详细进度与参数见 [V0.3 总计划](../../tests/test_cases/V03-PLAN-000-workplan.md)。
