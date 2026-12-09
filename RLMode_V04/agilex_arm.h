#ifndef __AGILEX_ARM_H
#define __AGILEX_ARM_H

/*
 * Agilex(松灵) 机械臂 CAN 通讯协议层
 * 依据《机械臂对外通信协议2025010》(V1.5-2 及以后固件)
 *
 * 物理层: CAN2.0B 标准帧(11位ID) / 1000Kbps / 8字节数据 / Motorola(MSB大端)
 * 说明: 仅实现单臂控制, 不涉及多臂联动(0x470)与示教模式相关内容
 *
 * 指令ID总览:
 *   0x150~0x15F  运动控制      (决策单元 -> 机械臂)
 *   0x2A1~0x2A8  机械臂主动反馈(机械臂 -> 决策单元)
 *   0x251~0x256  关节高速反馈  5ms周期
 *   0x261~0x266  关节低速反馈  100ms周期
 *   0x470~0x47E  参数配置/查询/应答
 *   0x481~0x486  各关节末端速度/加速度反馈(需0x477开启)
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*============================ 协议常量 ============================*/

/* 运动控制指令 ID */
#define ARM_ID_EMERGENCY_STOP       0x150u  /* 急停/急停恢复            */
#define ARM_ID_CTRL_MODE            0x151u  /* 控制模式+MOVE模式+速度%  */
#define ARM_ID_POSE_XY              0x152u  /* 目标 X/Y  (0.001mm)      */
#define ARM_ID_POSE_Z_RX            0x153u  /* 目标 Z/RX (0.001mm/0.001°)*/
#define ARM_ID_POSE_RY_RZ           0x154u  /* 目标 RY/RZ(0.001°)       */
#define ARM_ID_JOINT_J1J2           0x155u  /* J1/J2 目标角(0.001°)     */
#define ARM_ID_JOINT_J3J4           0x156u  /* J3/J4 目标角             */
#define ARM_ID_JOINT_J5J6           0x157u  /* J5/J6 目标角             */
#define ARM_ID_ARC_POINT            0x158u  /* 圆弧点标记(未用)         */
#define ARM_ID_GRIPPER              0x159u  /* 夹爪控制                 */

/* 状态反馈 ID */
#define ARM_ID_FB_STATUS            0x2A1u  /* 机械臂状态               */
#define ARM_ID_FB_POSE_XY           0x2A2u  /* X/Y 实时坐标             */
#define ARM_ID_FB_POSE_Z_RX         0x2A3u  /* Z/RX                     */
#define ARM_ID_FB_POSE_RY_RZ        0x2A4u  /* RY/RZ                    */
#define ARM_ID_FB_JOINT_12          0x2A5u  /* J1/J2 角度               */
#define ARM_ID_FB_JOINT_34          0x2A6u  /* J3/J4                    */
#define ARM_ID_FB_JOINT_56          0x2A7u  /* J5/J6                    */

/* 关节驱动器反馈 */
#define ARM_ID_JHS_BASE             0x251u  /* 高速反馈基ID(关节1~6)    */
#define ARM_ID_JLS_BASE             0x261u  /* 低速反馈基ID(关节1~6)    */
#define ARM_ID_JEND_BASE            0x481u  /* 关节末端V/acc反馈基ID    */

/* 参数配置 ID */
#define ARM_ID_P_MOTOR_ENABLE       0x471u  /* 电机使能/失能设置            */
#define ARM_ID_P_QUERY_JOINT_LIMIT  0x472u  /* 查询关节角度/速度/加速度限制 */
#define ARM_ID_P_FB_JOINT_LIMIT     0x473u  /* 反馈角度/最大速度限制        */
#define ARM_ID_P_SET_JOINT_LIMIT    0x474u  /* 设置角度限制/最大速度        */
#define ARM_ID_P_JOINT_CFG          0x475u  /* 零点/加速度/清错             */
#define ARM_ID_P_ACK                0x476u  /* 设置指令应答                 */
#define ARM_ID_P_ARM_CFG            0x477u  /* 机械臂参数查询/设置          */
#define ARM_ID_P_FB_END_VACC        0x478u  /* 反馈末端 V/acc               */
#define ARM_ID_P_SET_END_VACC       0x479u  /* 设置末端 V/acc               */
#define ARM_ID_P_SET_COLLISION      0x47Au  /* 设置碰撞防护等级             */
#define ARM_ID_P_FB_COLLISION       0x47Bu  /* 反馈碰撞防护等级             */
#define ARM_ID_P_FB_JOINT_ACC       0x47Cu  /* 反馈电机最大加速度           */
#define ARM_ID_P_SET_GRIPPER_PRM    0x47Du  /* 夹爪/示教器参数设置          */
#define ARM_ID_P_FB_GRIPPER_PRM     0x47Eu  /* 夹爪/示教器参数反馈          */

