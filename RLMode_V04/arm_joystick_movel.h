/**
 * ******************************************************************************
 * @file    arm_joystick_movel.h
 * @brief   摇杆操控机械臂末端 X/Y 平面复合平移(位姿模式)
 * ******************************************************************************
 * 与 arm_joystick(关节模式)相互独立, 任务表二选一, 不可同时运行
 * (两个模块都读 CAN1 MFCM 上行的同一组摇杆, 同时跑会互相抢目标)。
 * 本模块摇杆源为 g_mfcm_rx_data.fields.joystic_x / joystic_y(已清偏移)。
 *
 * 模式开关: 仅当 CAN1 上行 RK3576 节点(ID=0x04)的 RK_Mode_Cmd == 3 时
 *           摇杆控臂才生效; 底盘/座椅等其他模式下本模块不发出任何机械臂指令。
 *
 * 控制方式(跟随式, 不积分):
 *   每 JOGM_SEND_MS: 目标 = 当前反馈位姿 + 摇杆方向 x JOGM_LEAD_MM
 *                    -> 0x152~0x154 写目标位姿 -> 0x151(CAN, MOVE模式, 速度%)
 *   Z 在推杆起始沿锁存; 姿态默认取最新反馈(JOGM_LOCK_ORIENT=1 时锁存)。
 *
 * 限位语义(两类不同事件, 代码分开处理):
 *   1) 实际关节角顶到硬限位(固件不报错):
 *      臂钳住不动, 而固件那个"朝不可达目标运动"的指令永远不会完成,
 *      期间新目标被忽略 -> 表现为"任意方向都推不动"。
 *      对策: 顶住超时后自动"冲刷"——发一帧 目标=当前位姿 并触发,
 *      这个零长运动立即完成, 挂起的不可达运动被终结, 指令接收解锁;
 *   2) 目标解越限(arm:2 无解 / arm:4 目标角度超限, 状态锁存):
 *      进 HOLD 自动恢复: 清错 -> 目标冲刷(目标=当前位姿, 只写不触发)
 *      -> 重新使能 -> 入场帧, 连续正常 JOGM_HOLD_OK_CNT 拍后确认恢复;
 *      恢复后方向门闩: 与故障同向仍拒绝(解仍越限), 换向/反向/换轴立即放行。
 *
 * 工作区安全:
 *   - 奇异区(径向 < JOGM_RADIAL_MIN_MM): 只允许"远离轴线"的运动;
 *   - 工作区方框(|X|/|Y| <= JOGM_XY_MAX_MM): 界内正常运动;
 *     推杆起始沿若当前位姿已在方框外, 拒绝进入运动(m:4 提示) ——
 *     防止绝对钳位把目标从界外"拽回"边界造成一次性大位移瞬移,
 *     需先用关节模式把臂挪回界内再操作。
 *
 * 任务表配置(替换 Task_ArmJog):
 *   {0, 5,  0, Task_CanTrans},
 *   {0, 10, 0, Task_ArmJogM},
 * ******************************************************************************
 */
#ifndef __ARM_JOYSTICK_MOVEL_H__
#define __ARM_JOYSTICK_MOVEL_H__

#include <stdint.h>
#include "agilex_arm.h"

