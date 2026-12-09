/**
 * @file    app_scheduler.h
 * @brief   时间片轮询调度器 (基于 HAL_GetTick 的软定时任务表)
 */
#ifndef APP_SCHEDULER_H
#define APP_SCHEDULER_H

#include <stdint.h>

typedef struct {
    void    (*task_func)(void);   /* 任务函数 */
    uint32_t period_ms;           /* 执行周期 ms */
    uint32_t last_run;            /* 上次执行时刻 */
} Scheduler_Task_t;

/**
 * @brief  注册一个周期任务 (在 Scheduler_Run 中被调用)
 */
void Scheduler_AddTask(void (*task_func)(void), uint32_t period_ms);

/**
 * @brief  调度器主循环: 在 main 的 while(1) 中调用, 永不返回
 */
void Scheduler_Run(void);

#endif /* APP_SCHEDULER_H */