/* 控制模式(0x151 Byte0 / 0x2A1 Byte0) */
#define ARM_CTRL_MODE_STANDBY       0x00u   /* 待机                         */
#define ARM_CTRL_MODE_CAN           0x01u   /* CAN指令控制模式              */

/* MOVE 模式(0x151 Byte1 / 0x2A1 Byte2) */
#define ARM_MOVE_P                  0x00u   /* 点位运动                     */
#define ARM_MOVE_J                  0x01u   /* 关节运动                     */
#define ARM_MOVE_L                  0x02u   /* 直线运动(摇杆平移使用)       */

/* 机械臂状态(0x2A1 Byte1) */
#define ARM_STATE_OK                0x00u
#define ARM_STATE_ESTOP             0x01u   /* 急停                         */
#define ARM_STATE_NO_SOLUTION       0x02u   /* 无解                         */
#define ARM_STATE_SINGULARITY       0x03u   /* 奇异点                       */
#define ARM_STATE_ANG_OVER_LIMIT    0x04u
#define ARM_STATE_JOINT_COMM_ERR    0x05u
#define ARM_STATE_BRAKE_NOT_OPEN    0x06u
#define ARM_STATE_COLLISION         0x07u   /* 碰撞                         */
#define ARM_STATE_DRAG_OVER_SPEED   0x08u
#define ARM_STATE_JOINT_ABNORMAL    0x09u
#define ARM_STATE_OTHER_ERR         0x0Au

/* 运动状态(0x2A1 Byte4) */
#define ARM_MOTION_ARRIVED          0x00u   /* 已到达目标点                 */
#define ARM_MOTION_MOVING           0x01u   /* 未到达                       */

/* 回零判定容差: 六关节角度全部进入 ±该值(deg) 视为到达零点 */
#define ARM_HOME_TOL_DEG            1.0f

/*============================ 数据结构 ============================*/

/* 机械臂完整状态(由 CAN 反馈自动更新, 见 AgilexArm_RxParse) */
typedef struct
{
    /* --- 0x2A1 状态帧 --- */
    uint8_t  ctrl_mode;         /* 当前控制模式(0x00待机 0x01CAN)         */
    uint8_t  arm_state;         /* 机械臂状态, 见 ARM_STATE_xxx           */
    uint8_t  move_mode;         /* 当前MOVE模式反馈                       */
    uint8_t  teach_state;       /* 示教状态(单臂模式下恒为0)              */
    uint8_t  motion_state;      /* ARM_MOTION_ARRIVED / MOVING            */
    uint8_t  traj_index;        /* 轨迹点序号                             */
    uint16_t fault_code;        /* 故障码: bit定义见协议3.1.1             */
    /*   fault_code 高字节(byte6): bit0~5 = 1~6号关节角度超限 */
    /*   fault_code 低字节(byte7): bit0~5 = 1~6号关节通信异常 */

    /* --- 0x2A2~0x2A4 末端位姿 --- */
    float    pose[6];           /* [x,y,z]=mm, [rx,ry,rz]=deg             */
    volatile uint8_t pose_updated;  /* 收到一轮完整位姿后置1, 读取后请清0 */

    /* --- 0x2A5~0x2A7 关节角度 --- */
    float    joint_deg[6];      /* 各关节角度 deg                         */
    volatile uint8_t joint_updated; /* 收到一轮关节角后置1                */

    /* --- 0x473 关节限制反馈 --- */
    float    j_max_ang[6];      /* 最大角度限制 deg                       */
    float    j_min_ang[6];      /* 最小角度限制 deg                       */
    float    j_max_spd[6];      /* 最大关节速度 rad/s                     */

    /* --- 0x478 末端 V/acc 反馈 --- */
    float    end_max_lin_spd;   /* 末端最大线速度 m/s                     */
    float    end_max_ang_spd;   /* 末端最大角速度 rad/s                   */
    float    end_max_lin_acc;   /* 末端最大线加速度 m/s2                  */
    float    end_max_ang_acc;   /* 末端最大角加速度 rad/s2                */
    volatile uint8_t end_vacc_updated;

    /* --- 0x47B 碰撞防护等级反馈 --- */
    uint8_t  collision_level[6];    /* 0~8, 0=不检测                      */
    volatile uint8_t collision_updated;

    /* --- 0x251~0x256 关节高速反馈 --- */
    float    j_speed[6];        /* 转速 rad/s(有符号)                     */
    float    j_current[6];      /* 电流 A                                 */
    float    j_pos_rad[6];      /* 位置 rad(有符号)                       */

    /* --- 0x261~0x266 关节低速反馈 --- */
    float    j_voltage[6];      /* 驱动器电压 V                           */
    float    j_drv_temp[6];     /* 驱动器温度 ℃                          */
    float    j_mot_temp[6];     /* 电机温度 ℃                            */
    uint8_t  j_drv_status[6];   /* 驱动器状态位, 见下方状态位定义          */

    /* --- 0x476 设置应答 --- */
    volatile uint8_t ack_index;     /* 最近应答的设置指令低字节            */
    volatile uint8_t ack_zero_ok;   /* 零点设置是否成功 0/1                */
    volatile uint8_t ack_new;       /* 收到新应答置1, 读取后清0            */
} AgilexArm_Status;

