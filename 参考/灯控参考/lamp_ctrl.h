/**
 * @file    lamp_ctrl.h
 * @brief   STM32G474 灯控模块对外接口（HAL 库，时间片轮询 + 全局信号量控制）
 *
 * 控制模型：
 *   - 对外只暴露一个全局控制信号量 Lamp_Ctrl_t g_lamp_ctrl（全部 0/1 开关量 uint8_t），
 *     CAN 收到指令后直接改写它的成员，例如：g_lamp_ctrl.main_light = 1;
 *   - Lamp_Task() 保持 void Lamp_Task(void) 签名，挂在时间片任务表（周期任意，推荐 10ms），
 *     每个周期一次性读取整个信号量，映射为灯状态并刷新全部 12 路 GPIO；
 *   - 闪烁节拍由 Lamp_Task() 内部基于 HAL_GetTick() 自累计（要求 1ms 时基调用 HAL_IncTick()），
 *     250ms 翻转一次相位 => 2Hz（亮 250ms / 灭 250ms），高低电平交替，全程无 delay，
 *     不占用任何定时器。
 *
 * 接入步骤：
 *   1. 上电初始化：Lamp_Init()（灯全灭，信号量清零）；
 *   2. 时间片任务表注册 Lamp_Task()；
 *   3. CAN 报文解析处直接改写 g_lamp_ctrl 的成员（任务上下文中改写，勿在中断改写）。
 *
 * 信号量语义（Lamp_Task 每周期按下表消费）：
 *   power_on   : 1 = 开机（前后日行灯常亮，前 W 白光 / 后浅红）；0 = 关机（所有灯全灭，其余位无效）
 *   main_light : 1 = RGB-W 全开白灯更亮（需 power_on=1 才生效）
 *   left_turn  : 1 = 前左 R+G 黄光 + 后左黄灯 2Hz 闪烁（需 power_on=1）
 *   right_turn : 1 = 前右 R+G 黄光 + 后右黄灯 2Hz 闪烁（需 power_on=1）
 *   hazard     : 1 = 前后四个黄灯 2Hz 闪烁（需 power_on=1）；left/right 同为 1 也等效双闪
 *   brake      : 1 = 刹车红亮（不受转向/双闪影响，需 power_on=1）
 *   strip_light: 1 = 氛围灯亮（不受转向/双闪影响，需 power_on=1）
 *   优先级：hazard（或 left+right 同 1）> left > right，模式变化时从"亮"相位重新开始；
 *   前后转向共用同一闪烁相位，前后严格同步。
 */
#ifndef __LAMP_CTRL_H
#define __LAMP_CTRL_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32g4xx_hal.h"

/*============================================================================
 * 1. GPIO 接口映射（按提供的接口表）
 *============================================================================*/
/* ---- 前灯 ---- */
#define MCU_FLRW_LIGHT_PORT             GPIOA
#define MCU_FLRW_LIGHT_PIN              GPIO_PIN_8    /* 日行灯开关(W) */

#define MCU_FL_RGB_R_PORT               GPIOA
#define MCU_FL_RGB_R_PIN                 GPIO_PIN_9    /* 左红 */
#define MCU_FL_RGB_G_PORT               GPIOA
#define MCU_FL_RGB_G_PIN                 GPIO_PIN_0    /* 左绿 */
#define MCU_FL_RGB_B_PORT               GPIOF
#define MCU_FL_RGB_B_PIN                 GPIO_PIN_2    /* 左蓝 */

#define MCU_FR_RGB_R_PORT               GPIOF
#define MCU_FR_RGB_R_PIN                 GPIO_PIN_3    /* 右红 */
#define MCU_FR_RGB_G_PORT               GPIOC
#define MCU_FR_RGB_G_PIN                 GPIO_PIN_7    /* 右绿 */
#define MCU_FR_RGB_B_PORT               GPIOF
#define MCU_FR_RGB_B_PIN                 GPIO_PIN_6    /* 右蓝 */

