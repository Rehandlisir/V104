/**
 * ******************************************************************************
 * @file    arm_joystick_movel.c
 * @brief   摇杆操控机械臂末端 X/Y 平面复合平移(跟随式位姿控制)
 * ******************************************************************************
 * 每 JOGM_SEND_MS:
 *   目标 = 当前反馈位姿(X/Y) + 摇杆方向 x JOGM_LEAD_MM
 *        -> 0x152~0x154 写目标位姿
 *        -> 0x151 (CAN 模式, JOGM_MOVE_MODE, 速度%)
 *
 * 摇杆来源: CAN1 上行 MFCM 节点(ID=0x02)的 joystic_x / joystic_y,
 *           该数据已由其他模块完成清偏移处理, 本模块不再做零点修正;
 *           MFCM 节点离线时按中位(0)处理, 即停止发帧。
 *
 * 模式开关: CAN1 上行 RK3576 节点(ID=0x04)的 RK_Mode_Cmd == 3 时才允许
 *           摇杆控臂; 非 3(RK 节点离线亦按非 3 处理)时本模块不发任何
 *           机械臂指令, 并回到 WAIT 重新锁存位姿, 防止切换回来后沿用旧目标。
 *
 * 关键设计:
 *   1) 目标以"当前反馈"为基准, 只领先 JOGM_LEAD_MM(2mm):
 *      IK 永远在当前位置附近求解, 不会因为目标跑远而解出越限关节角;
 *   2) 发送周期 40ms 而不是 10ms: 10ms 级重发会不停打断速度规划, 抖动;
 *   3) 松开 = 直接停发, 不发"目标=当前位姿"的停止帧:
 *      臂若贴着关节限位, 该帧的 IK 解可能落到限位外 -> arm:4;
 *   4) 目标未变化(顶住限位)时不重复下发, 避免反复触发保护;
 *   5) 实际关节角顶到硬限位(固件不报错)时, 固件"朝不可达目标的运动"
 *      永远不会完成, 期间新目标全部被忽略 —— "任意方向都推不动"的根因。
 *      顶住持续 JOGM_STUCK_FLUSH_MS 后自动冲刷: 发一帧 目标=当前位姿
 *      并触发, 零长运动立即完成, 挂起的不可达运动被终结, 指令解锁;
 *   6) arm:2/arm:4 恢复时, 必须先把"目标=当前位姿"写回臂内再入场:
 *      否则入场帧会让固件重新校验那个越限目标, 再次报错, 死循环。
 * ******************************************************************************
 */
#include "arm_joystick_movel.h"
#include "can.h"
#include <string.h>
#include <math.h>

typedef struct
{
    uint8_t  state;         /* ARMJOGM_STATE_xxx                            */
    uint8_t  active;        /* 1=本次推杆进行中                             */
    uint8_t  dir_gate;      /* 1=故障恢复方向门闩(见 blk_d1/blk_d2)         */
    uint8_t  sent_once;     /* 1=本次推杆已发过帧                           */
    uint8_t  ok_cnt;        /* HOLD恢复确认计数                             */
    uint8_t  stuck;         /* 1=顶住限位(末端长时间未动)                   */
    uint8_t  stuck_cnt;     /* 连续顶住检测次数(每JOGM_SEND_MS计一次)        */
    int8_t   blk_d1;        /* 报故障时摇杆X方向(恢复后放行判断)             */
    int8_t   blk_d2;        /* 报故障时摇杆Y方向                             */
    int8_t   last_d1;       /* 最近一次非零摇杆X方向                         */
    int8_t   last_d2;       /* 最近一次非零摇杆Y方向                         */
    float    z_latch;       /* 锁存的末端Z(mm)                              */
    float    r_latch[3];    /* 锁存的RX/RY/RZ(deg)                          */
    float    tgt_x;         /* 最近下发的目标X(mm)                          */
    float    tgt_y;         /* 最近下发的目标Y(mm)                          */
    float    last_x;        /* 上一次真正发出的目标X(mm)                     */
    float    last_y;        /* 上一次真正发出的目标Y(mm)                     */
    float    ref_x;         /* 顶住检测参考位姿X(下发时记录)                 */
    float    ref_y;         /* 顶住检测参考位姿Y                             */
    uint8_t  last_speed;    /* 上次下发的速度百分比                          */
    uint16_t tick;          /* 任务节拍                                     */
    uint16_t send_tick;     /* 上次下发时刻                                 */
    uint16_t hold_tick;     /* HOLD态上次恢复尝试时刻                       */
    uint16_t fb_miss;       /* 连续未收到位姿反馈的周期数                   */
} ArmJogM_Ctx;