/* 驱动器状态位(j_drv_status) */
#define DRV_STAT_VOLT_LOW   0x01u   /* bit0 电源电压过低 */
#define DRV_STAT_MOT_OVERHEAT 0x02u /* bit1 电机过温     */
#define DRV_STAT_OVER_CURRENT 0x04u /* bit2 驱动器过流   */
#define DRV_STAT_DRV_OVERHEAT 0x08u /* bit3 驱动器过温   */
#define DRV_STAT_COLLISION    0x10u /* bit4 碰撞保护触发 */
#define DRV_STAT_DRV_ERROR    0x20u /* bit5 驱动器错误   */
#define DRV_STAT_ENABLED      0x40u /* bit6 使能状态     */
#define DRV_STAT_STALL        0x80u /* bit7 堵转保护     */

/*============================ 基础收发 ============================*/

/* CAN 发送底层: 经 CAN2(ARM_CAN2_SendStd) 发经典CAN标准帧, 固定 DLC=8 */
uint8_t AgilexArm_CAN_Send(uint32_t id, const uint8_t *data);

/**
 * @brief CAN 接收帧解析入口(在 CAN 接收中断/轮询中调用)
 * @param id   标准11位ID
 * @param data 8字节数据
 * @note  内部自动更新 g_arm_status; 建议在 HAL_FDCAN_RxFifo0Callback 中调用
 */
void AgilexArm_RxParse(uint32_t id, const uint8_t *data);

/* 获取全局状态结构体指针(只读) */
const AgilexArm_Status* AgilexArm_GetStatus(void);

/**
 * @brief 清除"位姿已更新"标志(pose_updated)
 * @note  RxParse 每收到一轮完整位姿会重新置1; 读取位姿后调用本函数,
 *        标志再次为1即代表位姿数据新鲜(用于目标重同步的有效性判断)
 */
void AgilexArm_ClearPoseUpdated(void);

/**
 * @brief 清除"关节角已更新"标志(joint_updated)
 * @note  用法同 ClearPoseUpdated: 读取关节角后清0, 再次为1即数据新鲜
 */
void AgilexArm_ClearJointUpdated(void);

/*============================ 运动控制接口 ============================*/

/**
 * @brief 急停控制 (0x150)
 * @param on 1=快速急停(全部关节进入阻尼模式) 0=急停恢复(退出阻尼)
 * @note  急停恢复后必须重新调用 AgilexArm_SetMotorEnable 使能电机
 */
uint8_t AgilexArm_EmergencyStop(uint8_t on);

/**
 * @brief 控制模式设置 (0x151)
 * @param ctrl_mode  ARM_CTRL_MODE_STANDBY / ARM_CTRL_MODE_CAN
 * @param move_mode  ARM_MOVE_P / ARM_MOVE_J / ARM_MOVE_L
 * @param speed_pct  运动速度百分比 0~100 (相对末端最大速度)
 * @note  本指令同时触发模式切换与运动开始
 */
