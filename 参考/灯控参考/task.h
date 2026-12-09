
#ifndef __TASK_H__
#define __TASK_H__
#include "./SYSTEM/sys/sys.h"
#include "stdio.h"
#include "./SYSTEM/usart/usart.h"
#include "./SYSTEM/delay/delay.h"
#include "./BSP/Light_Driver/led.h"
#include "./BSP/SYS_TIMER/btim.h"
#include "./BSP/SYS_WDG/wdg.h"
#include "./BSP/Power_Manager/vnf1048f.h"
#include "./BSP/Can_Driver/can.h"

//任务列表
void Hard_devInit(void);
void Task_led_control(void);

void Task_LampControl(void);   /* 灯控任务（10ms）：调用 lamp_ctrl 模块 */

void Task_FDCAN1_Trans(void);

void Task_R9DataScope(void);


#endif
