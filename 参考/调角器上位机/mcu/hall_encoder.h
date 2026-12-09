/**
 ****************************************************************************************************
 * @file        hall_encoder.h
 * @brief       单相霍尔编码器 —— 速度测量 + 位置记忆(纯驱动层, 不含任何通信/协议逻辑)
 *
 *  传感器: 单相开集(Open Collector)霍尔, 204 脉冲 / 轴 1 转, 占空比 50±15%
 *
 *  实现: TIM 输入捕获(CH1~CH4 均可用) + 1MHz 时基, 每个上升沿进一次 CCx 中断
 *        . 位置 : pulse += dir      单相霍尔无法自行辨向, dir 由调用者按驱动命令给出(+1/-1/0)
 *        . 速度 : T 法, rpm = 60e6 / (PPR x 脉冲周期us), 低速分辨率高; 另给 deg/s
 *        . 记忆 : pulse 由软件累计, 通过 dirty 标志通知"位置已变化, 需要掉电保存"
 *        . 限位 : 可选软限位(机械行程), 越界饱和并置 limit_hit, 防止计数跑飞
 *        . 诊断 : CCxOF(over-capture) 统计丢脉冲次数; 超时无脉冲判定停转
 *
 *  引脚(默认, 可在 s_map[] 中修改):
 *      CH0  PD12  TIM4_CH1     CH1  PD13  TIM4_CH2
 *      CH2  PA2   TIM2_CH3     CH3  PA3   TIM2_CH4
 *      CH4  PE8   TIM8_CH3     CH5  PE9   TIM8_CH4
 *
 *  用法(与上层完全无关, 任何工程直接调用即可):
 *      hall_init();                             // HAL_Init()/时钟配置之后调用一次
 *      while (1) { hall_task(); }               // 1ms 调用
 *
 *      hall_set_dir(0, +1);                     // 驱动正转时告知符号, 反转 -1, 停止 0
 *      int32_t p = hall_get_pulse(0);            // 位置(脉冲), 可正可负
 *      float   a = hall_get_angle(0);            // 位置(度)
 *      float   v = hall_get_rpm(0);              // 速度(r/min)
 *      if (hall_is_dirty(0)) { save_to_nvm(p); hall_mark_saved(0); }
 *
 *  注意:
 *      1. 开集输出必须上拉, 本模块默认打开 MCU 内部上拉;
 *      2. CubeMX 若已生成这三个定时器的中断入口, 把 HALL_CFG_IRQ_HANDLER 置 0,
 *         并把 stm32g4xx_it.c 里的 HAL_TIM_IRQHandler(&htimX) 换成 HALL_HTIMx
 *         (或者置 HALL_USE_CUBEMX_HANDLE = 1 直接复用 CubeMX 的句柄);
 *      3. 本文件实现了 HAL_TIM_IC_CaptureCallback, 工程内不能有第二个实现;
 *      4. 长时间关中断 / 擦写 Flash 会丢脉冲, 用 hall_get_lost() 监控。
 ****************************************************************************************************
 */
#ifndef __HALL_ENCODER_H
#define __HALL_ENCODER_H

#include "main.h"       /* HAL 头文件(CubeMX 工程); 若工程无 main.h, 改成 "./SYSTEM/sys/sys.h" */

/* ================================ 可配置区 ================================ */

#define HALL_CH_NUM             6               /* 通道数量 */
#define HALL_PPR_DEFAULT        204             /* 默认每转脉冲数(可由 hall_set_ppr 单独修改) */

#define HALL_TIMEBASE_HZ        1000000U        /* 捕获时基 1MHz -> 1 count = 1us */
#define HALL_TIM_CLK_HZ         170000000U      /* 定时器内核时钟(APBx 不分频 = 170MHz) */

#define HALL_IC_FILTER          0x8             /* 输入捕获数字滤波(fDTS/N 采样), 0=不滤波 */
#define HALL_TIMEOUT_MS         50              /* 无脉冲超时(ms): 超过则速度清零并判停转 */
#define HALL_RPM_FILTER_SHIFT   2               /* 速度一阶滤波系数 1/2^N, 0=不滤波 */

#define HALL_GPIO_PULLUP        1               /* 1=启用 MCU 内部上拉(开集霍尔需要) */

/* 编译开关 */
#define HALL_CFG_INIT_GPIO      1               /* 1=本模块初始化 GPIO */
#define HALL_CFG_INIT_TIM       1               /* 1=本模块初始化定时器 */
#define HALL_CFG_IRQ_HANDLER    1               /* 1=本模块提供 TIM2/TIM4/TIM8_CC 中断入口 */
#define HALL_CFG_HAL_CALLBACK   1               /* 1=本模块实现 HAL_TIM_IC_CaptureCallback */
#define HALL_USE_CUBEMX_HANDLE  0               /* 1=复用 CubeMX 生成的 htim2/htim4/htim8 */

/* GPIO 复用号: 与数据手册不符时只改这里 */
#ifndef HALL_AF_TIM2
#define HALL_AF_TIM2            GPIO_AF1_TIM2   /* PA2/PA3 */
#endif
#ifndef HALL_AF_TIM4
#define HALL_AF_TIM4            GPIO_AF2_TIM4   /* PD12/PD13 */
#endif
#ifndef HALL_AF_TIM8
/* 注意: G4 中 TIM8 分布在 AF2/AF3/AF4/AF5/AF6/AF9/AF10/AF11 多组,
 *       PE8/PE9 的实际复用号请用 CubeMX 或数据手册 Table 13 核对;
 *       若 CubeMX 已配置好引脚, 直接把 HALL_CFG_INIT_GPIO 置 0 更省事。 */