uint8_t AgilexArm_SetCtrlMode(uint8_t ctrl_mode, uint8_t move_mode, uint8_t speed_pct);

/**
 * @brief 设置目标位姿 (0x152/0x153/0x154), 供 MOVE P / MOVE L 使用
 * @param x,y,z   目标坐标 mm
 * @param rx,ry,rz 目标姿态角 deg
 */
uint8_t AgilexArm_SetPoseTarget(float x, float y, float z,
                                float rx, float ry, float rz);

/**
 * @brief 设置目标关节角度 (0x155/0x156/0x157), 供 MOVE J 使用
 * @param deg[6] 各关节目标角度 deg
 */
uint8_t AgilexArm_SetJointTarget(const float deg[6]);

/*============================ 电机使能/错误 ============================*/

/**
 * @brief 关节电机使能/失能 (0x471)
 * @param joint 1~6 关节序号, 7=全部关节
 * @param en    0=失能 1=使能
 */
uint8_t AgilexArm_SetMotorEnable(uint8_t joint, uint8_t en);

/**
 * @brief 清除关节错误代码 (0x475 Byte5=0xAE)
 * @param joint 1~6, 7=全部
 * @note  0x475为多动作复用指令, 本函数仅触发清错; 其余字段(设零点/
 *        加速度)均显式填无效值(Byte3~4=0x7FFF), 不会影响已设置的
 *        零点与最大关节加速度
 */
uint8_t AgilexArm_ClearJointError(uint8_t joint);

/**
 * @brief 设置当前关节位置为零点 (0x475 Byte1=0xAE)
 * @param joint 1~6, 7=全部
 * @note  0x475为多动作复用指令, 本函数仅触发设零点; 其余字段(加速度/
 *        清错)均显式填无效值(Byte3~4=0x7FFF), 不会影响已设置的加速度
 */
uint8_t AgilexArm_SetJointZero(uint8_t joint);

/*============================ 关节参数设置/查询 ============================*/

/**
 * @brief 设置关节角度限制/最大速度 (0x474)
 * @param joint        1~6
 * @param max_deg      最大角度限制 deg   (内部转 0.1°)
 * @param min_deg      最小角度限制 deg
 * @param max_speed    最大关节速度 rad/s (内部转 0.01rad/s)
 */
uint8_t AgilexArm_SetJointLimit(uint8_t joint, float max_deg,
                                float min_deg, float max_speed);

/**
 * @brief 查询关节限制 (0x472)
 * @param joint 1~6
 * @param type  1=查询角度/最大速度(应答0x473) 2=查询最大加速度(应答0x47C)
 */
uint8_t AgilexArm_QueryJointLimit(uint8_t joint, uint8_t type);

/**
 * @brief 设置关节最大加速度 (0x475 Byte2=0xAE, Byte3~4)
 * @param joint 1~6, 7=全部
 * @param accel 最大关节加速度 rad/s^2 (内部转 0.01rad/s^2, 有效上限
 *        325.11rad/s^2, 因0x7FFF为协议无效值表示"不修改")
 * @note  0x475为多动作复用指令, 本函数仅触发生效加速度; Byte1/Byte5
 *        填0不触发设零点与清错, 不会影响已设置的零点
 */
uint8_t AgilexArm_SetJointAccel(uint8_t joint, float accel);

/**
 * @brief 关节限位/速度/加速度恢复默认值 (0x477 Byte1=0x02)
 */
uint8_t AgilexArm_JointLimitRestoreDefault(void);

/*============================ 末端参数设置/查询 ============================*/

/**
 * @brief 设置末端最大线速度/角速度/线加速度/角加速度 (0x479)
 * @param lin_spd  m/s    (内部转 0.001m/s, 范围由机械臂型号决定)
 * @param ang_spd  rad/s  (内部转 0.001rad/s)
 * @param lin_acc  m/s^2
 * @param ang_acc  rad/s^2
 * @note  0x151 的速度百分比即相对这里的最大值
 */
uint8_t AgilexArm_SetEndVacc(float lin_spd, float ang_spd,
                             float lin_acc, float ang_acc);

/**
 * @brief 末端 V/acc 参数恢复初始值 (0x477 Byte1=0x01)
 */