static ArmJogM_Ctx jogm;

/*======================== 调试观测 ========================*/

uint8_t ArmJogM_GetState(void) { return jogm.state; }

void ArmJogM_GetTgtXY(float *x, float *y)
{
    if (x) *x = jogm.tgt_x;
    if (y) *y = jogm.tgt_y;
}

float ArmJogM_GetLatchZ(void) { return jogm.z_latch; }

uint8_t ArmJogM_IsStuck(void) { return jogm.stuck; }

uint8_t ArmJogM_GetSpeed(void) { return jogm.last_speed; }

/*======================== 内部函数 ========================*/

/**
 * @brief  摇杆单轴处理: 死区 + 归一化行程, 返回 -1.0~+1.0
 * @note   死区(JOGM_DIR_THRESHOLD)内返回 0; 满行程(±10000)返回 ±1.0,
 *         用于方向计算与 0x151 速度百分比行程调速
 */
static float joy_axis(int16_t v)
{
    if (v >  JOGM_DIR_THRESHOLD)
    {
        return  (float)(v - JOGM_DIR_THRESHOLD) /
                (float)(10000 - JOGM_DIR_THRESHOLD);
    }
    if (v < -JOGM_DIR_THRESHOLD)
    {
        return -(float)(-v - JOGM_DIR_THRESHOLD) /
                (float)(10000 - JOGM_DIR_THRESHOLD);
    }
    return 0.0f;
}

/**
 * @brief  取浮点方向符号: >0 返回 1, <0 返回 -1, 否则 0
 */
static int8_t fsgn(float v)
{
    if (v > 0.0f) return  1;
    if (v < 0.0f) return -1;
    return 0;
}

/**
 * @brief  机械臂状态是否允许控臂
 */
static uint8_t arm_condition_ok(const AgilexArm_Status *st)
{
    if (st->ctrl_mode != ARM_CTRL_MODE_CAN &&
        st->ctrl_mode != ARM_CTRL_MODE_STANDBY)      return 0;
    if (st->arm_state != ARM_STATE_OK)               return 0;
    if ((st->fault_code & 0x3F3Fu) != 0u)            return 0;
    return 1u;
}

/**
 * @brief  摇杆控臂模式是否使能
 * @return 1: RK3576 在线且 RK_Mode_Cmd == JOGM_RK_MODE_ARM; 否则 0
 * @note   RK 节点离线时其数据已被巡检任务清零, 同样视为不允许控臂
 */
static uint8_t arm_joy_mode_enabled(void)
{
    if (!CAN1_NodeOnline(CAN1_NODE_RK3576)) return 0u;
    return (g_rk_rx_data.fields.RK_Mode_Cmd == JOGM_RK_MODE_ARM) ? 1u : 0u;
}

/**
 * @brief  模式未使能时清除运动意图, 回到 WAIT 等待重新入场
 * @note   切换回来后重新锁存当前位姿并写"目标=当前", 避免沿用旧目标突跳
 */
static void arm_joy_mode_disable(void)
{
    jogm.active    = 0u;
    jogm.sent_once = 0u;
    jogm.dir_gate  = 0u;
    jogm.stuck     = 0u;
    jogm.stuck_cnt = 0u;
    jogm.fb_miss   = 0u;
    jogm.ok_cnt    = 0u;
    jogm.blk_d1    = 0;
    jogm.blk_d2    = 0;
    jogm.last_d1   = 0;
    jogm.last_d2   = 0;
    jogm.send_tick = jogm.tick;
    jogm.state     = ARMJOGM_STATE_WAIT;
}

