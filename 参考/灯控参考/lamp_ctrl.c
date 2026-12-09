/**
 * @file    lamp_ctrl.c
 * @brief   STM32G474 灯控实现（HAL 库，时间片轮询 + 全局信号量控制，无 delay）
 *
 * 控制模型：
 *   - 唯一控制入口是全局信号量 g_lamp_ctrl（7 个 0/1 开关量 uint8_t），CAN 解析处直接改写成员；
 *   - Lamp_Task() 每周期一次性读取整个信号量：
 *       1) 由 hazard/left_turn/right_turn 推导闪烁模式（优先级：hazard > left > right，
 *          left+right 同 1 等效双闪），模式变化（相互打断）时从"亮"相位重新开始；
 *       2) 推进闪烁节拍：HAL_GetTick() 差值自累计，每满 250ms 翻转一次相位 => 2Hz；
 *       3) 按信号量现值刷新全部 12 路 GPIO。
 *
 * 输出策略：
 *   - power_on=0（关机）：所有灯全灭，其余信号位无效；
 *   - power_on=1（开机）：前后日行灯常亮（PA8 W 白光 / PG4 浅红）为"基础色"；
 *     主照明 = 左右 RGB 全开与 W 叠加白灯更亮；
 *     某一侧进入闪烁时该侧被接管：相位高 R=1,G=1,B=0 -> W+R+G 黄光，
 *     相位低 -> 熄灭（见 LAMP_BLINK_OFF_KEEP_WHITE），另一侧保持主照明白光；
 *     后灯黄 PC8/PC10 与前灯共用同一相位，前后严格同步 2Hz；
 *   - 刹车/氛围灯独立通道，不受转向/双闪影响。
 *
 * 线程安全说明：
 *   g_lamp_ctrl 请在任务上下文改写（CAN 解析任务与 Lamp_Task 同在主循环轮询中
 *   顺序执行，无并发冲突）；不要在中断服务函数中改写，避免 Lamp_Task 读到撕裂值。
 */
#include "lamp_ctrl.h"

/*============================================================================
 * 内部类型与状态
 *============================================================================*/
/**
 * @brief 闪烁模式（由信号量 hazard/left_turn/right_turn 推导，模块内部使用）
 */
typedef enum
{
    LAMP_BLINK_NONE = 0U,     /**< 无转向/双闪 */
    LAMP_BLINK_LEFT,          /**< 左转：前左 RGB 黄光 + 后左黄灯 */
    LAMP_BLINK_RIGHT,         /**< 右转：前右 RGB 黄光 + 后右黄灯 */
    LAMP_BLINK_HAZARD         /**< 双闪：前后四个黄灯同相位闪烁 */
} Lamp_BlinkMode_t;

/** @brief 全局控制信号量实例：CAN 解析处直接改写成员，Lamp_Task 每周期整体消费 */
Lamp_Ctrl_t g_lamp_ctrl = {0};

static Lamp_BlinkMode_t s_last_mode    = LAMP_BLINK_NONE;  /**< 上次生效的闪烁模式，用于检测切换 */
static uint8_t          s_blink_phase  = 0U;                /**< 0=低电平(灭)，1=高电平(亮) */
static uint16_t         s_blink_ms     = 0U;                /**< 半周期累计毫秒数 */
static uint32_t         s_last_task_tick = 0U;              /**< 上次 Lamp_Task 执行时的 HAL_GetTick 值 */

/*============================================================================
 * 内部辅助
 *============================================================================*/
/**
 * @brief  写单个灯控 GPIO
 * @param  port: GPIO 端口
 * @param  pin:  引脚号
 * @param  on:   1 = 置高电平；0 = 置低电平
 */
