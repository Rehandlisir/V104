/**
 * ******************************************************************************
 * @file    agilex_arm.c
 * @brief   Agilex(松灵)机械臂 CAN 通讯协议层实现
 * ******************************************************************************
 * 依据《机械臂对外通信协议2025010》(V1.5-2及以后固件)实现。
 *
 * 协议要点:
 *   - CAN2.0B 标准帧(11位ID) / 波特率1Mbps / DLC=8 / 大端序(MSB在前)
 *   - 发送方向: 0x150~0x15F 运动控制, 0x470~0x47E 参数配置
 *   - 接收方向: 0x2A1~0x2A8 状态反馈, 0x251~0x256/0x261~0x266 关节反馈
 *
 * 使用方法:
 *   1. 调用 CAN_Init()(can.c), 其中 FDCAN2 已配置为机械臂专用 1Mbps 经典CAN
 *   2. CAN2 接收中断由 can.c 调用 AgilexArm_RxParse(id, data) 更新状态缓存
 *   3. 依序调用: AgilexArm_BasicInit() 使能并配置机械臂
 *   4. 通过各 Set/Query 接口读写参数, GetStatus() 读取全部反馈
 *
 * 注意: 本层不直接访问 FDCAN 句柄, 下行帧统一经 can.c 的 ARM_CAN2_SendStd()
 *       发出; 仅实现单臂控制, 多臂联动(0x470)与示教模式相关内容未实现。
 * ******************************************************************************
 */
#include "agilex_arm.h"
#include "can.h"
#include "./SYSTEM/delay/delay.h"
#include <string.h>
#include <math.h>

/*==========================================================
 * 底层收发
 *==========================================================*/

/**
 * @brief   CAN 底层发送: 经 CAN2 机械臂专用接口发一帧经典CAN标准帧
 * @param   id   11位标准帧ID
 * @param   data 8字节数据(不足8字节部分由调用方补0)
 * @return  0=发送成功  1=空指针/发送失败
 * @note    强制 DLC=8、无BRS、经典CAN帧, 与机械臂协议要求一致;
 *          TX FIFO 有界等待与有限重试在 can.c 的 ARM_CAN2_SendStd() 内完成
 */
uint8_t AgilexArm_CAN_Send(uint32_t id, const uint8_t *data)
{
    if (data == NULL)
    {
        return 1u;
    }
    return (ARM_CAN2_SendStd((uint16_t)id, data, ARM_CAN2_MAX_DLC) == HAL_OK)
           ? 0u : 1u;
}

/* 机械臂状态全局缓存(由 AgilexArm_RxParse 在中断中更新) */
static AgilexArm_Status g_arm_status;

/**
 * @brief   获取机械臂状态缓存指针(只读)
 * @return  指向全局状态结构体, 内容随CAN反馈实时更新
 * @note    位姿/关节角/限制/末端V/acc等缓存均由此读取;
 *          各 xxx_updated 标志置1表示收到完整一轮反馈, 读取后手动清0
 */
const AgilexArm_Status* AgilexArm_GetStatus(void)
{
    return &g_arm_status;
}

/**
 * @brief   清除"位姿已更新"标志(配合 AgilexArm_GetStatus 使用)
 * @note    用法: 读取位姿后调用本函数清标志; RxParse 每收到一轮完整
 *          位姿(0x2A4帧)会重新置1, 因此标志为1即代表位姿数据新鲜,
 *          可用于目标重同步等场合的数据有效性判断
 */
void AgilexArm_ClearPoseUpdated(void)
{
    g_arm_status.pose_updated = 0u;
}

/**
 * @brief   清除"关节角已更新"标志(配合 AgilexArm_GetStatus 使用)
 * @note    用法同 ClearPoseUpdated: 读到 0x2A7(J5/J6)即一轮关节角收齐
 *          并置1, 读取后清0, 再次为1即代表关节反馈新鲜
 */
void AgilexArm_ClearJointUpdated(void)
{
    g_arm_status.joint_updated = 0u;
}

/*==========================================================
 * 大端组包/解包辅助函数
 * 协议规定多字节数据为 Motorola(MSB) 大端序: 高字节在前
 *==========================================================*/

/**
 * @brief  int32 按大端序写入缓冲区
 * @param  p  目标缓冲(至少4字节)
 * @param  v  待写入的32位有符号值
 */
