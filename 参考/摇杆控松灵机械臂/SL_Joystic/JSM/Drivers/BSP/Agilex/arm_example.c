/*
 * ============================================================================
 * PeachOS 时间片轮询架构 集成示例 (STM32G431KBU)
 * ============================================================================
 * 架构说明:
 *   1ms定时器中断 -> OS_IT_RUN() 置位到期任务标志
 *   主循环 PeachOSRun() -> 遍历执行到期任务(非阻塞)
 *
 * 文件组织:
 *   API_Schedule.c/h   任务表+调度器(任务以 {tick,max,status,fn} 描述)
 *   task.c/h           设备初始化 Hard_devInit + 各任务函数实现
 *   can.c/h            FDCAN1 底层驱动(已调试)      —— 原有
 *   mlx90393.c/h       二维摇杆驱动(已调试)          —— 原有
 *   agilex_arm.c/h     机械臂CAN协议层(读/写/夹爪)   —— 新增
 *   arm_joystick.c/h   摇杆控臂逻辑(X/Y平移,非阻塞状态机) —— 新增
 *   arm_example.c      本文件: 集成说明+调用示例(参考, 不参与编译也可)
 *
 * 集成步骤(共3步):
 *   1. task.c  Hard_devInit() 末尾: AgilexArm_BasicInit(); ArmJog_Init();
 *   2. task.c  新增任务函数: void Task_ArmJog(void){ ArmJog_Task(); }
 *   3. API_Schedule.c 任务表加入: {0, 10, 0, Task_ArmJog},
 *      且必须排在 Task_CanTrans 之后(同一tick内先更新摇杆滤波再读值)
 *
 * 硬件接线:
 *   FDCAN1: PA11=RX, PA12=TX  -> CAN收发器 -> 机械臂CAN口
 *   摇杆:   I2C1 (PA15=SCL, PB7=SDA), INT=PA5
 *
 * 重要: 机械臂协议要求 CAN2.0B 标准帧 / 1Mbps / DLC=8 / 大端。
 *       can.c 中 MX_FDCAN1_Init 当前为 FD 500K/2M, 若直接接机械臂,
 *       请将仲裁段波特率改为 1Mbps、帧格式改为经典CAN, 见 agilex_arm.c
 *       文件末尾的配置说明。
 * ============================================================================
 */

#include "./SYSTEM/sys/sys.h"
#include "./SYSTEM/delay/delay.h"
#include "./SYSTEM/usart/usart.h"
#include "can.h"
#include "mlx90393.h"
#include "agilex_arm.h"
#include "arm_joystick.h"

/**
 * @brief 机械臂上电初始化流程(阻塞式, 仅在调度器启动前调用)
 *        —— 已在 task.c 的 Hard_devInit() 中调用, 此处为参考副本
 */
static void arm_power_on_flow(void)
{
    /* 可选: 等待机械臂上电开始周期反馈(检测到0x2A1状态帧), 阻塞版 */
    for (uint16_t t = 0; t < 300u; t++)         /* 最多等3s */
    {
        if (AgilexArm_GetStatus()->ctrl_mode != 0xFFu) break;  /* 已收到状态帧 */
        delay_ms(10);
    }

    /* 1. 基础初始化: 清错->使能全部关节->末端V/acc->碰撞等级->进CAN模式 */
    AgilexArm_BasicInit();

    /* 2. (可选)按需修改电机参数 —— 均有独立接口, 示例: */
    /* 每个关节最大速度/角度限位: (关节1~6, 最大角deg, 最小角deg, 最大速度rad/s) */
    AgilexArm_SetJointLimit(1u,  170.0f, -170.0f, 3.0f);
    AgilexArm_SetJointLimit(2u,  135.0f, -135.0f, 3.0f);
    AgilexArm_SetJointLimit(3u,  150.0f, -150.0f, 3.0f);
    AgilexArm_SetJointLimit(4u,  150.0f, -150.0f, 3.0f);
    AgilexArm_SetJointLimit(5u,  170.0f, -170.0f, 3.0f);
    AgilexArm_SetJointLimit(6u,  360.0f, -360.0f, 3.0f);

    /* 关节最大加速度: (关节7=全部, 加速度rad/s^2) */
    AgilexArm_SetJointAccel(7u, 5.0f);

    /* 末端最大线速度/角速度/线加速度/角加速度: (m/s, rad/s, m/s^2, rad/s^2) */
    AgilexArm_SetEndVacc(0.10f, 0.50f, 0.20f, 1.00f);

    /* 六关节碰撞等级: 0~8, 0=不检测 */
    {
        uint8_t lv[6] = {3, 3, 3, 3, 2, 2};
        AgilexArm_SetCollisionLevel(lv);
    }

    /* 查询类接口示例(结果自动更新到 AgilexArm_GetStatus(), 标志位*updated=1):
       AgilexArm_QueryJointLimit(1, 1);   // 查关节1角度/速度限制 -> 0x473
       AgilexArm_QueryJointLimit(1, 2);   // 查关节1最大加速度   -> 0x47C
       AgilexArm_QueryEndVacc();          // 查末端V/acc         -> 0x478
       AgilexArm_QueryCollisionLevel();   // 查碰撞等级          -> 0x47B
     */

    /* 3. 夹爪初始化: 清错 -> 使能 -> (可选)设零点 */
    AgilexArm_GripperClearError();
    delay_ms(100);
    AgilexArm_GripperEnable(1u);
    delay_ms(100);
    /* AgilexArm_GripperSetZero();          // 需要重新标定零点时使用 */
    /* AgilexArm_GripperSetPercent(50.0f, 5.0f);    // 半开, 扭矩5N·m */
}