#ifdef __cplusplus
extern "C" {
#endif

/*============================ 可配置参数 ============================*/

#define JOGM_TASK_MS            10u     /* 任务周期ms(与任务表一致)         */

/* 摇杆控臂使能模式: RK3576 上行 RK_Mode_Cmd 等于该值时才允许控臂 */
#define JOGM_RK_MODE_ARM        3u

/* 方向开关阈值(滤波输出域 ±10000) */
#define JOGM_DIR_THRESHOLD      800

/* 摇杆->末端轴映射(按需求定义):
 *   摇杆 +Y -> 臂 +X ; 摇杆 -Y -> 臂 -X
 *   摇杆 +X -> 臂 -Y ; 摇杆 -X -> 臂 +Y
 * 方向反了只改对应符号 */
#define JOGM_ARMX_FROM_Y        (1)     /* 臂X = 摇杆Y x 该符号             */
#define JOGM_ARMY_FROM_X        (-1)    /* 臂Y = 摇杆X x 该符号             */

/* 发送间隔ms: 目标以实际位姿为基准, 每该周期重算一次。
 * 10ms 级重发会不停打断速度规划 -> 抖动; 40ms 级足够平滑 */
#define JOGM_SEND_MS            40u

/* 目标领先实际位姿的距离(mm): 恒定给该值, 臂就持续朝该方向走 */
#define JOGM_LEAD_MM            2.0f

/* 目标变化小于该值则不再重复下发(避免顶着限位反复触发) */
#define JOGM_RESEND_EPS_MM      0.5f

/* 是否锁存姿态: 0=每帧用最新反馈的姿态(推荐)
 *   1=推杆起始沿姿态锁死。锁死姿态时, 固件要用腕部大幅补偿才能同时满足
 *     位置+姿态, 易把 J5/J6 的"目标角"推到限位外 -> arm:4 */
#define JOGM_LOCK_ORIENT        0

/* 运动模式: MOVE P(点位, 关节空间插值, 小步长下观感与直线几乎一致但更宽容)
 *           MOVE L(直线, 姿态约束严格, 近限位/近奇异易报 arm:2/arm:4) */
#define JOGM_MOVE_MODE          ARM_MOVE_P

/* 速度模式切换:
 *   0 = 行程调速: speed% = MIN + mag x (MAX - MIN),
 *       步长 = 行程量 x JOGM_LEAD_MM (轻推小步慢走, 满推大步快走);
 *   1 = 固定速度: speed% = JOGM_SPEED_FIXED_PCT,
 *       步长 = 恒 JOGM_LEAD_MM (方向取符号量, 任意行程平滑, 便于对位) */
#define JOGM_SPEED_FIXED        1

/* 固定速度值(JOGM_SPEED_FIXED=1 时生效, 0~100) */
#define JOGM_SPEED_FIXED_PCT    25u

/* 行程调速: 摇杆归一化行程 mag(死区外 0~1) 线性映射到 0x151 byte2:
 *   speed% = MIN + mag * (MAX - MIN)
 * 轻微推杆 -> 低速爬行; 满行程 -> MAX% 全速 */
#define JOGM_SPEED_MIN_PCT      10u
#define JOGM_SPEED_MAX_PCT      40u

/* 速度变化超过该百分点时, 即使目标位置未变也重发,
 * 保证"推得越狠走得越快"实时生效 */
#define JOGM_SPEED_RESEND_DELTA 8u

/* ---- 工作区/奇异区保护 ---- */
/* 硬门槛: 末端径向距基座轴线小于该值时, 只允许"远离轴线"的运动。
 * 实测: 径向57mm时MOVE P解越限(arm:4), 98mm可正常作业, 取100留余量 */
#define JOGM_RADIAL_MIN_MM      100.0f
/* |X|/|Y| 上限: 腕部理论最大伸展约660mm(DH: 338+321),
 * 取600保证XY尽可能大, 同时保留60mm余量(完全伸直区刚度差/保持电流大) */
#define JOGM_XY_MAX_MM          600.0f

/* 位姿反馈超时ms */
#define JOGM_FB_TIMEOUT_MS      300u

/* Z 反馈与锁存值偏差超过该值 -> 外部干扰, 重新锁存 */
#define JOGM_Z_RELATCH_MM       30.0f

/* HOLD态恢复序列(清错+目标冲刷+使能+入场帧)的周期ms */
#define JOGM_HOLD_RESET_MS      500u

/* HOLD恢复确认: 机械臂状态连续正常达该周期数才退出HOLD(防抖动) */
#define JOGM_HOLD_OK_CNT        5u

/* 顶住检测: 已下发目标超过该时长末端位移 < 容差 -> 视为"顶住限位"
 * (纯机械限位接触固件不报错, 只能靠位移判断) */
#define JOGM_STUCK_MS           1000u
#define JOGM_STUCK_TOL_MM       1.0f

/* 顶住冲刷: 顶住持续超过该时长, 发一帧"目标=当前位姿"并触发,
 * 终结固件挂起的不可达运动, 解锁新指令 (见文件头说明) */
#define JOGM_STUCK_FLUSH_MS     400u

/*============================ 运行状态 ============================*/

#define ARMJOGM_STATE_WAIT      0u      /* 等位姿反馈                      */
#define ARMJOGM_STATE_READY     1u      /* 正常控臂                       */
#define ARMJOGM_STATE_HOLD      2u      /* 故障保持(自动恢复, 换向放行)    */
#define ARMJOGM_STATE_FB_BAD    3u      /* 位姿反馈不可信, 一帧不发        */
#define ARMJOGM_STATE_OOB       4u      /* 近轴(仅许向外)或工作区方框外(拒运动) */

/*============================ 对外接口 ============================*/

/**
 * @brief 初始化(非阻塞): 复位状态, 等位姿反馈后进入READY
 * @note  在 Hard_devInit() 机械臂上电流程之后调用一次(替代 ArmJog_Init)
 */
void ArmJogM_Init(void);

/**
 * @brief 摇杆控臂任务(任务表周期 JOGM_TASK_MS, 完全非阻塞)
 * @note  仅 RK_Mode_Cmd == JOGM_RK_MODE_ARM 时生效; 其他模式直接返回,
 *        不发任何机械臂指令
 */
void ArmJogM_Task(void);

/**
 * @brief 当前运行状态: ARMJOGM_STATE_xxx
 */
uint8_t ArmJogM_GetState(void);

/**
 * @brief 读取最近一次下发的目标 X/Y(调试用, 单位mm)
 */
void ArmJogM_GetTgtXY(float *x, float *y);

/**
 * @brief 读取锁存的 Z(调试用, 单位mm)
 */
float ArmJogM_GetLatchZ(void);

/**
 * @brief 是否处于"顶住限位"状态(已下发目标但末端长时间未动)
 */
uint8_t ArmJogM_IsStuck(void);

/**
 * @brief 最近一次下发的速度百分比(行程调速结果, 0x151 byte2)
 */
uint8_t ArmJogM_GetSpeed(void);

#ifdef __cplusplus
}
#endif

#endif /* __ARM_JOYSTICK_MOVEL_H__ */