/* ---- 后灯 ---- */
#define MCU_FLRW_DAYRUN_LIGHT_PORT      GPIOG
#define MCU_FLRW_DAYRUN_LIGHT_PIN       GPIO_PIN_4    /* 后日行灯(浅红) */
#define MCU_BLY_FLASH_LIGHT_PORT        GPIOC
#define MCU_BLY_FLASH_LIGHT_PIN         GPIO_PIN_8    /* 左转向黄 */
#define MCU_BRY_FLASH_LIGHT_PORT        GPIOC
#define MCU_BRY_FLASH_LIGHT_PIN         GPIO_PIN_10   /* 右转向黄 */
#define MCU_B_RED_LIGHT_PORT            GPIOC
#define MCU_B_RED_LIGHT_PIN             GPIO_PIN_11   /* 刹车红 */
#define MCU_STRIP_LIGHT_PORT            GPIOD
#define MCU_STRIP_LIGHT_PIN             GPIO_PIN_4    /* 氛围灯 */

/*============================================================================
 * 2. 可裁剪配置
 *============================================================================*/
/** @brief 2Hz 闪烁的半周期：250ms 翻转一次 => 500ms 周期 */
#define LAMP_BLINK_HALF_PERIOD_MS      250U

/** @brief 闪烁侧"灭"相位策略：0 = 黄<->灭（默认）；1 = 黄<->白（保留白光底色），日行灯均保持常亮 */
#define LAMP_BLINK_OFF_KEEP_WHITE      0U

/*============================================================================
 * 3. 对外信号量（唯一控制入口）
 *============================================================================*/
/**
 * @brief  外部控制信号量（全部 0/1 开关量 uint8_t），全局实例 g_lamp_ctrl 由 CAN 实时改写
 * @note   CAN 解析处直接对成员赋值（如 g_lamp_ctrl.left_turn = 1;），
 *         Lamp_Task() 每周期一次性读取整个结构体并消费；
 *         请在任务上下文中改写（与 Lamp_Task 同为主循环任务，无并发冲突），
 *         不要在中断服务函数中改写，避免读到撕裂值
 */
typedef struct
{
    uint8_t power_on;      /**< 开关机信号：1=开机(前后日行灯常亮) 0=关机(所有灯全灭，其余位无效) */
    uint8_t main_light;    /**< 主照明开关：1=RGB-W 全开白灯更亮（需 power_on=1） */
    uint8_t left_turn;     /**< 左转向开关：1=前左黄光+后左黄灯 2Hz（需 power_on=1） */
    uint8_t right_turn;    /**< 右转向开关：1=前右黄光+后右黄灯 2Hz（需 power_on=1） */
    uint8_t hazard;        /**< 双闪开关：1=前后四个黄灯 2Hz（需 power_on=1，left+right 同 1 等效） */
    uint8_t brake;         /**< 刹车灯开关：1=刹车红亮（需 power_on=1） */
    uint8_t strip_light;   /**< 氛围灯开关：1=氛围灯亮（需 power_on=1） */
} Lamp_Ctrl_t;

extern Lamp_Ctrl_t g_lamp_ctrl;   /**< 全局控制信号量实例：CAN 解析处直接改写成员 */

/*============================================================================
 * 4. 对外 API
 *============================================================================*/
/**
 * @brief  灯控 GPIO 初始化：12 路灯控引脚配置为推挽输出，初始低电平（灯全灭）
 * @note   PG4 属于 STM32G4 的 VDDIO2 独立供电域，函数内部已使能 VDDIO2；
 *         不含任何定时器配置
 */
void Lamp_GPIO_Init(void);

/**
 * @brief  灯控模块初始化：GPIO 初始化 + 控制信号量与内部状态清零（灯全灭）
 * @note   上电调用一次；初始化不开任何灯，日行灯常亮由 g_lamp_ctrl.power_on = 1 触发
 */
void Lamp_Init(void);

/**
 * @brief  灯控时间片任务：一次性读取 g_lamp_ctrl 并刷新全部 12 路 GPIO
 * @note   挂到时间片轮询任务表，周期任意（不必 1ms，推荐 10ms）；
 *         节拍由内部基于 HAL_GetTick() 自累计，要求 1ms 时基中断调用 HAL_IncTick()
 */
void Lamp_Task(void);

#ifdef __cplusplus
}
#endif

#endif /* __LAMP_CTRL_H */