static void Lamp_PinWrite(GPIO_TypeDef *port, uint16_t pin, uint8_t on)
{
    HAL_GPIO_WritePin(port, pin, (on != 0U) ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/**
 * @brief  输出前灯某一侧 RGB
 * @param  is_left:      1 = 左侧，0 = 右侧
 * @param  blink_active: 该侧是否正被转向/双闪接管
 * @param  yellow_on:    当前相位是否为"黄光亮"
 * @param  main_on:      主照明是否开启（0/1）
 * @note   接管时相位高输出 W+R+G 黄光（B 必须拉低，否则合成白光看不出黄闪），
 *         相位低按 LAMP_BLINK_OFF_KEEP_WHITE 输出熄灭或白光底色；
 *         未接管时按 main_on 输出白光（与 W 叠加更亮）
 */
static void Lamp_SetFrontSideRGB(uint8_t is_left, uint8_t blink_active,
                                 uint8_t yellow_on, uint8_t main_on)
{
    GPIO_TypeDef *pR, *pG, *pB;
    uint16_t pinR, pinG, pinB;
    uint8_t base;

    if (is_left != 0U)
    {
        pR = MCU_FL_RGB_R_PORT; pinR = MCU_FL_RGB_R_PIN;
        pG = MCU_FL_RGB_G_PORT; pinG = MCU_FL_RGB_G_PIN;
        pB = MCU_FL_RGB_B_PORT; pinB = MCU_FL_RGB_B_PIN;
    }
    else
    {
        pR = MCU_FR_RGB_R_PORT; pinR = MCU_FR_RGB_R_PIN;
        pG = MCU_FR_RGB_G_PORT; pinG = MCU_FR_RGB_G_PIN;
        pB = MCU_FR_RGB_B_PORT; pinB = MCU_FR_RGB_B_PIN;
    }

    if (blink_active == 0U)
    {
        /* 无转向：主照明 RGB 同时打开 -> 与 W 叠加成更亮的白光；关闭则全低 */
        base = main_on;
        Lamp_PinWrite(pR, pinR, base);
        Lamp_PinWrite(pG, pinG, base);
        Lamp_PinWrite(pB, pinB, base);
    }
    else if (yellow_on != 0U)
    {
        /* W + R + G 黄光；B 必须拉低，否则 R+G+B 会合成白光看不出黄闪 */
        Lamp_PinWrite(pR, pinR, 1U);
        Lamp_PinWrite(pG, pinG, 1U);
        Lamp_PinWrite(pB, pinB, 0U);
    }
    else
    {
        /* 闪烁低电平相位 */
#if LAMP_BLINK_OFF_KEEP_WHITE
        base = main_on;             /* 恢复白光底色：黄 <-> 白 交替 */
#else
        base = 0U;                  /* 该侧 RGB 熄灭：黄 <-> 灭 交替，W 日行灯仍常亮 */
#endif
        Lamp_PinWrite(pR, pinR, base);
        Lamp_PinWrite(pG, pinG, base);
        Lamp_PinWrite(pB, pinB, base);
    }
}

/**
 * @brief  关机输出：12 路灯控 GPIO 全部拉低（所有灯全灭）
 */
static void Lamp_AllPinsOff(void)
{
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_0 | GPIO_PIN_8 | GPIO_PIN_9, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOF, GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_6, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOC, GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_10 | GPIO_PIN_11, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOG, GPIO_PIN_4, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOD, GPIO_PIN_4, GPIO_PIN_RESET);
}

/**
 * @brief  依据信号量现值与闪烁相位刷新全部 12 路灯控 GPIO
 * @param  mode: 本周期推导出的闪烁模式
 * @note   power_on=0 时全灭（其余信号位无效）；开机时日行灯为常亮基础色，
 *         闪烁侧被黄光接管、空闲侧按 main_light 输出白光；
 *         后灯黄灯与前灯共用相位，前后严格同步
 */
static void Lamp_Refresh(Lamp_BlinkMode_t mode)
{
    uint8_t phase_on    = (s_blink_phase != 0U);
    uint8_t left_blink  = (uint8_t)((mode == LAMP_BLINK_LEFT)  || (mode == LAMP_BLINK_HAZARD));
    uint8_t right_blink = (uint8_t)((mode == LAMP_BLINK_RIGHT) || (mode == LAMP_BLINK_HAZARD));
    uint8_t yellow_left  = (uint8_t)(left_blink  && phase_on);
    uint8_t yellow_right = (uint8_t)(right_blink && phase_on);
    uint8_t main_on      = g_lamp_ctrl.main_light;    /* 0/1 开关量 */

    if (g_lamp_ctrl.power_on == 0U)
    {
        Lamp_AllPinsOff();          /* 关机：所有灯全灭，其余信号位无效 */
        return;
    }

    /* --- 日行灯基础色：开机常亮（前 W 白光 / 后浅红） --- */
    Lamp_PinWrite(MCU_FLRW_LIGHT_PORT,        MCU_FLRW_LIGHT_PIN,        1U);
    Lamp_PinWrite(MCU_FLRW_DAYRUN_LIGHT_PORT, MCU_FLRW_DAYRUN_LIGHT_PIN, 1U);

    /* --- 刹车 / 氛围灯：独立通道，不受转向/双闪影响 --- */
    Lamp_PinWrite(MCU_B_RED_LIGHT_PORT,  MCU_B_RED_LIGHT_PIN,  g_lamp_ctrl.brake);
    Lamp_PinWrite(MCU_STRIP_LIGHT_PORT,  MCU_STRIP_LIGHT_PIN, g_lamp_ctrl.strip_light);

    /* --- 前灯左右 RGB：闪烁侧由转向状态机接管，空闲侧按 main_light 输出白光 --- */
    Lamp_SetFrontSideRGB(1U, left_blink,  yellow_left,  main_on);
    Lamp_SetFrontSideRGB(0U, right_blink, yellow_right, main_on);

    /* --- 后灯黄灯：与前灯共用相位，前后严格同步 --- */
    Lamp_PinWrite(MCU_BLY_FLASH_LIGHT_PORT, MCU_BLY_FLASH_LIGHT_PIN, yellow_left);
    Lamp_PinWrite(MCU_BRY_FLASH_LIGHT_PORT, MCU_BRY_FLASH_LIGHT_PIN, yellow_right);
}

/**
 * @brief  推进闪烁计时
 * @param  dt: 本次累计的毫秒数
 * @note   无闪烁模式时清零计时；每满半周期(250ms)翻转一次相位，实现高/低交替 2Hz
 */
static void Lamp_BlinkAdvance(uint16_t dt)
{
    if (s_last_mode == LAMP_BLINK_NONE)
    {
        s_blink_ms = 0U;
        return;
    }

    s_blink_ms = (uint16_t)(s_blink_ms + dt);
    while (s_blink_ms >= LAMP_BLINK_HALF_PERIOD_MS)
    {
        s_blink_ms = (uint16_t)(s_blink_ms - LAMP_BLINK_HALF_PERIOD_MS);
        s_blink_phase = (uint8_t)(s_blink_phase ^ 1U);   /* 高/低交替 */
    }
}

/*============================================================================
 * 初始化
 *============================================================================*/
/**
 * @brief  灯控 GPIO 初始化：12 路灯控引脚配置为推挽输出，初始低电平（灯全灭）
 * @note   PG4 属于 STM32G4 的 VDDIO2 独立供电域，须先使能才能访问；
 *         先拉低再配方向，避免上电瞬间灯闪
 */
void Lamp_GPIO_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

#if defined(HAL_PWR_MODULE_ENABLED)
    __HAL_RCC_PWR_CLK_ENABLE();
    HAL_PWREx_EnableVddIO2();
#endif

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();
    __HAL_RCC_GPIOG_CLK_ENABLE();

    /* 先拉低再配方向，上电瞬间灯全灭 */
    Lamp_AllPinsOff();

    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;

    gpio.Pin = GPIO_PIN_0 | GPIO_PIN_8 | GPIO_PIN_9;
    HAL_GPIO_Init(GPIOA, &gpio);

    gpio.Pin = GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_6;
    HAL_GPIO_Init(GPIOF, &gpio);

    gpio.Pin = GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_10 | GPIO_PIN_11;
    HAL_GPIO_Init(GPIOC, &gpio);

    gpio.Pin = GPIO_PIN_4;
    HAL_GPIO_Init(GPIOG, &gpio);
    HAL_GPIO_Init(GPIOD, &gpio);   /* 同为 PIN_4 */
}

