/**
 ****************************************************************************************************
 * @file        usart.c
 * @brief       串口驱动（USART1）——按《调角器通信协议 V1.0》重构
 *
 * 与原 ALIENTEK 驱动的差异：
 *   1. 接收由“单字节中断 + 换行结束符”改为 **DMA 循环缓冲 + 串口空闲中断(IDLE)**，
 *      不再依赖 0x0D/0x0A，可正确接收二进制协议帧（帧内允许出现 0x0D/0x0A 字节）；
 *   2. 收到的数据直接喂给协议层 rl_parse_buf()，完成帧同步与 CRC16 校验；
 *   3. 解析出的整帧进入帧队列，由 usart_process() 在主循环中调用 rl_dispatch() 分发，
 *      避免在中断内执行电机控制与 DMA 发送；
 *   4. 实现协议层发送钩子 rl_uart_send()（DMA 发送，内部拷贝到静态缓冲，避免栈缓冲失效）；
 *   5. 增加串口错误（溢出/帧错误/噪声）自恢复。
 *
 * 使用方式（main.c）：
 *      usart_init(115200);
 *      while (1)
 *      {
 *          usart_process();                              // 分发上位机指令
 *          RL_ReportTask(HAL_GetTick());                 // 周期上报 6 路状态
 *          RL_JogWatchdogTask(HAL_GetTick(), last_ms);   // 点动看门狗
 *      }
 *
 * 需要在别处实现的接口（见 recliner_protocol.c）：
 *      Board_GetStatus() / Motor_Jog() / Motor_ZeroCal() / Motor_EStop() / Motor_ClearFault()
 ****************************************************************************************************
 */

#include <string.h>
#include "./SYSTEM/sys/sys.h"
#include "./SYSTEM/usart/usart.h"

#if SYS_SUPPORT_OS
#include "os.h"
#endif

/******************************************************************************************/
/* printf 支持（不使用半主机模式） */

#if 1
#if (__ARMCC_VERSION >= 6010050)                    /* AC6 编译器 */
__asm(".global __use_no_semihosting\n\t");
__asm(".global __ARM_use_no_argv \n\t");
#else                                               /* AC5 编译器 */
#pragma import(__use_no_semihosting)
struct __FILE { int handle; };
#endif

int _ttywrch(int ch) { return ch; }
void _sys_exit(int x) { (void)x; }
char *_sys_command_string(char *cmd, int len) { (void)cmd; (void)len; return NULL; }

FILE __stdout;

/* 注意：printf 为轮询发送，仅调试使用；正常通信请走 rl_send_* 接口 */
int fputc(int ch, FILE *f)
{
    uint32_t tick = HAL_GetTick();
    while (g_uart1_handle.gState != HAL_UART_STATE_READY)      /* 等待 DMA 发送结束 */
    {
        if ((HAL_GetTick() - tick) > 50) break;
    }
    while ((USART_UX->ISR & 0x40) == 0);                       /* 等待发送数据寄存器空 */
    USART_UX->TDR = (uint8_t)ch;
    return ch;
}
#endif
/***********************************************END*******************************************/

/* ---------------------------------- 全局对象 ---------------------------------- */
UART_HandleTypeDef g_uart1_handle;                                  /* UART句柄 */
DMA_HandleTypeDef  g_dma_rx_handle;                                 /* RX DMA句柄 */
DMA_HandleTypeDef  g_dma_tx_handle;                                 /* TX DMA句柄 */

uint8_t     g_usart_rx_buf[USART_RX_BUF_SIZE];                      /* DMA 循环接收缓冲 */
static uint8_t  s_parse_buf[USART_RX_BUF_SIZE];                     /* 线性化后的待解析数据 */
static uint8_t  s_tx_buf[USART_TX_BUF_SIZE];                        /* DMA 发送缓冲（静态，防止栈失效） */
static uint16_t s_rx_pos = 0;                                       /* 上次解析到的 DMA 写指针 */
static uint32_t s_tx_drop = 0;                                      /* 发送丢弃计数（调试用） */

rl_parser_t g_rl_parser;                                            /* 协议解析器 */

/* 已解析帧队列（中断入队，主循环出队） */
static rl_frame_t       s_frame_q[USART_FRAME_Q_SIZE];
static volatile uint8_t s_q_head = 0;
static volatile uint8_t s_q_tail = 0;

/* ---------------------------------- 内部函数 ---------------------------------- */

/**
 * @brief   协议层帧回调：把完整帧放入队列，交由主循环分发
 */
static void usart_frame_cb(const rl_frame_t *f, void *ctx)
{
    uint8_t next = (uint8_t)((s_q_head + 1) % USART_FRAME_Q_SIZE);
    (void)ctx;
    if (next != s_q_tail)                       /* 队列未满 */
    {
        s_frame_q[s_q_head] = *f;
        s_q_head = next;
    }
}

/**
 * @brief   从 DMA 循环缓冲取出新数据并交给协议层解析
 * @note    IDLE 中断与主循环均可调用
 */
