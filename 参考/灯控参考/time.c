#include "./BSP/Light_Driver/led.h"
#include "./BSP/SYS_TIMER/btim.h"
#include "./BSP/SYS_API/API_Schedule.h"

#include <stdint.h>

TIM_HandleTypeDef g_tim6_handle;
TIM_HandleTypeDef g_tim3_handle;
/* TIM6 1ms初始化 */
void btim_tim6_int_init(uint16_t arr, uint16_t psc)
{
    g_tim6_handle.Instance = BTIM_TIM6_INT;
    g_tim6_handle.Init.Prescaler = psc;
    g_tim6_handle.Init.CounterMode = TIM_COUNTERMODE_UP;
    g_tim6_handle.Init.Period = arr;
    HAL_TIM_Base_Init(&g_tim6_handle);
    HAL_TIM_Base_Start_IT(&g_tim6_handle);
}


void btim_tim3_int_init(uint16_t arr, uint16_t psc)
{
    g_tim3_handle.Instance = BTIM_TIM3_INT;
    g_tim3_handle.Init.Prescaler = psc;
    g_tim3_handle.Init.CounterMode = TIM_COUNTERMODE_UP;
    g_tim3_handle.Init.Period = arr;
    HAL_TIM_Base_Init(&g_tim3_handle);
    HAL_TIM_Base_Start_IT(&g_tim3_handle);
}



/* 定时器MSP初始化 */
void HAL_TIM_Base_MspInit(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == BTIM_TIM6_INT)
    {
        BTIM_TIM6_INT_CLK_ENABLE();
        HAL_NVIC_SetPriority(BTIM_TIM6_INT_IRQn, 1, 1);
        HAL_NVIC_EnableIRQ(BTIM_TIM6_INT_IRQn);
    }
    if (htim->Instance == BTIM_TIM3_INT)
    {
        BTIM_TIM3_INT_CLK_ENABLE();
        HAL_NVIC_SetPriority(BTIM_TIM3_INT_IRQn, 2, 1);
        HAL_NVIC_EnableIRQ(BTIM_TIM3_INT_IRQn);
    }
}



/* 中断服务函数 */
void BTIM_TIM6_INT_IRQHandler(void){HAL_TIM_IRQHandler(&g_tim6_handle);}
void BTIM_TIM3_INT_IRQHandler(void){HAL_TIM_IRQHandler(&g_tim3_handle);}



/* 中断回调 */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == BTIM_TIM6_INT)
    {
 
        OS_IT_RUN();
    }
    if (htim->Instance == BTIM_TIM3_INT)
    {

        ;
    }
}