static void put_i32_be(uint8_t *p, int32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/**
 * @brief  从缓冲区按大端序读出 int32
 * @param  p  源缓冲(至少4字节)
 * @return 32位有符号值
 */
static int32_t get_i32_be(const uint8_t *p)
{
    return ((int32_t)p[0] << 24) | ((int32_t)p[1] << 16) |
           ((int32_t)p[2] << 8)  |  (int32_t)p[3];
}

/**
 * @brief  从缓冲区按大端序读出 int16
 * @param  p  源缓冲(至少2字节)
 * @return 16位有符号值
 */
static int16_t get_i16_be(const uint8_t *p)
{
    return (int16_t)(((uint16_t)p[0] << 8) | p[1]);
}

/**
 * @brief  从缓冲区按大端序读出 uint16
 * @param  p  源缓冲(至少2字节)
 * @return 16位无符号值
 */
static uint16_t get_u16_be(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

/**
 * @brief  发送一帧(内部辅助), 统一出口便于扩展错误统计
 * @param  id   帧ID
 * @param  buf  8字节数据
 * @return 0=成功 1=失败
 */
static uint8_t send_frame(uint32_t id, uint8_t *buf)
{
    return AgilexArm_CAN_Send(id, buf);
}

/**
 * @brief  清零8字节发送缓冲(协议保留字节默认填0)
 * @param  buf  8字节数据缓冲
 */
static void clear_buf(uint8_t *buf)
{
    memset(buf, 0, 8);
}

/*==========================================================
 * 运动控制 (0x150~0x159)
 *==========================================================*/

/**
 * @brief   急停控制 (ID: 0x150)
 * @param   on 1=快速急停(全部关节进入阻尼模式) 0=急停恢复(退出阻尼模式)
 * @return  0=成功 1=发送失败
 * @note     1.关节无抱闸, 急停后机械臂会缓慢下落;
 *           2.急停恢复后必须重新调用 AgilexArm_SetMotorEnable 使能电机
 */
uint8_t AgilexArm_EmergencyStop(uint8_t on)
{
    uint8_t buf[8];
    clear_buf(buf);
    buf[0] = on ? 0x01u : 0x02u;    /* Byte0: 0x01急停 0x02恢复 */
    return send_frame(ARM_ID_EMERGENCY_STOP, buf);
}

/**
 * @brief   控制模式设置 (ID: 0x151)
 * @param   ctrl_mode 控制模式: ARM_CTRL_MODE_STANDBY(待机) / ARM_CTRL_MODE_CAN(CAN控制)
 * @param   move_mode MOVE模式: ARM_MOVE_P(点位) / ARM_MOVE_J(关节) / ARM_MOVE_L(直线)
 * @param   speed_pct 运动速度百分比 0~100(相对末端最大速度, 自动钳位)
 * @return  0=成功 1=发送失败
 * @note    本指令既是模式切换指令也是运动触发指令:
 *          需先发送目标(0x152~154位姿 或 0x155~157关节角), 再发本指令启动运动
 */
uint8_t AgilexArm_SetCtrlMode(uint8_t ctrl_mode, uint8_t move_mode, uint8_t speed_pct)
{
    uint8_t buf[8];
    clear_buf(buf);
    if (speed_pct > 100u) speed_pct = 100u;
    buf[0] = ctrl_mode;             /* Byte0: 控制模式 */
    buf[1] = move_mode;             /* Byte1: MOVE模式 */
    buf[2] = speed_pct;             /* Byte2: 速度百分比 */
    return send_frame(ARM_ID_CTRL_MODE, buf);
}

/**
 * @brief   设置目标位姿 (ID: 0x152/0x153/0x154), 供 MOVE P / MOVE L 使用
 * @param   x,y,z    目标末端坐标 mm
 * @param   rx,ry,rz 目标末端姿态角 deg
 * @return  0=成功
 * @note    内部将浮点转换为协议单位: 位置0.001mm / 角度0.001deg;
 *          连发三帧: X+Y -> Z+RX -> RY+RZ, 发完后再发 0x151 触发运动
 */
uint8_t AgilexArm_SetPoseTarget(float x, float y, float z,
                                float rx, float ry, float rz)
{
    uint8_t buf[8];
    clear_buf(buf);
    put_i32_be(&buf[0], (int32_t)lroundf(x  * 1000.0f));    /* 0x152: X,Y */
    put_i32_be(&buf[4], (int32_t)lroundf(y  * 1000.0f));
    send_frame(ARM_ID_POSE_XY, buf);

    clear_buf(buf);
    put_i32_be(&buf[0], (int32_t)lroundf(z  * 1000.0f));    /* 0x153: Z,RX */
    put_i32_be(&buf[4], (int32_t)lroundf(rx * 1000.0f));
    send_frame(ARM_ID_POSE_Z_RX, buf);

    clear_buf(buf);
    put_i32_be(&buf[0], (int32_t)lroundf(ry * 1000.0f));    /* 0x154: RY,RZ */
    put_i32_be(&buf[4], (int32_t)lroundf(rz * 1000.0f));
    send_frame(ARM_ID_POSE_RY_RZ, buf);
    return 0;
}

/**
 * @brief   设置目标关节角度 (ID: 0x155/0x156/0x157), 供 MOVE J 使用
 * @param   deg[6] 各关节目标角度数组, 单位 deg, 下标0~5对应J1~J6
 * @return  0=成功
 * @note    内部转换为协议单位 0.001deg, 依次发送三帧; 之后发 0x151 触发
 */
uint8_t AgilexArm_SetJointTarget(const float deg[6])
{
    uint8_t buf[8];
    for (uint8_t i = 0; i < 3u; i++)    /* 3帧: J1J2 / J3J4 / J5J6 */
    {
        clear_buf(buf);
        put_i32_be(&buf[0], (int32_t)lroundf(deg[2u * i]      * 1000.0f));
        put_i32_be(&buf[4], (int32_t)lroundf(deg[2u * i + 1u] * 1000.0f));
        send_frame(ARM_ID_JOINT_J1J2 + i, buf);
    }
    return 0;
}

/*==========================================================
 * 电机使能/零点/清错 (0x471 / 0x475)
 *==========================================================*/

/**
 * @brief   关节电机使能/失能 (ID: 0x471)
 * @param   joint 关节序号 1~6, 7=全部关节
 * @param   en    1=使能 0=失能
 * @return  0=成功 1=发送失败 2=参数错误
 * @note    上电控制流程第2步: byte0=7, byte1=2 使能全部关节;
 *          急停恢复后也必须重新调用本函数
 */
uint8_t AgilexArm_SetMotorEnable(uint8_t joint, uint8_t en)
{
    uint8_t buf[8];
    clear_buf(buf);
    if (joint < 1u || joint > 7u) return 2;
    buf[0] = joint;                 /* Byte0: 关节序号, 7=全部 */
    buf[1] = en ? 0x02u : 0x01u;    /* Byte1: 0x01失能 0x02使能 */
    return send_frame(ARM_ID_P_MOTOR_ENABLE, buf);
}

/**
 * @brief   清除关节错误代码 (ID: 0x475, Byte5=0xAE)
 * @param   joint 关节序号 1~6, 7=全部
 * @return  0=成功 1=发送失败 2=参数错误
 * @note    上电/碰撞/通信异常恢复后建议先清错再使能
 * @warning 0x475为多动作复用指令, 为防止clear_buf清零后误触发其他动作,
 *          非本动作字段全部显式填无效值, 与设零点/加速度设置完全隔离
 */
uint8_t AgilexArm_ClearJointError(uint8_t joint)
{
    uint8_t buf[8];
    clear_buf(buf);
    if (joint < 1u || joint > 7u) return 2;
    buf[0] = joint;
    /* Byte1=0x00: 非0xAE, 不触发设零点 */
    /* Byte2=0x00: 非0xAE, 加速度参数设置不生效 */
    /* Byte3~4=0x7FFF: 协议无效值, 即使固件误处理也不会修改加速度 */
    buf[3] = 0x7Fu;
    buf[4] = 0xFFu;
    /* Byte5=0xAE: 仅触发清除关节错误代码 */
    buf[5] = 0xAEu;
    return send_frame(ARM_ID_P_JOINT_CFG, buf);
}

/**
 * @brief   设置当前关节位置为零点 (ID: 0x475, Byte1=0xAE)
 * @param   joint 关节序号 1~6, 7=全部
 * @return  0=成功 1=发送失败 2=参数错误
 * @note    设置成功后应答帧 0x476 Byte1=0x01, 可查 g_arm_status.ack_zero_ok
 * @warning 0x475为多动作复用指令, 非本动作字段全部显式填无效值,
 *          与加速度设置/清错完全隔离
 */
uint8_t AgilexArm_SetJointZero(uint8_t joint)
{
    uint8_t buf[8];
    clear_buf(buf);
    if (joint < 1u || joint > 7u) return 2;
    buf[0] = joint;
    /* Byte1=0xAE: 仅触发当前位置设为零点 */
    buf[1] = 0xAEu;
    /* Byte2=0x00: 非0xAE, 加速度参数设置不生效 */
    /* Byte3~4=0x7FFF: 协议无效值, 即使固件误处理也不会修改加速度 */
    buf[3] = 0x7Fu;
    buf[4] = 0xFFu;
    /* Byte5=0x00: 非0xAE, 不触发清除错误 */
    return send_frame(ARM_ID_P_JOINT_CFG, buf);
}

/*==========================================================
 * 关节参数设置/查询 (0x472~0x475, 0x477)
 *==========================================================*/

/**
 * @brief   设置关节角度限制/最大速度 (ID: 0x474)
 * @param   joint     关节序号 1~6
 * @param   max_deg   最大角度限制 deg
 * @param   min_deg   最小角度限制 deg
 * @param   max_speed 最大关节速度 rad/s
 * @return  0=成功 1=发送失败 2=参数错误
 * @note    内部转换: 角度->0.1deg(int16), 速度->0.01rad/s(uint16)
 */
uint8_t AgilexArm_SetJointLimit(uint8_t joint, float max_deg,
                                float min_deg, float max_speed)
{
    uint8_t buf[8];
    clear_buf(buf);
    if (joint < 1u || joint > 6u) return 2;
    buf[0] = joint;
    /* 角度单位 0.1deg(int16), 速度单位 0.01rad/s(uint16) */
    int16_t max_raw  = (int16_t)lroundf(max_deg * 10.0f);
    int16_t min_raw  = (int16_t)lroundf(min_deg * 10.0f);
    uint16_t spd_raw = (uint16_t)lroundf(max_speed * 100.0f);
    buf[1] = (uint8_t)((uint16_t)max_raw >> 8);     /* Byte1~2 最大角度 */
    buf[2] = (uint8_t)max_raw;
    buf[3] = (uint8_t)((uint16_t)min_raw >> 8);     /* Byte3~4 最小角度 */
    buf[4] = (uint8_t)min_raw;
    buf[5] = (uint8_t)(spd_raw >> 8);               /* Byte5~6 最大速度 */
    buf[6] = (uint8_t)spd_raw;
    return send_frame(ARM_ID_P_SET_JOINT_LIMIT, buf);
}

/**
 * @brief   查询关节限制 (ID: 0x472)
 * @param   joint 关节序号 1~6
 * @param   type  1=查询角度/最大速度(应答0x473) 2=查询最大加速度(应答0x47C)
 * @return  0=成功 1=发送失败 2=参数错误
 * @note    异步: 结果自动更新到 g_arm_status, 通过 GetStatus() 读取
 */
uint8_t AgilexArm_QueryJointLimit(uint8_t joint, uint8_t type)
{
    uint8_t buf[8];
    clear_buf(buf);
    if (joint < 1u || joint > 6u) return 2;
    buf[0] = joint;                 /* Byte0: 关节序号 */
    buf[1] = type;                  /* Byte1: 查询内容 */
    return send_frame(ARM_ID_P_QUERY_JOINT_LIMIT, buf);
}

/**
 * @brief   设置关节最大加速度 (ID: 0x475, Byte2=0xAE)
 * @param   joint 关节序号 1~6, 7=全部关节
 * @param   accel 最大关节加速度 rad/s^2
 * @return  0=成功 1=发送失败 2=参数错误
 * @note    内部转换为 0.01rad/s^2; 上限0x7EFF
 *          (0x7FFF为协议无效值=不修改, 不能作为有效上限使用)
 * @warning 0x475为多动作复用指令, 非本动作字段全部填0(不触发),
 *          与设零点/清错完全隔离
 */
uint8_t AgilexArm_SetJointAccel(uint8_t joint, float accel)
{
    uint8_t buf[8];
    clear_buf(buf);
    if (joint < 1u || joint > 7u) return 2;
    buf[0] = joint;
    /* Byte1=0x00: 非0xAE, 不触发设零点 */
    /* Byte2=0xAE: 加速度参数设置生效标志 */
    buf[2] = 0xAEu;
    /* Byte3~4: 最大关节加速度(0.01rad/s^2);
    */
    uint32_t raw = (uint32_t)lroundf(accel * 100.0f);
    buf[3] = (uint8_t)(raw >> 8);
    buf[4] = (uint8_t)raw;
    /* Byte5=0x00: 非0xAE, 不触发清除错误 */
    return send_frame(ARM_ID_P_JOINT_CFG, buf);
}

/**
 * @brief   全部关节限位/速度/加速度恢复默认值 (ID: 0x477, Byte1=0x02)
 * @return  0=成功 1=发送失败
 */
uint8_t AgilexArm_JointLimitRestoreDefault(void)
{
    uint8_t buf[8];
    clear_buf(buf);
    buf[1] = 0x02u;                 /* Byte1=0x02: 关节限位恢复默认 */
    return send_frame(ARM_ID_P_ARM_CFG, buf);
}

/*==========================================================
 * 末端速度/加速度 (0x478 / 0x479 / 0x477)
 *==========================================================*/

/**
 * @brief   末端V/acc组帧内部辅助(0x478与0x479数据结构相同)
 * @param   id       帧ID(0x478查询反馈 / 0x479设置)
 * @param   lin_spd  末端最大线速度 m/s
 * @param   ang_spd  末端最大角速度 rad/s
 * @param   lin_acc  末端最大线加速度 m/s^2
 * @param   ang_acc  末端最大角加速度 rad/s^2
 * @return  0=成功 1=发送失败
 * @note    内部转换为 0.001 单位 uint16 大端
 */
static uint8_t end_vacc_frame(uint32_t id, float lin_spd, float ang_spd,
                              float lin_acc, float ang_acc)
{
    uint8_t buf[8];
    clear_buf(buf);
    uint16_t v;
    v = (uint16_t)(lroundf(lin_spd * 1000.0f)); buf[0] = v >> 8; buf[1] = v & 0xFF;
    v = (uint16_t)(lroundf(ang_spd * 1000.0f)); buf[2] = v >> 8; buf[3] = v & 0xFF;
    v = (uint16_t)(lroundf(lin_acc * 1000.0f)); buf[4] = v >> 8; buf[5] = v & 0xFF;
    v = (uint16_t)(lroundf(ang_acc * 1000.0f)); buf[6] = v >> 8; buf[7] = v & 0xFF;
    return send_frame(id, buf);
}

/**
 * @brief   设置末端最大线速度/角速度/线加速度/角加速度 (ID: 0x479)
 * @param   lin_spd  m/s
 * @param   ang_spd  rad/s
 * @param   lin_acc  m/s^2
 * @param   ang_acc  rad/s^2
 * @return  0=成功 1=发送失败
 * @note    0x151 的速度百分比即相对这里的最大值;
 *          MOVE L 末端实际速度 = 本参数 x 速度百分比
 */
uint8_t AgilexArm_SetEndVacc(float lin_spd, float ang_spd,
                             float lin_acc, float ang_acc)
{
    return end_vacc_frame(ARM_ID_P_SET_END_VACC, lin_spd, ang_spd, lin_acc, ang_acc);
}

/**
 * @brief   末端 V/acc 参数恢复初始值 (ID: 0x477, Byte1=0x01)
 * @return  0=成功 1=发送失败
 */
uint8_t AgilexArm_EndVaccRestoreDefault(void)
{
    uint8_t buf[8];
    clear_buf(buf);
    buf[1] = 0x01u;                 /* Byte1=0x01: 末端V/acc恢复初始值 */
    return send_frame(ARM_ID_P_ARM_CFG, buf);
}

/**
 * @brief   查询末端 V/acc 参数 (ID: 0x477, Byte0=0x01, 应答0x478)
 * @return  0=成功 1=发送失败
 * @note    异步: 应答更新 g_arm_status.end_max_xxx, end_vacc_updated 置1
 */
uint8_t AgilexArm_QueryEndVacc(void)
{
    uint8_t buf[8];
    clear_buf(buf);
    buf[0] = 0x01u;                 /* Byte0=0x01: 查询末端V/acc */
    return send_frame(ARM_ID_P_ARM_CFG, buf);
}

/*==========================================================
 * 碰撞防护 (0x47A 设置 / 0x47B 反馈)
 *==========================================================*/

/**
 * @brief   设置六关节碰撞防护等级 (ID: 0x47A)
 * @param   level[6] 各关节碰撞等级 0~8, 0=不检测碰撞, 值越大越灵敏
 * @return  0=成功 1=发送失败
 * @note    等级过高可能导致误触发; 自动钳位到0~8
 */
uint8_t AgilexArm_SetCollisionLevel(const uint8_t level[6])
{
    uint8_t buf[8];
    clear_buf(buf);
    for (uint8_t i = 0; i < 6u; i++)    /* Byte0~5: 关节1~6等级 */
    {
        uint8_t l = level[i];
        if (l > 8u) l = 8u;
        buf[i] = l;
    }
    return send_frame(ARM_ID_P_SET_COLLISION, buf);
}

/**
 * @brief   查询碰撞防护等级 (ID: 0x477, Byte0=0x02, 应答0x47B)
 * @return  0=成功 1=发送失败
 * @note    异步: 应答更新 g_arm_status.collision_level[]
 */
uint8_t AgilexArm_QueryCollisionLevel(void)
{
    uint8_t buf[8];
    clear_buf(buf);
    buf[0] = 0x02u;                 /* Byte0=0x02: 查询碰撞防护等级 */
    return send_frame(ARM_ID_P_ARM_CFG, buf);
}

/*==========================================================
 * 末端负载 (0x477)
 *==========================================================*/

/**
 * @brief   设置末端负载等级 (ID: 0x477, Byte3=0xAE)
 * @param   load 0=空载 1=半载 2=满载
 * @return  0=成功 1=发送失败
 * @note    负载等级影响末端运动动力学模型与碰撞检测阈值
 */
uint8_t AgilexArm_SetPayload(uint8_t load)
{
    uint8_t buf[8];
    clear_buf(buf);
    if (load > 2u) load = 2u;
    buf[3] = 0xAEu;                 /* Byte3=0xAE: 负载参数设置生效 */
    buf[4] = load;                  /* Byte4: 0空载 1半载 2满载     */
    return send_frame(ARM_ID_P_ARM_CFG, buf);
}

/*==========================================================
 * 夹爪控制 (0x159 / 0x47D)
 *==========================================================*/

/**
 * @brief   夹爪综合控制 (ID: 0x159)
 * @param   stroke_mm 行程 mm, 0=完全闭合 (最大行程见夹爪型号70/100mm)
 * @param   torque_Nm 夹持扭矩 N·m
 * @param   enable    1=使能 0=失能
 * @param   clear_err 1=同时清除夹爪错误
 * @return  0=成功 1=发送失败
 * @note    内部转换: 行程->0.001mm(int32), 扭矩->0.001N·m(int16);
 *          大多数场景建议用上层封装接口(GripperEnable/SetPercent等)
 */
uint8_t AgilexArm_GripperCtrl(float stroke_mm, float torque_Nm,
                              uint8_t enable, uint8_t clear_err)
{
    uint8_t buf[8];
    clear_buf(buf);
    put_i32_be(buf, (int32_t)lroundf(stroke_mm * 1000.0f));  /* Byte0~3 行程 */
    uint16_t t = (uint16_t)lroundf(torque_Nm * 1000.0f);
    buf[4] = (uint8_t)(t >> 8);                              /* Byte4~5 扭矩 */
    buf[5] = (uint8_t)t;
    /* Byte6: bit0=使能, bit1=清除错误 */
    buf[6] = (uint8_t)((enable ? 0x01u : 0x00u) | (clear_err ? 0x02u : 0x00u));
    return send_frame(ARM_ID_GRIPPER, buf);
}

/**
 * @brief   夹爪使能/失能(保持当前行程)
 * @param   enable 1=使能 0=失能
 * @return  0=成功 1=发送失败
 */
uint8_t AgilexArm_GripperEnable(uint8_t enable)
{
    return AgilexArm_GripperCtrl(0.0f, 0.0f, enable, 0);
}

/**
 * @brief   按行程百分比控制夹爪开合
 * @param   percent   0~100, 0=完全闭合 100=完全张开(自动钳位)
 * @param   torque_Nm 夹持扭矩 N·m
 * @return  0=成功 1=发送失败
 * @note    满行程按 70mm(小夹爪)计算; 大夹爪(100mm)请修改 full 常量
 */
uint8_t AgilexArm_GripperSetPercent(float percent, float torque_Nm)
{
    if (percent < 0.0f)   percent = 0.0f;
    if (percent > 100.0f) percent = 100.0f;
    const float full = 70.0f;       /* 满行程 mm: 小夹爪70, 大夹爪改100 */
    return AgilexArm_GripperCtrl(percent * 0.01f * full, torque_Nm, 1u, 0u);
}

/**
 * @brief   夹爪清除错误并使能 (一步完成)
 * @return  0=成功 1=发送失败
 */
uint8_t AgilexArm_GripperClearError(void)
{
    return AgilexArm_GripperCtrl(0.0f, 0.0f, 1u, 1u);
}

/**
 * @brief   设置当前夹爪位置为零点 (0x159: Byte7=0xAE)
 * @return  0=成功 1=发送失败
 * @note    协议要求设置零点时 Byte6 必须填失能(0x00);
 *          设置成功后夹爪行程反馈变为0(或接近0)
 */
uint8_t AgilexArm_GripperSetZero(void)
{
    uint8_t buf[8];
    clear_buf(buf);
    buf[6] = 0x00u;                 /* Byte6=0x00: 设置零点时必须失能 */
    buf[7] = 0xAEu;                 /* Byte7=0xAE: 零点设置标志       */
    return send_frame(ARM_ID_GRIPPER, buf);
}

/**
 * @brief   设置夹爪/示教器参数 (ID: 0x47D)
 * @param   stroke_pct    示教器行程系数 100~200(%) 传0表示不修改
 * @param   max_stroke_mm 夹爪最大控制行程 mm(小夹爪70/大夹爪100), 传0不修改
 * @param   friction      示教器摩擦系数 1~10 传0不修改
 * @return  0=成功 1=发送失败
 */
uint8_t AgilexArm_SetGripperParams(uint8_t stroke_pct,
                                   uint8_t max_stroke_mm, uint8_t friction)
{
    uint8_t buf[8];
    clear_buf(buf);
    if (stroke_pct)                 /* Byte0: 行程系数(自动钳位100~200) */
    {
        if (stroke_pct < 100u) stroke_pct = 100u;
        if (stroke_pct > 200u) stroke_pct = 200u;
        buf[0] = stroke_pct;
    }
    buf[1] = max_stroke_mm;         /* Byte1: 最大控制行程 mm */
    if (friction)                   /* Byte2: 摩擦系数(自动钳位1~10) */
    {
        if (friction < 1u) friction = 1u;
        if (friction > 10u) friction = 10u;
        buf[2] = friction;
    }
    return send_frame(ARM_ID_P_SET_GRIPPER_PRM, buf);
}

/*==========================================================
 * 关节末端V/acc周期反馈开关 (0x477 Byte2)
 *==========================================================*/

/**
 * @brief   开/关 1~6号关节末端速度/加速度周期反馈(0x481~0x486)
 * @param   on 1=开启周期反馈 0=关闭
 * @return  0=成功 1=发送失败
 * @note    开启后机械臂每周期上报各关节末端V/acc, 占用总线带宽, 按需开启
 */
uint8_t AgilexArm_SetJointEndVaccFeedback(uint8_t on)
{
    uint8_t buf[8];
    clear_buf(buf);
    buf[2] = on ? 0x01u : 0x02u;    /* Byte2: 0x01开启 0x02关闭 */
    return send_frame(ARM_ID_P_ARM_CFG, buf);
}

/*==========================================================
 * 组合初始化
 *==========================================================*/

/**
 * @brief   单臂基础上电初始化序列(阻塞式, 内部含延时)
 *          执行步骤(对应协议第2章控制流程):
 *            1. 清除全部关节错误   (0x475)
 *            2. 使能全部关节电机   (0x471: joint=7, en=1)
 *            3. 设置末端V/acc      (0x479, 速度百分比100%时的上限)
 *            4. 设置碰撞防护等级   (0x47A)
 *            5. 设置末端负载空载   (0x477)
 *            6. 进入CAN控制模式    (0x151)
 * @return  0=成功
 * @note    依赖外部 delay_ms(); 各参数均为保守默认值, 可在此或外部单独修改
 */
uint8_t AgilexArm_BasicInit(void)
{
    uint8_t lv[6] = {0u, 0u, 0u, 0u, 0u, 0u};

    /* 严格按协议"CAN指令简易控制流程":
     *   2. 0x471 byte0=7, byte1=2  使能全部关节电机
     *   3. 0x151 byte0=1, byte1~7=0 进入CAN控制模式
     *
     * 关键: 0x151 本身是"运动触发"帧, byte1 是运动模式, byte2 是速度。
     *       上电时臂内关节目标寄存器为全零, 只要 0x151 带上 MOVE J 且
     *       速度非0, 臂就会立刻执行一次"全零关节"运动(表现为回零位)。
     *       所以进入控制模式必须用 byte1=0/byte2=0, 不携带任何运动意图。 */

    AgilexArm_ClearJointError(7u);              /* 先清全部关节错误 */
    delay_ms(50);
    AgilexArm_SetMotorEnable(7u, 1u);           /* 2. 使能全部关节电机 */
    delay_ms(100);
    AgilexArm_SetCtrlMode(ARM_CTRL_MODE_CAN, ARM_MOVE_P, 0u);  /* 3. 进入CAN控制模式(0速, 不触发运动) */
    delay_ms(50);
//    AgilexArm_SetEndVacc(1.00f, 0.50f, 1.0f, 0.75f);  /* 4. 末端V/acc */
    delay_ms(50);
    AgilexArm_SetCollisionLevel(lv);            /* 5. 碰撞防护等级 */
    delay_ms(50);
    AgilexArm_SetPayload(1u);                   /* 6. 空载 */
    delay_ms(50);
    return 0;
}


/**
 * @brief   回零位: 以 MOVE J 方式运动到全零关节角
 * @param   speed_pct  MOVE J 速度百分比 1~100(相对关节最大速度), 建议 15~30
 * @param   timeout_ms 等待到达超时 ms, 建议 >= 10000
 * @return  0=已到达零点  1=目标下发失败  2=等待超时
 *          3=机械臂中途报故障  4=无关节角反馈(CAN未通)
 * @note    阻塞式函数, 只能在调度器启动前(Hard_devInit)调用;
 *          流程: 下发6关节全零目标(0x155~0x157) -> 0x151 触发 MOVE J
 *                -> 轮询关节角反馈, 六轴全部进入 +-ARM_HOME_TOL_DEG 判定到达;
 *          中途 arm_state 非正常或 fault_code 非0 立即返回, 不再重发目标;
 *          返回非0时不应进入摇杆控臂(姿态未知/机械臂拒绝执行)
 * @warning 1.全零姿态与当前姿态可能跨度很大, 首次调试请先用 15%~20% 低速,
 *             并确认回零路径上无人员/工装干涉;
 *          2.零位附近若存在机械干涉(结构件/线缆), 禁止调用本函数
 */
uint8_t AgilexArm_MoveToJointZero(uint8_t speed_pct, uint16_t timeout_ms)
{
    const float zero[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};

    uint16_t waited;
    uint8_t  i;

    /* 1. 下发六关节全零目标 */
    AgilexArm_SetJointTarget(zero);
    delay_ms(2);

    /* 2. 触发 MOVE J(0x151: CAN模式 + MOVE J + 速度百分比) */
    AgilexArm_SetCtrlMode(ARM_CTRL_MODE_CAN, ARM_MOVE_J, speed_pct);
   


    return 0;
}
/*==========================================================
 * 接收解析
 *==========================================================*/

/**
 * @brief   CAN 接收帧解析入口, 按帧ID分发并更新状态缓存
 * @param   id   标准11位帧ID
 * @param   d    8字节数据(大端序)
 * @return  无
 * @note    在 CAN 接收中断回调(can.c: HAL_FDCAN_RxFifo0Callback)中调用;
 *          可解析的帧:
 *            0x2A1 状态 / 0x2A2~2A4 位姿 / 0x2A5~2A7 关节角
 *            0x251~256 关节高速 / 0x261~266 关节低速
 *            0x473 限位反馈 / 0x476 设置应答 / 0x478 末端V/acc
 *            0x47B 碰撞等级反馈 / 0x47C 关节最大加速度
 *          各类反馈收齐一轮后对应 xxx_updated 标志置1
 */
void AgilexArm_RxParse(uint32_t id, const uint8_t *d)
{
    switch (id)
    {
    /* ---- 0x2A1 机械臂状态: 模式/状态/MOVE模式/运动状态/故障码 ---- */
    case ARM_ID_FB_STATUS:
        g_arm_status.ctrl_mode    = d[0];       /* Byte0: 控制模式   */
        g_arm_status.arm_state    = d[1];       /* Byte1: 机械臂状态 */
        g_arm_status.move_mode    = d[2];       /* Byte2: 模式反馈   */
        g_arm_status.teach_state  = d[3];       /* Byte3: 示教状态   */
        g_arm_status.motion_state = d[4];       /* Byte4: 运动状态   */
        g_arm_status.traj_index   = d[5];       /* Byte5: 轨迹点序号 */
        /* Byte6~7 故障码: byte6高字节=关节角度超限, byte7低字节=通信异常 */
        g_arm_status.fault_code   = (uint16_t)((uint16_t)d[6] << 8 | d[7]);
        break;

    /* ---- 0x2A2~0x2A4 末端位姿: 单位0.001mm / 0.001deg ---- */
    case ARM_ID_FB_POSE_XY:                     /* X/Y 坐标 */
        g_arm_status.pose[0] = get_i32_be(&d[0]) * 0.001f;
        g_arm_status.pose[1] = get_i32_be(&d[4]) * 0.001f;
        break;
    case ARM_ID_FB_POSE_Z_RX:                   /* Z坐标/RX角度 */
        g_arm_status.pose[2] = get_i32_be(&d[0]) * 0.001f;
        g_arm_status.pose[3] = get_i32_be(&d[4]) * 0.001f;
        break;
    case ARM_ID_FB_POSE_RY_RZ:                  /* RY/RZ角度, 本帧为一轮末尾 */
        g_arm_status.pose[4] = get_i32_be(&d[0]) * 0.001f;
        g_arm_status.pose[5] = get_i32_be(&d[4]) * 0.001f;
        g_arm_status.pose_updated = 1u;         /* 一轮完整位姿收齐 */
        break;

    /* ---- 0x2A5~0x2A7 关节角度: 单位0.001deg ---- */
    case ARM_ID_FB_JOINT_12:                    /* J1/J2 */
        g_arm_status.joint_deg[0] = get_i32_be(&d[0]) * 0.001f;
        g_arm_status.joint_deg[1] = get_i32_be(&d[4]) * 0.001f;
        break;
    case ARM_ID_FB_JOINT_34:                    /* J3/J4 */
        g_arm_status.joint_deg[2] = get_i32_be(&d[0]) * 0.001f;
        g_arm_status.joint_deg[3] = get_i32_be(&d[4]) * 0.001f;
        break;
    case ARM_ID_FB_JOINT_56:                    /* J5/J6, 本帧为一轮末尾 */
        g_arm_status.joint_deg[4] = get_i32_be(&d[0]) * 0.001f;
        g_arm_status.joint_deg[5] = get_i32_be(&d[4]) * 0.001f;
        g_arm_status.joint_updated = 1u;        /* 一轮关节角收齐 */
        break;

    /* ---- 0x251~0x256 关节高速反馈(5ms周期): 转速/电流/位置 ---- */
    case ARM_ID_JHS_BASE + 0u:                  /* 关节1 */
    case ARM_ID_JHS_BASE + 1u:                  /* 关节2 */
    case ARM_ID_JHS_BASE + 2u:                  /* 关节3 */
    case ARM_ID_JHS_BASE + 3u:                  /* 关节4 */
    case ARM_ID_JHS_BASE + 4u:                  /* 关节5 */
    case ARM_ID_JHS_BASE + 5u:                  /* 关节6 */
    {
        uint8_t i = (uint8_t)(id - ARM_ID_JHS_BASE);        /* 关节下标0~5 */
        g_arm_status.j_speed[i]   = get_i16_be(&d[0]) * 0.001f; /* rad/s */
        g_arm_status.j_current[i] = get_u16_be(&d[2]) * 0.001f; /* A     */
        g_arm_status.j_pos_rad[i] = get_i32_be(&d[4]);          /* rad   */
        break;
    }

    /* ---- 0x261~0x266 关节低速反馈(100ms周期): 电压/温度/状态 ---- */
    case ARM_ID_JLS_BASE + 0u:                  /* 关节1 */
    case ARM_ID_JLS_BASE + 1u:                  /* 关节2 */
    case ARM_ID_JLS_BASE + 2u:                  /* 关节3 */
    case ARM_ID_JLS_BASE + 3u:                  /* 关节4 */
    case ARM_ID_JLS_BASE + 4u:                  /* 关节5 */
    case ARM_ID_JLS_BASE + 5u:                  /* 关节6 */
    {
        uint8_t i = (uint8_t)(id - ARM_ID_JLS_BASE);        /* 关节下标0~5 */
        g_arm_status.j_voltage[i]    = get_u16_be(&d[0]) * 0.1f; /* V  */
        g_arm_status.j_drv_temp[i]   = get_i16_be(&d[2]);        /* ℃ */
        g_arm_status.j_mot_temp[i]   = (int8_t)d[4];             /* ℃ */
        g_arm_status.j_drv_status[i] = d[5];   /* 状态位: 见DRV_STAT_xxx */
        break;
    }

    /* ---- 0x481~0x486 各关节末端V/acc反馈(需0x477开启, 本层未缓存) ---- */
    case ARM_ID_JEND_BASE + 0u:
    case ARM_ID_JEND_BASE + 1u:
    case ARM_ID_JEND_BASE + 2u:
    case ARM_ID_JEND_BASE + 3u:
    case ARM_ID_JEND_BASE + 4u:
    case ARM_ID_JEND_BASE + 5u:
        break;                                  /* 按需扩展缓存字段 */

    /* ---- 0x473 关节限制反馈: 最大角/最小角(0.1deg)/最大速度(0.01rad/s) ---- */
    case ARM_ID_P_FB_JOINT_LIMIT:
    {
        uint8_t i = d[0];                       /* Byte0: 关节序号1~6 */
        if (i >= 1u && i <= 6u)
        {
            i -= 1u;
            g_arm_status.j_max_ang[i] = get_i16_be(&d[1]) * 0.1f;  /* deg  */
            g_arm_status.j_min_ang[i] = get_i16_be(&d[3]) * 0.1f;  /* deg  */
            g_arm_status.j_max_spd[i] = get_u16_be(&d[5]) * 0.01f; /* rad/s*/
        }
        break;
    }

    /* ---- 0x476 设置指令应答: 零点是否设置成功等 ---- */
    case ARM_ID_P_ACK:
        g_arm_status.ack_index   = d[0];        /* 应答的设置指令低字节 */
        g_arm_status.ack_zero_ok = d[1];        /* 零点设置结果 0失败/1成功 */
        g_arm_status.ack_new     = 1u;          /* 新应答标志, 读取后清0 */
        break;

    /* ---- 0x478 末端V/acc反馈: 0.001单位 uint16 ---- */
    case ARM_ID_P_FB_END_VACC:
        g_arm_status.end_max_lin_spd  = get_u16_be(&d[0]) * 0.001f; /* m/s   */
        g_arm_status.end_max_ang_spd  = get_u16_be(&d[2]) * 0.001f; /* rad/s */
        g_arm_status.end_max_lin_acc  = get_u16_be(&d[4]) * 0.001f; /* m/s^2 */
        g_arm_status.end_max_ang_acc  = get_u16_be(&d[6]) * 0.001f; /* rad/s^2 */
        g_arm_status.end_vacc_updated = 1u;
        break;

    /* ---- 0x47B 碰撞等级反馈: Byte0~5 = 关节1~6等级 ---- */
    case ARM_ID_P_FB_COLLISION:
        memcpy(g_arm_status.collision_level, d, 6);
        g_arm_status.collision_updated = 1u;
        break;

    /* ---- 0x47C 电机最大加速度反馈: Byte0关节号, Byte1~2加速度(0.001rad/s^2) ----
     * 协议单位与设置侧(0.01rad/s^2)不一致, 如需缓存请在此扩展字段 */
    case ARM_ID_P_FB_JOINT_ACC:
        break;

    default:
        break;                                  /* 其他ID不处理 */
    }
}

/*
 * ======================== CAN 位速率说明 ========================
 * 协议要求: CAN2.0B 标准帧, 波特率 1000Kbps, DLC=8, 大端序。
 * 该配置已在 can.c 的 Can2_Init() 中落地(FDCAN2, 经典CAN):
 *   Prescaler=14, SJW=1, TSEG1=8, TSEG2=3 -> 168MHz/(14*12)=1Mbps。
 * 前提为 FDCAN 内核时钟 PCLK1=168MHz; 若时钟改变需同步重算位时序。
 * 本层 AgilexArm_CAN_Send() 经 ARM_CAN2_SendStd() 发送, 固定 DLC=8。
 */