void usart_rx_process(void)
{
    uint16_t remain, pos, len = 0;

    if (g_uart1_handle.hdmarx == NULL) return;

    remain = (uint16_t)__HAL_DMA_GET_COUNTER(g_uart1_handle.hdmarx);   /* 剩余待接收字节数 */
    pos    = (uint16_t)(USART_RX_BUF_SIZE - remain);                   /* DMA 当前写指针 */

    if (pos == s_rx_pos) return;                                       /* 无新数据 */

    if (pos > s_rx_pos)                                                /* 未回绕 */
    {
        len = (uint16_t)(pos - s_rx_pos);
        memcpy(s_parse_buf, &g_usart_rx_buf[s_rx_pos], len);
    }
    else                                                               /* 已回绕：拼接两段 */
    {
        uint16_t first = (uint16_t)(USART_RX_BUF_SIZE - s_rx_pos);
        memcpy(s_parse_buf, &g_usart_rx_buf[s_rx_pos], first);
        if (pos > 0) memcpy(&s_parse_buf[first], &g_usart_rx_buf[0], pos);
        len = (uint16_t)(first + pos);
    }

    s_rx_pos = pos;

    if (len) rl_parse_buf(&g_rl_parser, s_parse_buf, len, usart_frame_cb, NULL);
}

/**
 * @brief   主循环调用：分发已解析的协议帧
 */
void usart_process(void)
{
    while (s_q_tail != s_q_head)
    {
        rl_frame_t f = s_frame_q[s_q_tail];
        s_q_tail = (uint8_t)((s_q_tail + 1) % USART_FRAME_Q_SIZE);
        rl_dispatch(&f);                        /* 执行指令并回 ACK */
    }
    usart_rx_process();                         /* 冗余处理：防止 IDLE 丢失导致数据滞留 */
}

/**
 * @brief   DMA 发送一帧数据
 */
void usart_send_buf(const uint8_t *buf, uint16_t len)
{
    uint32_t tick;

    if (buf == NULL || len == 0 || len > USART_TX_BUF_SIZE) return;

    tick = HAL_GetTick();
    while (g_uart1_handle.gState != HAL_UART_STATE_READY)      /* 等待上次 DMA 发送完成 */
    {
        if ((HAL_GetTick() - tick) > 50)                       /* 超时保护：丢弃本帧，绝不阻塞主循环 */
        {
            s_tx_drop++;
            return;
        }
    }

    memcpy(s_tx_buf, buf, len);
    if (HAL_UART_Transmit_DMA(&g_uart1_handle, s_tx_buf, len) != HAL_OK)
    {
        HAL_UART_Transmit(&g_uart1_handle, s_tx_buf, len, 50); /* 兜底：阻塞发送 */
    }
}

/**
 * @brief   协议层发送钩子（覆盖 recliner_protocol.c 中的 weak 实现）
 */
void rl_uart_send(const uint8_t *data, uint16_t len)
{
    usart_send_buf(data, len);
}

uint32_t usart_rx_frames(void) { return g_rl_parser.ok_cnt; }
uint32_t usart_rx_errors(void) { return g_rl_parser.err_cnt; }

/* ---------------------------------- 初始化 ---------------------------------- */

/**
 * @brief   串口初始化
 * @param   baudrate : 波特率（上位机默认 115200）
 */
void usart_init(uint32_t baudrate)
{
    rl_parser_init(&g_rl_parser);                               /* 复位协议解析器 */

    g_uart1_handle.Instance          = USART_UX;
    g_uart1_handle.Init.BaudRate     = baudrate;
    g_uart1_handle.Init.WordLength   = UART_WORDLENGTH_8B;
    g_uart1_handle.Init.StopBits     = UART_STOPBITS_1;
    g_uart1_handle.Init.Parity       = UART_PARITY_NONE;
    g_uart1_handle.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    g_uart1_handle.Init.Mode         = UART_MODE_TX_RX;
    g_uart1_handle.Init.OverSampling = UART_OVERSAMPLING_16;
    HAL_UART_Init(&g_uart1_handle);

    /* 启动 DMA 循环接收（不依赖 HAL 的接收完成回调） */
    HAL_UART_Receive_DMA(&g_uart1_handle, g_usart_rx_buf, USART_RX_BUF_SIZE);

    /* 使能串口空闲中断：总线空闲即认为一帧结束，立即解析 */
    __HAL_UART_CLEAR_IDLEFLAG(&g_uart1_handle);
    __HAL_UART_ENABLE_IT(&g_uart1_handle, UART_IT_IDLE);
}

/**
 * @brief   UART 底层初始化（时钟 / 引脚 / DMA / 中断）
 */
