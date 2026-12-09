/**
 ****************************************************************************************************
 * @file        usart.h
 * @brief       串口初始化代码(一般是串口1)，支持printf + 环形缓冲接收
 * @note        在正点原子原版基础上做了最小改动：
 *              1. 删除了原来的"换行结束"接收方式(g_usart_rx_buf / g_usart_rx_sta)
 *              2. 新增 256 字节接收环形缓冲区，供协议层 usart_rx_get() 逐字节取数
 *              3. 新增 usart_send() 阻塞发送函数，供协议层组帧后发送
 ****************************************************************************************************
 */

#ifndef _USART_H
#define _USART_H

#include "stdio.h"
#include "./SYSTEM/sys/sys.h"


/*******************************************************************************************************/
/* 引脚 和 串口 定义
 * 默认是针对USART1的.
 * 注意: 通过修改下面这些宏定义,可以支持USART1~UART7任意一个串口.
 */

#define USART_TX_GPIO_PORT              GPIOA
#define USART_TX_GPIO_PIN               GPIO_PIN_9
#define USART_TX_GPIO_AF                GPIO_AF7_USART1
#define USART_TX_GPIO_CLK_ENABLE()      do{ __HAL_RCC_GPIOA_CLK_ENABLE(); }while(0)   /* 发送引脚时钟使能 */

#define USART_RX_GPIO_PORT              GPIOA
#define USART_RX_GPIO_PIN               GPIO_PIN_10
#define USART_RX_GPIO_AF                GPIO_AF7_USART1
#define USART_RX_GPIO_CLK_ENABLE()      do{ __HAL_RCC_GPIOA_CLK_ENABLE(); }while(0)   /* 接收引脚时钟使能 */

#define USART_UX                        USART1
#define USART_UX_IRQn                   USART1_IRQn
#define USART_UX_IRQHandler             USART1_IRQHandler
#define USART_UX_CLK_ENABLE()           do{ __HAL_RCC_USART1_CLK_ENABLE(); }while(0)  /* USART1 时钟使能 */

/*******************************************************************************************************/

#define USART_EN_RX         1                       /* 使能（1）/禁止（0）串口1接收 */
#define RXBUFFERSIZE        1                       /* HAL库单次接收缓存大小(1字节中断) */
#define USART_RX_FIFO_SIZE  256                     /* 接收环形缓冲区大小, 必须 >= 最长一帧(134字节)的2倍 */

extern UART_HandleTypeDef g_uart1_handle;           /* UART句柄 */

void usart_init(uint32_t baudrate);                 /* 串口初始化函数 */
void usart_send(uint8_t *buf, uint16_t len);        /* 串口发送一串数据(阻塞) */
uint8_t usart_rx_get(uint8_t *pdat);                /* 从接收环形缓冲取1字节: 1=取到, 0=缓冲为空 */

#endif