uint8_t AgilexArm_EndVaccRestoreDefault(void);

/**
 * @brief 查询末端 V/acc 参数 (0x477 Byte0=0x01, 应答0x478)
 */
uint8_t AgilexArm_QueryEndVacc(void);

/*============================ 碰撞防护 ============================*/

/**
 * @brief 设置六关节碰撞防护等级 (0x47A)
 * @param level[6] 每关节 0~8, 0=不检测碰撞, 值越大越灵敏
 */
uint8_t AgilexArm_SetCollisionLevel(const uint8_t level[6]);

/**
 * @brief 查询碰撞防护等级 (0x477 Byte0=0x02, 应答0x47B)
 */
uint8_t AgilexArm_QueryCollisionLevel(void);

/*============================ 末端负载 ============================*/

/**
 * @brief 设置末端负载等级 (0x477 Byte3=0xAE, Byte4)
 * @param load 0=空载 1=半载 2=满载
 */
uint8_t AgilexArm_SetPayload(uint8_t load);

/*============================ 夹爪接口 ============================*/

/**
 * @brief 夹爪综合控制 (0x159)
 * @param stroke_mm 行程 mm (0=完全闭合, 最大见夹爪型号70/100)
 * @param torque_Nm 夹持扭矩 N·m
 * @param enable    1=使能 0=失能
 * @param clear_err 1=清除夹爪错误
 */
uint8_t AgilexArm_GripperCtrl(float stroke_mm, float torque_Nm,
                              uint8_t enable, uint8_t clear_err);

/**
 * @brief 夹爪使能/失能(保持当前行程)
 */
uint8_t AgilexArm_GripperEnable(uint8_t enable);

/**
 * @brief 按行程百分比控制夹爪 0~100% (0%=闭合)
 */
uint8_t AgilexArm_GripperSetPercent(float percent, float torque_Nm);

/**
 * @brief 夹爪清错 + 使能一步完成
 */
uint8_t AgilexArm_GripperClearError(void);

/**
 * @brief 设置当前夹爪位置为零点 (Byte7=0xAE, Byte6=失能)
 * @note  设置成功后夹爪行程反馈变为 0
 */
uint8_t AgilexArm_GripperSetZero(void);

/**
 * @brief 设置夹爪/示教器参数 (0x47D)
 * @param stroke_pct   示教器行程系数 100~200 (%) 传 0 表示不修改
 * @param max_stroke_mm 夹爪最大控制行程 mm(小夹爪70/大夹爪100) 传 0 不修改
 * @param friction     示教器摩擦系数 1~10 传 0 不修改
 */
uint8_t AgilexArm_SetGripperParams(uint8_t stroke_pct,
                                   uint8_t max_stroke_mm, uint8_t friction);

/*============================ 0x48X 周期反馈开关 ============================*/

/**
 * @brief 开/关 1~6号关节末端速度/加速度周期反馈(0x481~0x486)
 * @param on 1=开启 0=关闭
 */
uint8_t AgilexArm_SetJointEndVaccFeedback(uint8_t on);

/*============================ 组合初始化 ============================*/

/**
 * @brief 单臂基础上电初始化序列(阻塞式, 内部含简单延时)
 *        步骤: 清错 -> 使能全部关节 -> 设置末端V/acc -> 设置碰撞等级 -> 进CAN模式
 * @param timeout_ms 总超时
 * @return 0=成功
 * @note  需外部提供 delay_ms() (SYSTEM/delay) 与机械臂上电完成
 */
uint8_t AgilexArm_BasicInit(void);

/**
 * @brief 回零位: MOVE J 运动到六关节全零角度(上电初始化姿态)
 * @param speed_pct  MOVE J 速度百分比 1~100, 建议 15~30
 * @param timeout_ms 等待到达超时 ms, 建议 >= 10000
 * @return 0=到达零点 1=下发失败 2=超时 3=机械臂报故障 4=无关节角反馈
 * @note  阻塞式, 仅在调度器启动前(Hard_devInit)调用;
 *        返回非0时不要进入摇杆控臂
 * @warning 全零姿态跨度可能很大, 首调请低速并确认路径无干涉
 */
uint8_t AgilexArm_MoveToJointZero(uint8_t speed_pct, uint16_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* __AGILEX_ARM_H */