/**
 * @brief  径向距离(距基座回转轴线)
 */
static float radial_of(float x, float y)
{
    return sqrtf(x * x + y * y);
}

/**
 * @brief  下发一帧: 先目标位姿(0x152~0x154), 再模式触发(0x151, 带速度%)
 * @note   协议 5~7 步均为"先更新目标点, 再发0x151设置模式与速度";
 *         若先发0x151, 臂会按上一刻目标判为"已到达", 完全不动作。
 */
static void send_frame_pose(float x, float y, float z,
                            float rx, float ry, float rz, uint8_t speed_pct)
{
    AgilexArm_SetPoseTarget(x, y, z, rx, ry, rz);
    AgilexArm_SetCtrlMode(ARM_CTRL_MODE_CAN, JOGM_MOVE_MODE, speed_pct);
}

/**
 * @brief  只写目标位姿帧, 不触发运动(建立"目标=实际"基准/冲刷坏目标)
 */
static void write_target_only(float x, float y, float z,
                              float rx, float ry, float rz)
{
    AgilexArm_SetPoseTarget(x, y, z, rx, ry, rz);
}

/**
 * @brief  用当前反馈位姿锁存Z/姿态/目标
 */
static void latch_from(const float cur[6])
{
    jogm.z_latch    = cur[2];
    jogm.r_latch[0] = cur[3];
    jogm.r_latch[1] = cur[4];
    jogm.r_latch[2] = cur[5];
    jogm.tgt_x      = cur[0];
    jogm.tgt_y      = cur[1];
    jogm.last_x     = cur[0];
    jogm.last_y     = cur[1];
}

/**
 * @brief  进入READY: 锁存位姿, 并把"目标=当前"写入臂内(不触发运动)
 */
static void enter_ready(const float cur[6])
{
    latch_from(cur);
    write_target_only(cur[0], cur[1], cur[2], cur[3], cur[4], cur[5]);

    jogm.active    = 0u;
    jogm.sent_once = 0u;
    jogm.fb_miss   = 0u;
    jogm.ok_cnt    = 0u;
    jogm.state     = (radial_of(cur[0], cur[1]) < JOGM_RADIAL_MIN_MM)
                     ? ARMJOGM_STATE_OOB : ARMJOGM_STATE_READY;
}

/*======================== 对外接口 ========================*/

void ArmJogM_Init(void)
{
    memset(&jogm, 0, sizeof(jogm));
    jogm.state = ARMJOGM_STATE_WAIT;
}

/**
 * @brief  摇杆控臂任务(周期 JOGM_TASK_MS, 完全非阻塞)
 */