/**
 * @brief 非阻塞版上电流程(可选): 若不想在 Hard_devInit 中阻塞,
 *        可仿照 ArmJog_Task 的 WAIT_POSE 思路把 arm_power_on_flow
 *        也做成状态机任务。机械臂上电后本模块自然就绪:
 *        ArmJog_GetState() 从 WAIT_POSE(0) 自动变为 READY(1)
 *        即代表 CAN 反馈已通、基准位姿已捕获。
 */

/*==================== 调试观测任务示例 ====================*/

/**
 * @brief 机械臂状态打印(可加入任务表: {0, 200, 0, Task_ArmStatus})
 * @note  用于调试: 观察 CAN 反馈是否正常/摇杆控臂是否生效/故障码
 */
#if 0   /* 需要时改为独立任务加入任务表 */
void Task_ArmStatus(void)
{
    const AgilexArm_Status *st = AgilexArm_GetStatus();
    printf("jog:%d arm:%d motion:%d pose[%.1f,%.1f,%.1f] v[%.1f,%.1f] flt:0x%04X\r\n",
           ArmJog_GetState(),          /* 0=等位姿 1=正常 2=暂停保持(自动恢复) */
           st->arm_state,
           st->motion_state,
           st->pose[0], st->pose[1], st->pose[2],
           ArmJog_GetVelX(), ArmJog_GetVelY(),
           st->fault_code);
}
#endif

/**
 * @brief main 参考模板 —— 对应你的 PeachOS 框架
 */
#if 0   /* 改为1可直接编译为示例工程 */
int main(void)
{
    PeachOSRun();       /* Hard_devInit 在此函数内部首先执行,
                         * 其中已完成: FDCAN1/摇杆初始化 +
                         * 机械臂上电流程 + ArmJog_Init(),
                         * 随后进入任务轮询死循环 */
    return 0;
}
#endif

/*
 * ============================================================================
 * 任务表最终形态(API_Schedule.c)
 * ============================================================================
 * struct TaskStruct TaskST[] =
 * {
 *     {0, 5,  0, Task_Key_Detect},     // 按键检测
 *     {0, 10, 0, Task_CanTrans},       // 摇杆滤波(10ms) + 原有CAN发送
 *     {0, 10, 0, Task_ArmJog},         // 摇杆控臂: 必须在CanTrans之后
 *     {0, 15, 0, Task_RGB_Control},    // RGB指示(可用ArmJog_GetState联动)
 *     {0, 20, 0, Task_R9DataScope},    // 数据上传
 * };
 *
 * ============================================================================
 * 接口速查
 * ============================================================================
 * [运动]
 *   AgilexArm_EmergencyStop(1/0)                    急停/恢复(恢复后需重新使能)
 *   AgilexArm_SetCtrlMode(mode, move, pct)          控制模式+MOVE模式+速度%
 *   AgilexArm_SetPoseTarget(x,y,z,rx,ry,rz)         目标位姿(mm/deg)
 *   AgilexArm_SetJointTarget(deg[6])                目标关节角(deg)
 * [电机]
 *   AgilexArm_SetMotorEnable(joint,1/0)             使能(7=全部)
 *   AgilexArm_ClearJointError(joint)                清错(7=全部, 与设零点/加速度互不影响)
 *   AgilexArm_SetJointZero(joint)                   当前位置设零点
 * [参数写]
 *   AgilexArm_SetJointLimit(j, max, min, spd)       角度限位+最大速度
 *   AgilexArm_SetJointAccel(j, accel)               关节最大加速度(7=全部, 上限325.11)
 *   AgilexArm_SetEndVacc(v, w, a, wa)               末端最大线/角速度/加速度
 *   AgilexArm_SetCollisionLevel(lv[6])              碰撞防护等级(0~8)
 *   AgilexArm_SetPayload(0/1/2)                     末端负载 空载/半载/满载
 *   AgilexArm_EndVaccRestoreDefault()               末端V/acc恢复默认
 *   AgilexArm_JointLimitRestoreDefault()            关节限位恢复默认
 * [参数读]
 *   AgilexArm_QueryJointLimit(j, 1/2)               查限位/加速度
 *   AgilexArm_QueryEndVacc()                        查末端V/acc
 *   AgilexArm_QueryCollisionLevel()                 查碰撞等级
 *   AgilexArm_GetStatus()                           全部反馈缓存(位姿/关节角/
 *                                                   驱动器温度电压电流/状态位)
 *   AgilexArm_ClearPoseUpdated()                    清位姿更新标志(重同步辅助)
 * [夹爪]
 *   AgilexArm_GripperCtrl(stroke_mm, torque_Nm, en, clr)  综合控制
 *   AgilexArm_GripperSetPercent(0~100, torque)      按百分比开合(0=闭合)
 *   AgilexArm_GripperEnable(1/0)                    使能/失能
 *   AgilexArm_GripperClearError()                   清错+使能
 *   AgilexArm_GripperSetZero()                      当前位置设零点
 *   AgilexArm_SetGripperParams(pct, mm, friction)   行程系数/最大行程/摩擦系数
 * [摇杆控臂]
 *   ArmJog_Init()                                   模块复位(非阻塞)
 *   ArmJog_Task()                                   10ms任务(状态机, 非阻塞)
 *   ArmJog_GetState()                               0=等位姿 1=正常 2=暂停保持
 *   ArmJog_SetEnable(1/0)                           可选手动总开关(默认无需操作)
 *   ArmJog_SafeStop(0/1)                            安全停机(可选急停);
 *                                                   停机仅停发目标, 电机保持
 *                                                   使能, 条件恢复自动继续
 * ============================================================================
 */
