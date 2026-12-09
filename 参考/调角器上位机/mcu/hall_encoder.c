/**
 ****************************************************************************************************
 * @file        hall_encoder.c
 * @brief       单相霍尔编码器 —— 速度测量 + 位置记忆(纯驱动层)
 *
 *  时基: 170MHz / 170 = 1MHz, 1 count = 1us
 *        TIM2 : 32 位, ARR = 0xFFFFFFFF (约 71 分钟回绕)
 *        TIM4 : 16 位, ARR = 0xFFFF     (65.5ms 回绕, 由掩码差分自动处理)
 *        TIM8 : 16 位, ARR = 0xFFFF
 *
 *  中断负载(204 脉冲/转, 单相):
 *        60 rpm  -> 204 Hz/路, 6 路约 1.2 kHz -> CPU < 0.5%
 *        200 rpm -> 680 Hz/路, 6 路约 4.1 kHz -> CPU 约 1.2%
 ****************************************************************************************************
 */
#include "hall_encoder.h"
#include <string.h>

/* ============================== 内部定义 ============================== */

#if (HALL_TIM_CLK_HZ % HALL_TIMEBASE_HZ) != 0
#error "HALL_TIM_CLK_HZ 必须能被 HALL_TIMEBASE_HZ 整除"
#endif

#define HALL_PRESCALER      ((HALL_TIM_CLK_HZ / HALL_TIMEBASE_HZ) - 1U)

#if HALL_GPIO_PULLUP
#define HALL_GPIO_PULL      GPIO_PULLUP
#else
#define HALL_GPIO_PULL      GPIO_NOPULL
#endif

/** 逻辑通道 -> 定时器资源映射(硬件相关, 与上层业务无关) */
typedef struct
{
    TIM_TypeDef *inst;
    uint32_t     channel;
    uint32_t     mask;                  /* 0xFFFF = 16 位计数器 ; 0xFFFFFFFF = 32 位 */
    const char  *label;
} hall_map_t;

static const hall_map_t s_map[HALL_CH_NUM] =
{
    { TIM4, TIM_CHANNEL_1, 0x0000FFFFU, "CH0/PD12/TIM4_CH1" },
    { TIM4, TIM_CHANNEL_2, 0x0000FFFFU, "CH1/PD13/TIM4_CH2" },
    { TIM2, TIM_CHANNEL_3, 0xFFFFFFFFU, "CH2/PA2/TIM2_CH3"  },
    { TIM2, TIM_CHANNEL_4, 0xFFFFFFFFU, "CH3/PA3/TIM2_CH4"  },
    { TIM8, TIM_CHANNEL_3, 0x0000FFFFU, "CH4/PE8/TIM8_CH3"  },
    { TIM8, TIM_CHANNEL_4, 0x0000FFFFU, "CH5/PE9/TIM8_CH4"  }
};

static hall_ch_t s_hall[HALL_CH_NUM];

#if HALL_USE_CUBEMX_HANDLE
extern TIM_HandleTypeDef htim2;
extern TIM_HandleTypeDef htim4;
extern TIM_HandleTypeDef htim8;
#define HALL_HTIM2          htim2
#define HALL_HTIM4          htim4
#define HALL_HTIM8          htim8
#else
static TIM_HandleTypeDef s_htim2;
static TIM_HandleTypeDef s_htim4;
static TIM_HandleTypeDef s_htim8;
#define HALL_HTIM2          s_htim2
#define HALL_HTIM4          s_htim4
#define HALL_HTIM8          s_htim8
#endif

/* ============================== 内部工具 ============================== */

/** 通道号 -> 捕获溢出标志(SR.CCxOF) */
static uint32_t hall_of_mask(uint32_t channel)
{
    switch (channel)
    {
    case TIM_CHANNEL_1: return TIM_SR_CC1OF;
    case TIM_CHANNEL_2: return TIM_SR_CC2OF;
    case TIM_CHANNEL_3: return TIM_SR_CC3OF;
    default:            return TIM_SR_CC4OF;
    }
}