/**
 * @brief  灯控模块初始化：控制信号量与内部状态清零 + GPIO 初始化（灯全灭）
 * @note   上电调用一次；初始化不开任何灯，日行灯常亮由 g_lamp_ctrl.power_on = 1 触发
 */
void Lamp_Init(void)
{
    g_lamp_ctrl.power_on    = 0U;
    g_lamp_ctrl.main_light  = 0U;
    g_lamp_ctrl.left_turn   = 0U;
    g_lamp_ctrl.right_turn  = 0U;
    g_lamp_ctrl.hazard      = 0U;
    g_lamp_ctrl.brake       = 0U;
    g_lamp_ctrl.strip_light = 0U;

    s_last_mode      = LAMP_BLINK_NONE;
    s_blink_phase    = 0U;
    s_blink_ms       = 0U;
    s_last_task_tick = HAL_GetTick();   /* 节拍基准，避免首帧差值过大 */

    Lamp_GPIO_Init();
    Lamp_Refresh(LAMP_BLINK_NONE);      /* 上电输出确定：全部低电平 */
}

/*============================================================================
 * 时间片任务
 *============================================================================*/
/**
 * @brief  灯控时间片任务：一次性读取全局信号量 g_lamp_ctrl 并刷新全部 12 路 GPIO
 * @note   挂到时间片轮询任务表，周期任意（不必 1ms，推荐 10ms）；
 *         处理流程：推导闪烁模式 -> 模式变化时从"亮"相位重启（相互打断）->
 *         节拍推进（HAL_GetTick 差值自累计，长时间未调度时钳制）-> 按信号量现值刷新；
 *         依赖 1ms 时基中断调用 HAL_IncTick()
 */