void ArmJogM_Task(void)
{
    const AgilexArm_Status *st = AgilexArm_GetStatus();
    float cur[6];

    jogm.tick++;

    /* ==================== 模式门控 ====================
     * RK_Mode_Cmd != 3 时摇杆交给底盘/座椅, 本模块一帧都不发 */
    if (!arm_joy_mode_enabled())
    {
        arm_joy_mode_disable();
        return;
    }

    /* ==================== WAIT: 等第一轮位姿反馈 ==================== */
    if (jogm.state == ARMJOGM_STATE_WAIT)
    {
        if (!st->pose_updated) return;
        AgilexArm_ClearPoseUpdated();

        cur[0] = st->pose[0]; cur[1] = st->pose[1]; cur[2] = st->pose[2];
        cur[3] = st->pose[3]; cur[4] = st->pose[4]; cur[5] = st->pose[5];
        enter_ready(cur);
        return;
    }

    /* ==================== HOLD: 故障保持(自动恢复) ==================== */
    if (jogm.state == ARMJOGM_STATE_HOLD)
    {
        /* 周期尝试恢复(除清错外均无运动意图):
         *   1) 0x471(7,byte5=0xAE) 清除关节错误;
         *   2) 0x152~0x154 写"目标=当前位姿"(只写不触发) —— 关键!
         *      臂内锁存的还是那个越限目标, 不冲刷掉, 后面的入场帧会让
         *      固件重新校验它 -> 再次报错 -> 死循环;
         *   3) 0x471(7,使能) 重新使能;
         *   4) 0x151(1,0,0) 进入CAN控制模式(0速入场帧)。 */
        if ((uint16_t)(jogm.tick - jogm.hold_tick) >=
            (JOGM_HOLD_RESET_MS / JOGM_TASK_MS))
        {
            jogm.hold_tick = jogm.tick;
            AgilexArm_ClearJointError(7u);
            write_target_only(st->pose[0], st->pose[1], st->pose[2],
                              st->pose[3], st->pose[4], st->pose[5]);
            AgilexArm_SetMotorEnable(7u, 1u);
            AgilexArm_SetCtrlMode(ARM_CTRL_MODE_CAN, ARM_MOVE_P, 0u);
        }

        /* 连续 JOGM_HOLD_OK_CNT 拍状态正常才确认恢复(防边界抖动) */
        if (arm_condition_ok(st) && st->pose_updated)
        {
            AgilexArm_ClearPoseUpdated();
            if (++jogm.ok_cnt >= JOGM_HOLD_OK_CNT)
            {
                cur[0] = st->pose[0]; cur[1] = st->pose[1];
                cur[2] = st->pose[2]; cur[3] = st->pose[3];
                cur[4] = st->pose[4]; cur[5] = st->pose[5];

                enter_ready(cur);
                jogm.dir_gate = 1u;     /* 换向才放行, 防同向反复撞 */
            }
        }
        else
        {
            jogm.ok_cnt = 0u;
        }
        return;
    }

    /* ==================== READY / OOB(近轴) ==================== */

    if (!arm_condition_ok(st))
    {
        /* 记录报故障瞬间的摇杆方向; 恢复后同向仍拒绝(解仍越限),
         * 换向/反向/换轴立即放行(新目标可达) */
        jogm.blk_d1   = jogm.last_d1;
        jogm.blk_d2   = jogm.last_d2;
        jogm.dir_gate = 1u;
        jogm.state    = ARMJOGM_STATE_HOLD;
        jogm.active   = 0u;
        jogm.fb_miss  = 0u;
        return;
    }

    /* ---- 位姿反馈新鲜度 ---- */
    if (st->pose_updated)
    {
        AgilexArm_ClearPoseUpdated();
        jogm.fb_miss = 0u;
    }
    else if (++jogm.fb_miss > (JOGM_FB_TIMEOUT_MS / JOGM_TASK_MS))
    {
        return;                     /* 反馈中断: 冻结, 不拿陈旧数据规划 */
    }

    cur[0] = st->pose[0]; cur[1] = st->pose[1]; cur[2] = st->pose[2];
    cur[3] = st->pose[3]; cur[4] = st->pose[4]; cur[5] = st->pose[5];

    /* ---- 空闲时: Z 与锁存值偏差过大 -> 外部干扰, 重新锁存 ---- */
    if (!jogm.active && fabsf(cur[2] - jogm.z_latch) > JOGM_Z_RELATCH_MM)
    {
        latch_from(cur);
        return;
    }

    {
        float radial_cur = radial_of(cur[0], cur[1]);

        /* ---- 摇杆行程(死区+归一化 -1.0~+1.0)与轴映射 ----
         * 摇杆+Y -> 臂+X ; 摇杆+X -> 臂-Y (方向定义见 JOGM_ARMX_FROM_Y/
         * JOGM_ARMY_FROM_X) */
        int16_t joy_x = 0;
        int16_t joy_y = 0;

        /* 摇杆来自 CAN1 MFCM 上行节点, 已由其他模块清偏移;
         * 节点离线(CAN1_NodeMonitor_Task 超时清零)时按中位处理 */
        if (CAN1_NodeOnline(CAN1_NODE_MFCM))
        {
            joy_x = g_mfcm_rx_data.fields.joystic_x;
            joy_y = g_mfcm_rx_data.fields.joystic_y;
        }

        float jx  = joy_axis(joy_x);
        float jy  = joy_axis(joy_y);
        float fx  = jy * (float)JOGM_ARMX_FROM_Y;
        float fy  = jx * (float)JOGM_ARMY_FROM_X;

        /* 方向门闩/限位判断用的离散符号 */
        int8_t d1 = fsgn(fx);
        int8_t d2 = fsgn(fy);

        /* ---- 行程 mag(0~1), 目标方向步长(ux,uy), 速度 spd ----
         * JOGM_SPEED_FIXED=1: 步长恒为 JOGM_LEAD_MM(方向符号量), 速度固定;
         * JOGM_SPEED_FIXED=0: 步长/速度均随行程线性变化 */
        float   mag = fmaxf(fabsf(fx), fabsf(fy));      /* 0.0 ~ 1.0 */
        float   ux, uy;
        uint8_t spd;

#if JOGM_SPEED_FIXED
        ux  = (mag > 0.0f) ? fx / mag : 0.0f;
        uy  = (mag > 0.0f) ? fy / mag : 0.0f;
        spd = JOGM_SPEED_FIXED_PCT;
#else
        ux  = fx;
        uy  = fy;
        spd = (uint8_t)(JOGM_SPEED_MIN_PCT +
                        mag * (float)(JOGM_SPEED_MAX_PCT -
                                      JOGM_SPEED_MIN_PCT));
#endif

        /* ---- 工作区方框检查: 当前位姿已在 |X|/|Y| 上限之外 ----
         * 界外时绝对钳位会把目标"拽回"边界, 造成一次性大位移瞬移,
         * 因此界外拒绝进入运动(见下方推杆起始沿检查),
         * 需先用关节模式把臂挪回界内 */
        uint8_t out_box = (fabsf(cur[0]) > JOGM_XY_MAX_MM ||
                           fabsf(cur[1]) > JOGM_XY_MAX_MM);

        jogm.state = (radial_cur < JOGM_RADIAL_MIN_MM || out_box)
                     ? ARMJOGM_STATE_OOB : ARMJOGM_STATE_READY;

        /* ---- 记录最近非零方向(供故障时判断"顶着哪个方向") ---- */
        if (d1 != 0 || d2 != 0)
        {
            jogm.last_d1 = d1;
            jogm.last_d2 = d2;
        }

        /* ---- 回中: 直接停发(不发停止帧), 臂走完手上那一小步自然停 ---- */
        if (d1 == 0 && d2 == 0)
        {
            jogm.active    = 0u;
            jogm.sent_once = 0u;
            jogm.dir_gate  = 0u;
            return;
        }

        /* ---- 故障恢复方向门闩:
         *   同向仍顶着刚越限的方向 -> 拒绝(目标解仍越限, 发了只会再撞);
         *   换向/反向/换轴 -> 目标已可达, 立即放行, 无需先回中。 */
        if (jogm.dir_gate)
        {
            int16_t dot = (int16_t)d1 * (int16_t)jogm.blk_d1
                        + (int16_t)d2 * (int16_t)jogm.blk_d2;

            if (dot > 0) return;            /* 同向: 仍顶住 */
            jogm.dir_gate = 0u;             /* 换向: 放行 */
        }

        /* ---- 推杆起始沿: 重新锁存Z/姿态(目标以实际位姿为基准) ----
         * 起始沿先查工作区方框: 当前位姿在界外时拒绝进入运动,
         * 防止绝对钳位把目标从界外"拽回"边界造成大位移瞬移;
         * 需先用关节模式把臂挪回界内(状态保持 m:4 提示) */
        if (!jogm.active)
        {
            if (out_box) return;
            latch_from(cur);
            jogm.active = 1u;
        }

        /* ---- 发送节拍 ---- */
        if ((uint16_t)(jogm.tick - jogm.send_tick) * JOGM_TASK_MS
                < JOGM_SEND_MS)
        {
            return;
        }

        /* ---- 顶住检测(纯机械限位固件不报错, 靠位移判断) ---- */
        jogm.stuck = 0u;
        if (jogm.sent_once &&
            (uint16_t)(jogm.tick - jogm.send_tick) * JOGM_TASK_MS
                > JOGM_STUCK_MS)
        {
            float sdx = cur[0] - jogm.ref_x;
            float sdy = cur[1] - jogm.ref_y;

            if (sqrtf(sdx * sdx + sdy * sdy) < JOGM_STUCK_TOL_MM)
            {
                jogm.stuck = 1u;
            }
        }
        if (jogm.stuck)
        {
            if (jogm.stuck_cnt < 255u) jogm.stuck_cnt++;
        }
        else
        {
            jogm.stuck_cnt = 0u;
        }

        /* ---- 顶住冲刷: 目标=当前位姿并触发, 终结固件挂起的
         * 不可达运动(motion_state 回0), 解锁新指令接收 ---- */
        if (jogm.stuck &&
            (uint16_t)jogm.stuck_cnt * JOGM_SEND_MS >= JOGM_STUCK_FLUSH_MS)
        {
            send_frame_pose(cur[0], cur[1], cur[2],
                            cur[3], cur[4], cur[5], spd);
            jogm.send_tick = jogm.tick;
            jogm.ref_x     = cur[0];
            jogm.ref_y     = cur[1];
            jogm.last_speed = spd;
            jogm.stuck_cnt = 0u;
            return;
        }

        {
            float nx = cur[0] + ux * JOGM_LEAD_MM;
            float ny = cur[1] + uy * JOGM_LEAD_MM;
            float nr;

            /* ---- 工作区钳位 ---- */
            if (nx >  JOGM_XY_MAX_MM) nx =  JOGM_XY_MAX_MM;
            if (nx < -JOGM_XY_MAX_MM) nx = -JOGM_XY_MAX_MM;
            if (ny >  JOGM_XY_MAX_MM) ny =  JOGM_XY_MAX_MM;
            if (ny < -JOGM_XY_MAX_MM) ny = -JOGM_XY_MAX_MM;

            nr = radial_of(nx, ny);

            if (radial_cur < JOGM_RADIAL_MIN_MM)
            {
                /* 已在圈内: 只允许远离轴线 */
                if (nr <= radial_cur) return;
            }
            else if (nr < JOGM_RADIAL_MIN_MM && nr > 0.0001f)
            {
                /* 将要压进圈内: 沿径向钳在圈上, 不再靠近 */
                float scale = JOGM_RADIAL_MIN_MM / nr;
                nx *= scale;
                ny *= scale;
            }

            /* ---- 目标未变且速度变化不足时不重复下发 ----
             * 速度变化超 JOGM_SPEED_RESEND_DELTA 也会重发,
             * 保证"推得越狠走得越快"实时生效 */
            if (jogm.sent_once &&
                fabsf(nx - jogm.last_x) < JOGM_RESEND_EPS_MM &&
                fabsf(ny - jogm.last_y) < JOGM_RESEND_EPS_MM &&
                (spd > jogm.last_speed ?
                     (spd - jogm.last_speed) :
                     (jogm.last_speed - spd)) < JOGM_SPEED_RESEND_DELTA)
            {
                return;
            }

            jogm.tgt_x      = nx;
            jogm.tgt_y      = ny;
            jogm.last_x     = nx;
            jogm.last_y     = ny;
            jogm.last_speed = spd;
            jogm.send_tick  = jogm.tick;
            jogm.sent_once  = 1u;
            jogm.ref_x      = cur[0];   /* 顶住检测参考位姿 */
            jogm.ref_y      = cur[1];

#if JOGM_LOCK_ORIENT
            send_frame_pose(nx, ny,
                            jogm.z_latch,
                            jogm.r_latch[0], jogm.r_latch[1], jogm.r_latch[2],
                            spd);
#else
            /* 姿态取最新反馈: 臂不需要为"保持姿态"做腕部补偿,
             * 目标解恒在当前构型附近, 不会出现"目标角度超限" */
            send_frame_pose(nx, ny,
                            jogm.z_latch,
                            cur[3], cur[4], cur[5],
                            spd);
#endif
        }
    }
}