void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
    GPIO_InitTypeDef gpio_init_struct;

    if (huart->Instance == USART_UX)
    {
        USART_UX_CLK_ENABLE();
        USART_TX_GPIO_CLK_ENABLE();
        USART_RX_GPIO_CLK_ENABLE();

        gpio_init_struct.Pin       = USART_TX_GPIO_PIN;
        gpio_init_struct.Mode      = GPIO_MODE_AF_PP;
        gpio_init_struct.Pull      = GPIO_PULLUP;
        gpio_init_struct.Speed     = GPIO_SPEED_FREQ_HIGH;
        gpio_init_struct.Alternate = USART_TX_GPIO_AF;
        HAL_GPIO_Init(USART_TX_GPIO_PORT, &gpio_init_struct);

        gpio_init_struct.Pin       = USART_RX_GPIO_PIN;
        gpio_init_struct.Alternate = USART_RX_GPIO_AF;
        HAL_GPIO_Init(USART_RX_GPIO_PORT, &gpio_init_struct);

        /* ---------------- RX DMA：循环模式 ---------------- */
        USART_RX_DMA_CLK_ENABLE();
        g_dma_rx_handle.Instance                 = USART_RX_DMA_INSTANCE;
        g_dma_rx_handle.Init.Request             = USART_RX_DMA_REQUEST;
        g_dma_rx_handle.Init.Direction           = DMA_PERIPH_TO_MEMORY;
        g_dma_rx_handle.Init.PeriphInc           = DMA_PINC_DISABLE;
        g_dma_rx_handle.Init.MemInc              = DMA_MINC_ENABLE;
        g_dma_rx_handle.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
        g_dma_rx_handle.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
        g_dma_rx_handle.Init.Mode                = DMA_CIRCULAR;
        g_dma_rx_handle.Init.Priority            = DMA_PRIORITY_HIGH;
        HAL_DMA_Init(&g_dma_rx_handle);
        __HAL_LINKDMA(huart, hdmarx, g_dma_rx_handle);

        /* ---------------- TX DMA：普通模式 ---------------- */
        USART_TX_DMA_CLK_ENABLE();
        g_dma_tx_handle.Instance                 = USART_TX_DMA_INSTANCE;
        g_dma_tx_handle.Init.Request             = USART_TX_DMA_REQUEST;
        g_dma_tx_handle.Init.Direction           = DMA_MEMORY_TO_PERIPH;
        g_dma_tx_handle.Init.PeriphInc           = DMA_PINC_DISABLE;
        g_dma_tx_handle.Init.MemInc              = DMA_MINC_ENABLE;
        g_dma_tx_handle.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
        g_dma_tx_handle.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
        g_dma_tx_handle.Init.Mode                = DMA_NORMAL;
        g_dma_tx_handle.Init.Priority            = DMA_PRIORITY_HIGH;
        HAL_DMA_Init(&g_dma_tx_handle);
        __HAL_LINKDMA(huart, hdmatx, g_dma_tx_handle);

        /* ---------------- 中断配置 ---------------- */
        HAL_NVIC_SetPriority(USART_UX_IRQn, 3, 3);
        HAL_NVIC_EnableIRQ(USART_UX_IRQn);

        HAL_NVIC_SetPriority(USART_RX_DMA_IRQn, 3, 2);
        HAL_NVIC_EnableIRQ(USART_RX_DMA_IRQn);

        HAL_NVIC_SetPriority(USART_TX_DMA_IRQn, 3, 2);
        HAL_NVIC_EnableIRQ(USART_TX_DMA_IRQn);
    }
}

/* ---------------------------------- 中断服务函数 ---------------------------------- */

/**
 * @brief   串口1中断服务函数（空闲中断 + HAL 公共处理）
 */
void USART_UX_IRQHandler(void)
{
#if SYS_SUPPORT_OS
    OSIntEnter();
#endif

    if (__HAL_UART_GET_FLAG(&g_uart1_handle, UART_FLAG_IDLE))   /* 总线空闲：一帧接收完成 */
    {
        __HAL_UART_CLEAR_IDLEFLAG(&g_uart1_handle);             /* 必须清除，否则反复进入中断 */
        usart_rx_process();                                     /* 立即送入协议层解析 */
    }

    HAL_UART_IRQHandler(&g_uart1_handle);

#if SYS_SUPPORT_OS
    OSIntExit();
#endif
}

/**
 * @brief   RX DMA 中断（HAL 内部状态维护）
 */
void USART_RX_DMA_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&g_dma_rx_handle);
}

/**
 * @brief   TX DMA 中断（发送完成，释放 gState）
 */
void USART_TX_DMA_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&g_dma_tx_handle);
}

/**
 * @brief   接收完成回调：循环 DMA 下不做任何重装，交由 IDLE 处理
 */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    (void)huart;
}

/**
 * @brief   串口错误回调：溢出/帧错/噪声后重启 DMA 接收，保证通信自恢复
 */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART_UX)
    {
        HAL_UART_AbortReceive(huart);
        s_rx_pos = 0;
        HAL_UART_Receive_DMA(huart, g_usart_rx_buf, USART_RX_BUF_SIZE);
        __HAL_UART_CLEAR_IDLEFLAG(huart);
        __HAL_UART_ENABLE_IT(huart, UART_IT_IDLE);
    }
}
