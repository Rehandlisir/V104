/**
 * @file    app_scheduler.c
 * @brief   时间片轮询调度器实现
 *
 * 用法:
 *   Scheduler_AddTask(Task_Bms, 10);      // 每 10ms 执行一次
 *   Scheduler_AddTask(Task_Led, 200);     // 每 200ms 执行一次
 *   while (1) { Scheduler_Run(); }
 *
 * 说明: 各任务按各自周期到期执行, 到期顺序按任务表顺序遍历,
 *       适合低速轮询型应用; 任务函数应尽量简短, 不可阻塞。
 */
#include "app_scheduler.h"
#include "stm32g4xx_hal.h"

#define SCHEDULER_MAX_TASKS  16U

static Scheduler_Task_t s_tasks[SCHEDULER_MAX_TASKS];
static uint8_t s_task_count = 0;

void Scheduler_AddTask(void (*task_func)(void), uint32_t period_ms)
{
    if ((task_func == 0) || (s_task_count >= SCHEDULER_MAX_TASKS)) {
        return;
    }
    s_tasks[s_task_count].task_func = task_func;
    s_tasks[s_task_count].period_ms = period_ms;
    s_tasks[s_task_count].last_run  = 0;
    s_task_count++;
}

void Scheduler_Run(void)
{
    uint8_t i;
    uint32_t now = HAL_GetTick();

    for (i = 0; i < s_task_count; i++) {
        if ((now - s_tasks[i].last_run) >= s_tasks[i].period_ms) {
            s_tasks[i].last_run = now;
            s_tasks[i].task_func();
        }
    }
}