/** 按 (定时器, 通道) 反查逻辑通道号, 找不到返回 -1 */
static int hall_find(TIM_TypeDef *inst, uint32_t channel)
{
    uint8_t i;
    for (i = 0; i < HALL_CH_NUM; i++)
    {
        if ((s_map[i].inst == inst) && (s_map[i].channel == channel))
        {
            return (int)i;
        }
    }
    return -1;
}

/** 定时器基址 -> 句柄 */
static TIM_HandleTypeDef *hall_handle(TIM_TypeDef *inst)
{
    if (inst == TIM2) { return &HALL_HTIM2; }
    if (inst == TIM4) { return &HALL_HTIM4; }
    if (inst == TIM8) { return &HALL_HTIM8; }
    return NULL;
}

/** 位置累加 + 软限位饱和(在中断里调用, 只做加减和比较) */
static void hall_apply_delta(hall_ch_t *h, int32_t d)
{
    int32_t p = h->pulse + d;

    if (h->limit_en)
    {
        if (p <= h->limit_min)
        {
            p = h->limit_min;
            h->limit_hit = 1;
        }
        else if (p >= h->limit_max)
        {
            p = h->limit_max;
            h->limit_hit = 1;
        }
        else
        {
            h->limit_hit = 0;           /* 回到行程内部, 自动解除 */
        }
    }

    if (p != h->pulse)
    {
        h->pulse = p;
        h->dirty = 1;
    }
}

/** 初始化失败钩子(默认死循环, 可在用户代码里重写) */
__weak void hall_error_hook(void)
{
    while (1)
    {
    }
}

/* ============================== GPIO / 定时器初始化 ============================== */

static void hall_gpio_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();

    gpio.Mode  = GPIO_MODE_AF_PP;
    gpio.Pull  = HALL_GPIO_PULL;            /* 开集输出必须上拉 */
    gpio.Speed = GPIO_SPEED_FREQ_LOW;

    /* CH2 / CH3 : PA2 / PA3 -> TIM2_CH3 / TIM2_CH4 */
    gpio.Pin       = GPIO_PIN_2 | GPIO_PIN_3;
    gpio.Alternate = HALL_AF_TIM2;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* CH0 / CH1 : PD12 / PD13 -> TIM4_CH1 / TIM4_CH2 */
    gpio.Pin       = GPIO_PIN_12 | GPIO_PIN_13;
    gpio.Alternate = HALL_AF_TIM4;
    HAL_GPIO_Init(GPIOD, &gpio);

    /* CH4 / CH5 : PE8 / PE9 -> TIM8_CH3 / TIM8_CH4 */
    gpio.Pin       = GPIO_PIN_8 | GPIO_PIN_9;
    gpio.Alternate = HALL_AF_TIM8;
    HAL_GPIO_Init(GPIOE, &gpio);
}

/** 定时器作为 1MHz 自由运行时基启动 */
static void hall_base_init(TIM_HandleTypeDef *htim, TIM_TypeDef *inst, uint32_t period)
{
    htim->Instance               = inst;
    htim->Init.Prescaler         = HALL_PRESCALER;
    htim->Init.CounterMode       = TIM_COUNTERMODE_UP;
    htim->Init.Period            = period;
    htim->Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim->Init.RepetitionCounter = 0;
    htim->Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;

    if (HAL_TIM_Base_Init(htim) != HAL_OK)
    {
        hall_error_hook();
    }
    if (HAL_TIM_Base_Start(htim) != HAL_OK)         /* 只做时基: 不开更新中断 */
    {
        hall_error_hook();
    }
}

/** 捕获通道: 上升沿 + 直连 TIx + 数字滤波 + 开 CCx 中断 */
static void hall_ic_config(TIM_HandleTypeDef *htim, uint32_t channel)
{
    TIM_IC_InitTypeDef ic = {0};

    ic.ICPolarity  = TIM_INPUTCHANNELPOLARITY_RISING;
    ic.ICSelection = TIM_ICSELECTION_DIRECTTI;
    ic.ICPrescaler = TIM_ICPSC_DIV1;
    ic.ICFilter    = HALL_IC_FILTER;

    if (HAL_TIM_IC_ConfigChannel(htim, &ic, channel) != HAL_OK)
    {
        hall_error_hook();
    }
    if (HAL_TIM_IC_Start_IT(htim, channel) != HAL_OK)
    {
        hall_error_hook();
    }
}