void Lamp_Task(void)
{
    Lamp_BlinkMode_t mode;
    uint32_t now;
    uint32_t dt;

    /* 1. 一次性读取外部信号量，推导闪烁模式（优先级：hazard > left > right） */
    if (g_lamp_ctrl.hazard || (g_lamp_ctrl.left_turn && g_lamp_ctrl.right_turn))
    {
        mode = LAMP_BLINK_HAZARD;
    }
    else if (g_lamp_ctrl.left_turn)
    {
        mode = LAMP_BLINK_LEFT;
    }
    else if (g_lamp_ctrl.right_turn)
    {
        mode = LAMP_BLINK_RIGHT;
    }
    else
    {
        mode = LAMP_BLINK_NONE;
    }

    /* 2. 模式变化（left/right/hazard 相互打断）时从"亮"相位重新开始；同模式则相位连续 */
    if (mode != s_last_mode)
    {
        s_blink_ms    = 0U;
        s_blink_phase = 1U;     /* 触发瞬间即为高电平(亮)，250ms 后翻低 -> 2Hz */
        s_last_mode   = mode;
    }

    /* 3. 节拍推进：与调用周期无关，10ms/20ms/50ms 均可 */
    now = HAL_GetTick();
    dt  = now - s_last_task_tick;
    s_last_task_tick = now;
    if (dt > (uint32_t)LAMP_BLINK_HALF_PERIOD_MS)
    {
        dt = LAMP_BLINK_HALF_PERIOD_MS;   /* 长时间未调度时钳制，避免连续翻转堆积 */
    }
    Lamp_BlinkAdvance((uint16_t)dt);

    /* 4. 按信号量现值刷新 12 路 GPIO */
    Lamp_Refresh(mode);
}
