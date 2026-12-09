/**
 ****************************************************************************************************
 * @file        task.h
 * @brief       时间片轮询任务接口
 ****************************************************************************************************
 */

#ifndef __TASK_H
#define __TASK_H

#include "./SYSTEM/sys/sys.h"
#include "./BSP/LSM6DS3TR/lsm6ds3dr.h"
#include "./BSP/CAN/can.h"

/* 板级初始化 (上电执行一次, 由 PeachOSRun 调用) */
void Hard_devInit(void);

/* 任务函数 (由 API_Schedule.c 的 TaskST 表调度) */
void Task_GetLSM6DS3TR(void);       /* 2ms : 采集 + 姿态解算 */
void Task_CanLSM6DS3TRun(void);     /* 5ms : IMU 数据打包 + CAN 联合体发送 (~200Hz) */
void Task_R9DataScope(void);        /* 20ms: 调试打印 */

#endif