static void hall_tim_init(void)
{
    uint8_t i;

    __HAL_RCC_TIM2_CLK_ENABLE();
    __HAL_RCC_TIM4_CLK_ENABLE();
    __HAL_RCC_TIM8_CLK_ENABLE();

    hall_base_init(&HALL_HTIM4, TIM4, 0x0000FFFFU);     /* 16 位: CH0 / CH1 */
    hall_base_init(&HALL_HTIM2, TIM2, 0xFFFFFFFFU);     /* 32 位: CH2 / CH3 */
    hall_base_init(&HALL_HTIM8, TIM8, 0x0000FFFFU);     /* 16 位: CH4 / CH5 */

    for (i = 0; i < HALL_CH_NUM; i++)
    {
        TIM_HandleTypeDef *htim = hall_handle(s_map[i].inst);
        if (htim != NULL)
        {
            hall_ic_config(htim, s_map[i].channel);
        }
    }

    HAL_NVIC_SetPriority(TIM4_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(TIM4_IRQn);

    HAL_NVIC_SetPriority(TIM2_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(TIM2_IRQn);

    HAL_NVIC_SetPriority(TIM8_CC_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(TIM8_CC_IRQn);
}

/* ============================== 初始化 / 周期任务 ============================== */

void hall_init(void)
{
    uint8_t i;

    /* 先清软件状态再开硬件, 避免第一个脉冲被 memset 覆盖 */
    memset(s_hall, 0, sizeof(s_hall));

    for (i = 0; i < HALL_CH_NUM; i++)
    {
        s_hall[i].ch       = i;
        s_hall[i].ppr      = HALL_PPR_DEFAULT;
        s_hall[i].dir      = 0;
        s_hall[i].last_dir = 1;         /* 默认按正转累计, 调用者上电后应立即设定方向 */
        /* 让 last_ms 一开始就"超时", 保证收到第一个脉冲前 running = 0 */
        s_hall[i].last_ms  = HAL_GetTick() - (HALL_TIMEOUT_MS + 2U);
    }

#if HALL_CFG_INIT_GPIO
    hall_gpio_init();
#endif

#if HALL_CFG_INIT_TIM
    hall_tim_init();
#endif
}

/**
 * @brief  周期任务, 建议 1ms 调用一次(只做除法与状态判定, 无阻塞)
 */
void hall_task(void)
{
    uint8_t  i;
    uint32_t now = HAL_GetTick();

    for (i = 0; i < HALL_CH_NUM; i++)
    {
        hall_ch_t *h = &s_hall[i];

        /* 1) 超时无脉冲: 停转 */
        if ((uint32_t)(now - h->last_ms) > HALL_TIMEOUT_MS)
        {
            h->running     = 0;
            h->speed_valid = 0;
            h->period_us   = 0;
            h->rpm         = 0.0f;
            h->dps         = 0.0f;
            continue;
        }

        h->running = 1;

        /* 2) T 法测速: rpm = 60e6 / (ppr * period_us) */
        if (h->period_us > 0U)
        {
            float ppr = (float)h->ppr;
            float rpm = 60000000.0f / (ppr * (float)h->period_us);

#if HALL_RPM_FILTER_SHIFT
            h->rpm += (rpm - h->rpm) * (1.0f / (float)(1UL << HALL_RPM_FILTER_SHIFT));
#else
            h->rpm = rpm;
#endif
            h->dps = h->rpm * 6.0f;     /* 1 r/min = 6 度/秒 */
        }
    }
}

/* ============================== 捕获处理 ============================== */

/**
 * @brief  捕获事件处理(由 HAL_TIM_IC_CaptureCallback 调用, 或在用户中断里手工调用)
 * @param  inst         定时器实例, 例如 TIM4
 * @param  channel      TIM_CHANNEL_x
 * @param  captured_ts  本次捕获到的计数器值(TIMx_CCRy)
 * @note   必须"先读 CCR 再查/清 CCxOF", 否则会漏判 over-capture
 */
void hall_on_capture(TIM_TypeDef *inst, uint32_t channel, uint32_t captured_ts)
{
    int        idx = hall_find(inst, channel);
    hall_ch_t *h;
    uint32_t   of_mask;
    uint32_t   dt;
    uint32_t   gap_ms;
    int8_t     d;

    if (idx < 0)
    {
        return;                                 /* 不是本模块管理的通道 */
    }
    h = &s_hall[idx];

    /* 1) 丢脉冲诊断: 上一次捕获还没被读走, 又来了一个边沿 */
    of_mask = hall_of_mask(channel);
    if ((inst->SR & of_mask) != 0U)
    {
        inst->SR = ~of_mask;                    /* SR 为 rc_w0: 写 0 清除 */
        h->lost++;
    }

    /* 2) 同一捕获值被重复投递(CCxIF 与 CCxOF 各回调一次): 不重复计数
     *    1MHz 时基下, 两个真实脉冲不可能落在同一个计数值上 */
    if (captured_ts == h->last_ts)
    {
        return;
    }

    /* 3) 脉冲周期(测速用): 无符号差分 + 位宽掩码, 天然处理回绕 */
    gap_ms = (uint32_t)(HAL_GetTick() - h->last_ms);

    if ((h->skip_period != 0U) || (gap_ms > HALL_TIMEOUT_MS))
    {
        h->period_us   = 0;                     /* 换向后或停转后的第一个周期无意义 */
        h->speed_valid = 0;
        h->skip_period = 0;
    }
    else
    {
        dt = (captured_ts - h->last_ts) & s_map[idx].mask;
        if (dt != 0U)
        {
            h->period_us   = dt;
            h->speed_valid = 1;
        }
    }
    h->last_ts = captured_ts;
    h->last_ms = HAL_GetTick();

    /* 4) 位置累加: 方向由调用者的驱动命令决定, 单相霍尔自身无法辨向 */
    d = (h->dir != 0) ? h->dir : h->last_dir;   /* 停止后的惯性/被动运动沿用上次方向 */
    h->total++;
    hall_apply_delta(h, d);
    h->running = 1;
}

/* ============================== 中断入口 ============================== */

#if HALL_CFG_HAL_CALLBACK
void HAL_TIM_IC_CaptureCallback(TIM_HandleTypeDef *htim)
{
    uint32_t ts = HAL_TIM_ReadCapturedValue(htim, htim->Channel);
    hall_on_capture(htim->Instance, htim->Channel, ts);
}
#endif

#if HALL_CFG_IRQ_HANDLER
void TIM4_IRQHandler(void)
{
    HAL_TIM_IRQHandler(&HALL_HTIM4);
}

void TIM2_IRQHandler(void)
{
    HAL_TIM_IRQHandler(&HALL_HTIM2);
}

void TIM8_CC_IRQHandler(void)
{
    HAL_TIM_IRQHandler(&HALL_HTIM8);
}
#endif

/* ============================== 方向 ============================== */

/**
 * @brief  设置某通道的运动方向(由电机驱动命令决定)
 * @param  dir  +1 正转 / -1 反转 / 0 停止
 * @note   停止后不清除 last_dir: 惯性或外力带动的脉冲仍按上次方向累计。
 *         换向时丢弃第一个脉冲周期, 避免把换向间隙算成"极低转速"。
 */
void hall_set_dir(uint8_t ch, int8_t dir)
{
    hall_ch_t *h;
    int8_t     d;

    if (ch >= HALL_CH_NUM)
    {
        return;
    }
    h = &s_hall[ch];
    d = (dir > 0) ? 1 : ((dir < 0) ? -1 : 0);

    if (d == h->dir)
    {
        return;
    }

    h->dir = d;
    if (d != 0)
    {
        h->last_dir = d;
    }
    h->skip_period = 1;
    h->speed_valid = 0;
    h->period_us   = 0;
}

int8_t hall_get_dir(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].dir : 0;
}

/* ============================== 位置记忆 ============================== */

int32_t hall_get_pulse(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].pulse : 0;
}

float hall_get_angle(uint8_t ch)
{
    if ((ch >= HALL_CH_NUM) || (s_hall[ch].ppr == 0U))
    {
        return 0.0f;
    }
    return ((float)s_hall[ch].pulse * 360.0f) / (float)s_hall[ch].ppr;
}

float hall_get_turns(uint8_t ch)
{
    if ((ch >= HALL_CH_NUM) || (s_hall[ch].ppr == 0U))
    {
        return 0.0f;
    }
    return (float)s_hall[ch].pulse / (float)s_hall[ch].ppr;
}

void hall_set_pulse(uint8_t ch, int32_t pulse)
{
    hall_ch_t *h;

    if (ch >= HALL_CH_NUM)
    {
        return;
    }
    h = &s_hall[ch];

    if (h->limit_en)
    {
        if (pulse < h->limit_min) { pulse = h->limit_min; h->limit_hit = 1; }
        if (pulse > h->limit_max) { pulse = h->limit_max; h->limit_hit = 1; }
    }

    h->pulse = pulse;
    h->dirty = 1;
}

void hall_zero(uint8_t ch)
{
    hall_set_pulse(ch, 0);
}

void hall_zero_all(void)
{
    uint8_t i;
    for (i = 0; i < HALL_CH_NUM; i++)
    {
        hall_zero(i);
    }
}

void hall_set_ppr(uint8_t ch, uint16_t ppr)
{
    if ((ch < HALL_CH_NUM) && (ppr > 0U))
    {
        s_hall[ch].ppr = ppr;
    }
}

uint16_t hall_get_ppr(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].ppr : 0U;
}