#define HALL_AF_TIM8            GPIO_AF4_TIM8
#endif

/* ================================ 数据结构 ================================ */

/**
 * @brief  单通道编码器数据(中断与 hall_task 维护, 上层只读)
 */
typedef struct
{
    uint8_t  ch;                    /* 通道号 0 ~ HALL_CH_NUM-1 */

    /* ---- 位置记忆 ---- */
    int32_t  pulse;                 /* 带方向的累计脉冲(位置), 可正可负 */
    int32_t  total;                 /* 不带方向的累计脉冲(只增), 自检/寿命统计用 */
    uint8_t  dirty;                 /* 1=位置自上次 hall_mark_saved() 后有变化 */

    /* ---- 软限位 ---- */
    uint8_t  limit_en;              /* 1=启用软限位 */
    uint8_t  limit_hit;             /* 1=已到限位(饱和中) */
    int32_t  limit_min;             /* 最小脉冲数(机械行程下限) */
    int32_t  limit_max;             /* 最大脉冲数(机械行程上限) */

    /* ---- 速度 ---- */
    uint16_t ppr;                   /* 本通道每转脉冲数 */
    uint32_t period_us;             /* 最近一个脉冲周期(us), 0=无有效脉冲 */
    float    rpm;                   /* 转速 r/min (已滤波) */
    float    dps;                   /* 转速 度/秒 */
    uint8_t  speed_valid;           /* 1=period_us 有效(刚换向后的第一个周期不算) */
    uint8_t  running;               /* 1=最近 HALL_TIMEOUT_MS 内有脉冲 */

    /* ---- 方向 ---- */
    int8_t   dir;                   /* 当前方向: +1 / -1 / 0(停止) */
    int8_t   last_dir;              /* 最近一次非零方向: 停止后的惯性/被动运动沿用它 */

    /* ---- 诊断 / 内部 ---- */
    uint32_t lost;                  /* over-capture 丢脉冲次数 */
    uint8_t  skip_period;           /* 内部: 换向后丢弃一次周期 */
    uint32_t last_ts;               /* 内部: 上次捕获时间戳(us) */
    uint32_t last_ms;               /* 内部: 上次脉冲的系统时间(HAL_GetTick) */
} hall_ch_t;

/* ================================ API ================================ */

/* ---- 生命周期 ---- */
void        hall_init(void);                            /* 初始化 GPIO/定时器/中断 */
void        hall_task(void);                            /* 主循环 1ms 调用: 更新速度/停转 */

/* ---- 方向(由调用者的驱动命令决定) ---- */
void        hall_set_dir(uint8_t ch, int8_t dir);       /* +1 正转 / -1 反转 / 0 停止 */
int8_t      hall_get_dir(uint8_t ch);

/* ---- 位置记忆 ---- */
int32_t     hall_get_pulse(uint8_t ch);                 /* 带方向脉冲数 */
float       hall_get_angle(uint8_t ch);                 /* 角度(度) = pulse * 360 / ppr */
float       hall_get_turns(uint8_t ch);                 /* 圈数     = pulse / ppr */
void        hall_set_pulse(uint8_t ch, int32_t pulse);  /* 直接写入位置(恢复掉电记忆用) */
void        hall_zero(uint8_t ch);                      /* 位置清零(零点标定) */
void        hall_zero_all(void);
void        hall_set_ppr(uint8_t ch, uint16_t ppr);     /* 修改每转脉冲数 */
uint16_t    hall_get_ppr(uint8_t ch);

/* ---- 位置记忆的掉电保存配合 ---- */
uint8_t     hall_is_dirty(uint8_t ch);                  /* 1=位置有变化, 需要保存 */
void        hall_mark_saved(uint8_t ch);                /* 保存完成后调用 */

/* ---- 软限位(机械行程保护, 可选) ---- */
void        hall_set_limit(uint8_t ch, int32_t min_pulse, int32_t max_pulse);
void        hall_disable_limit(uint8_t ch);
uint8_t     hall_is_limit(uint8_t ch);                  /* 1=当前处于限位饱和 */
void        hall_clear_limit(uint8_t ch);               /* 清除 limit_hit 标志 */

/* ---- 速度 ---- */
float       hall_get_rpm(uint8_t ch);                   /* r/min */
float       hall_get_dps(uint8_t ch);                   /* 度/秒 */
uint32_t    hall_get_period_us(uint8_t ch);             /* 脉冲周期(us), 0=无效 */
uint8_t     hall_is_running(uint8_t ch);                /* 1=有脉冲 */
uint8_t     hall_speed_valid(uint8_t ch);               /* 1=当前速度值可信 */

/* ---- 诊断 ---- */
uint32_t    hall_get_lost(uint8_t ch);                  /* 丢脉冲次数 */
int32_t     hall_get_total(uint8_t ch);                 /* 无方向累计脉冲 */
const char *hall_get_label(uint8_t ch);                 /* 通道标签, 用于日志 */
hall_ch_t  *hall_get_ch(uint8_t ch);                    /* 结构体指针(批量读取用) */

/* ---- 底层(一般不用直接调用) ---- */
void        hall_on_capture(TIM_TypeDef *inst, uint32_t channel, uint32_t captured_ts);
void        hall_error_hook(void);                      /* 初始化失败钩子, 可重写 */

#endif
