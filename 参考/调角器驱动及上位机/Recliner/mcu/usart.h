/**
 ****************************************************************************************************
 * @file        usart.h
 * @brief       串口驱动（USART1）——已按《调角器通信协议 V1.0》重构
 *              收：DMA 循环接收 + 空闲中断(IDLE) -> rl_parse_buf() -> 帧队列
 *              发：DMA 发送，并实现协议层 rl_uart_send()
 * @note        依赖 recliner_protocol.h / recliner_protocol.c
 *              115200 / 8 / N / 1，无流控
 ****************************************************************************************************
 */

#ifndef _USART_H
#define _USART_H

#include "stdio.h"
#include "./SYSTEM/sys/sys.h"
#include "recliner_protocol.h"

/******************************** 引脚与串口定义（USART1: PA9/PA10） ********************************/
#define USART_TX_GPIO_PORT              GPIOA
#define USART_TX_GPIO_PIN               GPIO_PIN_9
#define USART_TX_GPIO_AF                GPIO_AF7_USART1
#define USART_TX_GPIO_CLK_ENABLE()      do{ __HAL_RCC_GPIOA_CLK_ENABLE(); }while(0)

#define USART_RX_GPIO_PORT              GPIOA
#define USART_RX_GPIO_PIN               GPIO_PIN_10
#define USART_RX_GPIO_AF                GPIO_AF7_USART1
#define USART_RX_GPIO_CLK_ENABLE()      do{ __HAL_RCC_GPIOA_CLK_ENABLE(); }while(0)

#define USART_UX                        USART1
#define USART_UX_IRQn                   USART1_IRQn
#define USART_UX_IRQHandler             USART1_IRQHandler
#define USART_UX_CLK_ENABLE()           do{ __HAL_RCC_USART1_CLK_ENABLE(); }while(0)

/******************************** DMA 定义（G4 系列：DMA + DMAMUX） ********************************/
/* 如与其它外设冲突，只需改这 4 组宏（注意同步修改 usart.c 中的中断服务函数） */
#define USART_RX_DMA_CLK_ENABLE()       do{ __HAL_RCC_DMAMUX1_CLK_ENABLE(); __HAL_RCC_DMA1_CLK_ENABLE(); }while(0)
#define USART_RX_DMA_INSTANCE           DMA1_Channel1
#define USART_RX_DMA_REQUEST            DMA_REQUEST_USART1_RX
#define USART_RX_DMA_IRQn               DMA1_Channel1_IRQn
#define USART_RX_DMA_IRQHandler         DMA1_Channel1_IRQHandler

#define USART_TX_DMA_CLK_ENABLE()       do{ __HAL_RCC_DMAMUX1_CLK_ENABLE(); __HAL_RCC_DMA1_CLK_ENABLE(); }while(0)
#define USART_TX_DMA_INSTANCE           DMA1_Channel2
#define USART_TX_DMA_REQUEST            DMA_REQUEST_USART1_TX
#define USART_TX_DMA_IRQn               DMA1_Channel2_IRQn
#define USART_TX_DMA_IRQHandler         DMA1_Channel2_IRQHandler

/******************************** 缓冲与队列配置 ********************************/
#define USART_RX_BUF_SIZE       256         /* DMA 循环接收缓冲（>= 2 倍最大帧长 112） */
#define USART_TX_BUF_SIZE       256         /* DMA 发送缓冲（>= 最大帧长） */
#define USART_FRAME_Q_SIZE      8           /* 已解析帧队列深度 */

extern UART_HandleTypeDef g_uart1_handle;                   /* UART句柄 */
extern DMA_HandleTypeDef  g_dma_rx_handle;                  /* RX DMA句柄 */
extern DMA_HandleTypeDef  g_dma_tx_handle;                  /* TX DMA句柄 */
extern uint8_t            g_usart_rx_buf[USART_RX_BUF_SIZE];/* DMA 循环接收缓冲 */
extern rl_parser_t        g_rl_parser;                      /* 协议解析器 */

void     usart_init(uint32_t baudrate);                     /* 串口初始化（115200） */
void     usart_process(void);                               /* 主循环调用：分发已解析帧 -> rl_dispatch() */
void     usart_rx_process(void);                            /* 解析 DMA 缓冲中的新数据（IDLE 中断与主循环均可调用） */
void     usart_send_buf(const uint8_t *buf, uint16_t len);  /* DMA 发送一帧数据 */
uint32_t usart_rx_frames(void);                             /* 成功帧计数（调试用） */
uint32_t usart_rx_errors(void);                             /* 错误帧/字节计数（调试用） */

#endif