/* ---- 掉电保存配合 ---- */

uint8_t hall_is_dirty(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].dirty : 0U;
}

void hall_mark_saved(uint8_t ch)
{
    if (ch < HALL_CH_NUM)
    {
        s_hall[ch].dirty = 0;
    }
}

/* ---- 软限位 ---- */

void hall_set_limit(uint8_t ch, int32_t min_pulse, int32_t max_pulse)
{
    hall_ch_t *h;

    if ((ch >= HALL_CH_NUM) || (min_pulse >= max_pulse))
    {
        return;
    }
    h = &s_hall[ch];

    h->limit_min = min_pulse;
    h->limit_max = max_pulse;
    h->limit_en  = 1;

    /* 当前位置直接夹进行程内 */
    if (h->pulse < min_pulse) { h->pulse = min_pulse; h->limit_hit = 1; }
    if (h->pulse > max_pulse) { h->pulse = max_pulse; h->limit_hit = 1; }
}

void hall_disable_limit(uint8_t ch)
{
    if (ch < HALL_CH_NUM)
    {
        s_hall[ch].limit_en  = 0;
        s_hall[ch].limit_hit = 0;
    }
}

uint8_t hall_is_limit(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].limit_hit : 0U;
}

void hall_clear_limit(uint8_t ch)
{
    if (ch < HALL_CH_NUM)
    {
        s_hall[ch].limit_hit = 0;
    }
}

/* ============================== 速度 ============================== */

float hall_get_rpm(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].rpm : 0.0f;
}

float hall_get_dps(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].dps : 0.0f;
}

uint32_t hall_get_period_us(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].period_us : 0U;
}

uint8_t hall_is_running(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].running : 0U;
}

uint8_t hall_speed_valid(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].speed_valid : 0U;
}

/* ============================== 诊断 ============================== */

uint32_t hall_get_lost(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].lost : 0U;
}

int32_t hall_get_total(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_hall[ch].total : 0;
}

const char *hall_get_label(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? s_map[ch].label : "CH?/invalid";
}

hall_ch_t *hall_get_ch(uint8_t ch)
{
    return (ch < HALL_CH_NUM) ? &s_hall[ch] : NULL;
}
