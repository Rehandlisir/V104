/**
 ****************************************************************************************************
 * @file        myiic.h
 * @author      正点原子团队(ALIENTEK)
 * @version     V1.0
 * @date        2021-10-23
 * @brief       IIC_GYR1 驱动代码
 * @license     Copyright (c) 2020-2032, 广州市星翼电子科技有限公司
 ****************************************************************************************************
 * @attention
 *
 * 实验平台:正点原子 探索者 F407开发板
 * 在线视频:www.yuanzige.com
 * 技术论坛:www.openedv.com
 * 公司网址:www.alientek.com
 * 购买地址:openedv.taobao.com
 *
 * 修改说明
 * V1.0 20211023
 * 第一次发布
 *
 ****************************************************************************************************
 */
 
#ifndef __MYIIC_GYR1_H
#define __MYIIC_GYR1_H

#include "./SYSTEM/sys/sys.h"


/******************************************************************************************/
/* GYRO1 引脚 定义 */

#define IIC_GYR1_SCL_GPIO_PORT               GPIOA
#define IIC_GYR1_SCL_GPIO_PIN                GPIO_PIN_6
#define IIC_GYR1_SCL_GPIO_CLK_ENABLE()       do{ __HAL_RCC_GPIOA_CLK_ENABLE(); }while(0)   /* PA口时钟使能 */

#define IIC_GYR1_SDA_GPIO_PORT               GPIOA
#define IIC_GYR1_SDA_GPIO_PIN                GPIO_PIN_5
#define IIC_GYR1_SDA_GPIO_CLK_ENABLE()       do{ __HAL_RCC_GPIOA_CLK_ENABLE(); }while(0)   /* PA口时钟使能 */


/******************************************************************************************/

/* IO操作 */
#define IIC_GYR1_SCL(x)        do{ x ? \
                              HAL_GPIO_WritePin(IIC_GYR1_SCL_GPIO_PORT, IIC_GYR1_SCL_GPIO_PIN, GPIO_PIN_SET) : \
                              HAL_GPIO_WritePin(IIC_GYR1_SCL_GPIO_PORT, IIC_GYR1_SCL_GPIO_PIN, GPIO_PIN_RESET); \
                          }while(0)       /* SCL */

#define IIC_GYR1_SDA(x)        do{ x ? \
                              HAL_GPIO_WritePin(IIC_GYR1_SDA_GPIO_PORT, IIC_GYR1_SDA_GPIO_PIN, GPIO_PIN_SET) : \
                              HAL_GPIO_WritePin(IIC_GYR1_SDA_GPIO_PORT, IIC_GYR1_SDA_GPIO_PIN, GPIO_PIN_RESET); \
                          }while(0)       /* SDA */

#define IIC_GYR1_READ_SDA     HAL_GPIO_ReadPin(IIC_GYR1_SDA_GPIO_PORT, IIC_GYR1_SDA_GPIO_PIN) /* 读取SDA */

#define IIC_GYR1_READ_SCL     HAL_GPIO_ReadPin(IIC_GYR1_SCL_GPIO_PORT, IIC_GYR1_SCL_GPIO_PIN) /* 读取SCL */
													
/* IIC_GYR1所有操作函数 */
void iic_init(void);            /* 初始化IIC_GYR1的IO口 */
void IIC_Start(void);           /* 发送IIC_GYR1开始信号 */
void IIC_Stop(void);            /* 发送IIC_GYR1停止信号 */
void iic_ack(void);             /* IIC_GYR1发送ACK信号 */
void iic_nack(void);            /* IIC_GYR1不发送ACK信号 */
uint8_t IIC_Wait_Ack(void);     /* IIC_GYR1等待ACK信号 */
void IIC_Send_Byte(uint8_t txd);/* IIC_GYR1发送一个字节 */
uint8_t IIC_Read_Byte(unsigned char ack);/* IIC_GYR1读取一个字节 */

#endif

