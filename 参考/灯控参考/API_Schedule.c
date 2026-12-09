/**
 * @FilePath     : /MDK-ARMc:/Users/Lenovo/Desktop/Modular-Project/Modular-Project/V101/PM_V101/PM_V101/Drivers/BSP/API/API_Schedule.c
 * @Description  :  
 * @Author       : lisir
 * @Version      : V1.1
 * @LastEditors  : lisir lisir@rehand.com
 * @LastEditTime : 2025-11-10 09:43:44
 * @Copyright (c) 2024 by Rehand Medical Technology Co., LTD, All Rights Reserved. 
**/
#include "./BSP/SYS_API/API_Schedule.h"
#include "./BSP/SYS_TASK/task.h"

/**
 * @description: 任务初始化，每一个结构体都代表一个任务，添加任务和删减任务都在这里完成
 * @return {*}     Task_FDCAN1_Trans
 Task_angle_PID
 */
struct TaskStruct TaskST[] =
	{


        {0, 5,    0, Task_FDCAN1_Trans},

        {0, 25,   0, Task_R9DataScope},

		{0, 1000, 0, Task_led_control},

		{0, 10,   0, Task_LampControl},   /* 灯控任务：10ms 足够 2Hz 闪烁（相位沿误差 <=10ms） */

	};

// 记录任务数量
uint8_t TaskCount = sizeof(TaskST) / sizeof(TaskST[0]);
/**
 * @description: 任务计时（1ms中断中执行，仅开机状态下生效）
 * @note        : 
 */
void OS_IT_RUN(void) // 此函数放在基本定时器1ms中断中执行
{
    uint8_t i;
        for (i = 0; i < TaskCount; i++)
        {
            if (!TaskST[i].TaskStatus)
            {
                if (++TaskST[i].TaskTickNow >= TaskST[i].TaskTickMax)
                {
                    TaskST[i].TaskTickNow = 0;
                    TaskST[i].TaskStatus = 1; // 标记任务待执行
                }
            }
        }
}
// 放在main函数中执行，自带死循环，用于执行挂起的任务
void PeachOSRun(void)
{
    uint8_t j = 0;
    
    // 第一步：执行系统基础初始化（仅一次，关机状态也保留）
    Hard_devInit();

    while (1)
    {

        // iwdg_feed(); 
            // 2. 正常执行时间片轮询任务（原有逻辑）
            if (TaskST[j].TaskStatus)
            {
                TaskST[j].FC();          // 执行任务函数
                TaskST[j].TaskStatus = 0;// 取消任务待执行标记
            }
            // 3. 循环遍历所有任务
            if (++j >= TaskCount)
            {
                j = 0;
            }
            
    }
}