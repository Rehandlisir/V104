/*
 * @Description  : 
 * @Version      : V1.0.0
 * @Author       : lisir lisir@rehand.com
 * @Date         : 2025-10-10 16:40:15
 * @LastEditors  : lisir lisir@rehand.com
 * @LastEditTime : 2025-10-10 16:44:02
 * @FilePath     : task.c
 * Copyright 2025 Marvin, All Rights Reserved. 
 * 2025-10-10 16:40:15
 */
#include "./BSP/SYS_TASK/task.h"
#include "./BSP/Light_Driver/lamp_ctrl.h"   /* 灯控模块头文件，按工程实际存放路径调整 */
/**
 * @description: 所有任务初始化代码
 * @return {*}
 */
// 1. 定义全局/静态缓冲区（必须≥153608字节，存储读取的图片数据）


void Hard_devInit(void)
{

	HAL_Init();                             /* 初始化HAL库 */
	sys_stm32_clock_init(28, 1, 2, 2 ,2);   /* 设置时钟,168Mhz */
    usart_init(115200);
	btim_tim6_int_init(1000 - 1, 168 - 1); /* 1Khz计数频率计数1000次1ms*/
    btim_tim3_int_init(1000 - 1,168 - 1);  
	delay_init(168);                        /* 延时初始化 */
	led_init();															 /* 指示灯初始化 */
	Lamp_Init();            /* 灯控 GPIO 初始化（灯全灭，不开任何灯）；CAN 收到开机信号后调用一次 Lamp_PowerOn()（仅日行灯常亮） */
//	iwdg_init(IWDG_PRESCALER_64, 1000);									 /* 预分频数为64,重载值为1500,溢出时间约为2s */
//    MX_FDCAN1_Init();
//    MX_FDCAN2_Init();    
}

/**
* @description:工作指示灯
 * @return {*}
 */
void Task_led_control(void)
{
	LED1_TOGGLE();

}

/**
* @description: 灯控任务（10ms 时间片）：Lamp_Task() 每周期一次性读取全局控制信号量
*               g_lamp_ctrl（7 个 0/1 开关量 uint8_t，CAN 报文解析处直接改写其成员），
*               推导转向/双闪模式、推进 2Hz 闪烁节拍，并刷新全部 12 路灯控 GPIO。
*               改写示例：g_lamp_ctrl.main_light = 1;（在 CAN 解析任务上下文中改写）
* @return {*}
*/
void Task_LampControl(void)
{
	Lamp_Task();
}


void Task_FDCAN1_Trans(void)
{
    

//   FDCAN2_Trans_Data();
    
}


void Task_R9DataScope(void)
{    
    
    
  

	 float data[] = 
	 {

          666,

	 };

	 for (int i = 0; i < sizeof(data) / sizeof(data[0]); i++)
	 {
	 	printf("%f",data[i]);
	 	if (i < sizeof(data) / sizeof(data[0]) - 1)
	 	{
	 		printf(",");
 		}
	 }
 printf("\r\n");
     

	

}


