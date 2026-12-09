/**
 ****************************************************************************************************
 * @file        usart.c
 * @brief       串口初始化代码(一般是串口1)，支持printf + 环形缓冲接收
 * @note        与原版的差异：串口接收中断里不再做"换行判断"，而是把收到的每一个字节
 *              压入环形缓冲区 s_rx_fifo[]，主循环里用 usart_rx_get() 取出来喂给协议解析状态机。
 ****************************************************************************************************
 */

#include "./SYSTEM/sys/sys.h"
#include "./SYSTEM/usart/usart.h"


/* 如果使用os,则包括下面的头文件即可 */
#if SYS_SUPPORT_OS
#include "os.h"                               /* os 使用 */
#endif

/******************************************************************************************/
/* 加入以下代码, 支持printf函数, 而不需要选择use MicroLIB */

#if 1
#if (__ARMCC_VERSION >= 6010050)                    /* 使用AC6编译器时 */
__asm(".global __use_no_semihosting\n\t");          /* 声明不使用半主机模式 */
__asm(".global __ARM_use_no_argv \n\t");            /* AC6下需要声明main函数为无参数格式 */

#else
/* 使用AC5编译器时, 要在这里定义__FILE 和 不使用半主机模式 */
#pragma import(__use_no_semihosting)

struct __FILE
{
    int handle;
};

#endif

/* 不使用半主机模式，至少需要重定义_ttywrch\_sys_exit\_sys_command_string函数,以同时兼容AC6和AC5模式 */
int _ttywrch(int ch)
{
    ch = ch;
    return ch;
}

/* 定义_sys_exit()以避免使用半主机模式 */
void _sys_exit(int x)
{
    x = x;
}

char *_sys_command_string(char *cmd, int len)
{
    return NULL;
}

/* FILE 在 stdio.h里面定义. */
FILE __stdout;

/* 重定义fputc函数, printf函数最终会通过调用fputc输出字符串到串口 */
int fputc(int ch, FILE *f)
{
    while ((USART_UX->ISR & 0X40) == 0);            /* 等待上一个字符发送完成 */

    USART_UX->TDR = (uint8_t)ch;                    /* 将要发送的字符 ch 写入到TDR寄存器 */
    return ch;
}
#endif
/*******************************************************************END*********************************************/

UART_HandleTypeDef g_uart1_handle;                  /* UART句柄 */

#if USART_EN_RX                                     /* 如果使能了接收 */

uint8_t g_rx_buffer[RXBUFFERSIZE];                  /* HAL库使用的串口接收缓冲 */

/* --------------------------------------------------------------------------------------------
 *  接收环形缓冲区(串口中断写, 主循环读)
 * ------------------------------------------------------------------------------------------ */
static uint8_t  s_rx_fifo[USART_RX_FIFO_SIZE];
static volatile uint16_t s_rx_in  = 0;              /* 写指针(中断里改) */
static uint16_t s_rx_out = 0;                       /* 读指针(主循环里改) */


/**
 * @brief       串口X初始化函数
 * @param       baudrate: 波特率, 根据自己需要设置波特率值
 * @note        注意: 必须设置正确的时钟源, 否则串口波特率就会设置异常.
 * @retval      无
 */
void usart_init(uint32_t baudrate)
{
    g_uart1_handle.Instance = USART_UX;                         /* USART1 */
    g_uart1_handle.Init.BaudRate = baudrate;                    /* 波特率 */
    g_uart1_handle.Init.WordLength = UART_WORDLENGTH_8B;        /* 字长为8位数据格式 */
    g_uart1_handle.Init.StopBits = UART_STOPBITS_1;             /* 一个停止位 */
    g_uart1_handle.Init.Parity = UART_PARITY_NONE;              /* 无奇偶校验位 */
    g_uart1_handle.Init.HwFlowCtl = UART_HWCONTROL_NONE;        /* 无硬件流控 */
    g_uart1_handle.Init.Mode = UART_MODE_TX_RX;                 /* 收发模式 */
    HAL_UART_Init(&g_uart1_handle);                             /* HAL_UART_Init()会使能UART1 */

    /* 该函数会开启接收中断：标志位UART_IT_RXNE，并且设置接收缓冲以及接收缓冲接收最大数据量 */
    HAL_UART_Receive_IT(&g_uart1_handle, (uint8_t *)g_rx_buffer, RXBUFFERSIZE);
}

/**
 * @brief       串口发送一串数据(阻塞式, 仅供协议层调用)
 * @param       buf : 待发送数据首地址
 * @param       len : 待发送数据长度
 * @retval      无
 */
void usart_send(uint8_t *buf, uint16_t len)
{
    HAL_UART_Transmit(&g_uart1_handle, buf, len, 1000);         /* 超时 1000ms */
}

/**
 * @brief       从接收环形缓冲区取出 1 个字节
 * @param       pdat: 取到的数据存放地址
 * @retval      1: 取到了一个字节; 0: 缓冲区为空
 */
uint8_t usart_rx_get(uint8_t *pdat)
{
    if (s_rx_in == s_rx_out)        /* 读写指针相等表示缓冲为空 */
    {
        return 0;
    }

    *pdat = s_rx_fifo[s_rx_out];
    s_rx_out = (s_rx_out + 1) % USART_RX_FIFO_SIZE;
    return 1;
}

/**
 * @brief       UART底层初始化函数
 * @param       huart: UART句柄类型指针
 * @note        此函数会被HAL_UART_Init()调用, 完成时钟使能、引脚配置、中断配置
 * @retval      无
 */
void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
    GPIO_InitTypeDef gpio_init_struct;
    if (huart->Instance == USART_UX)                            /* 如果是串口1，进行串口1 MSP初始化 */
    {
        USART_UX_CLK_ENABLE();                                  /* USART1 时钟使能 */
        USART_TX_GPIO_CLK_ENABLE();                             /* 发送引脚时钟使能 */
        USART_RX_GPIO_CLK_ENABLE();                             /* 接收引脚时钟使能 */

        gpio_init_struct.Pin = USART_TX_GPIO_PIN;               /* TX引脚 */
        gpio_init_struct.Mode = GPIO_MODE_AF_PP;                /* 复用推挽输出 */
        gpio_init_struct.Pull = GPIO_PULLUP;                    /* 上拉 */
        gpio_init_struct.Speed = GPIO_SPEED_FREQ_HIGH;          /* 高速 */
        gpio_init_struct.Alternate = USART_TX_GPIO_AF;          /* 复用为USART1 */
        HAL_GPIO_Init(USART_TX_GPIO_PORT, &gpio_init_struct);   /* 初始化发送引脚 */

        gpio_init_struct.Pin = USART_RX_GPIO_PIN;               /* RX引脚 */
        gpio_init_struct.Alternate = USART_RX_GPIO_AF;          /* 复用为USART1 */
        HAL_GPIO_Init(USART_RX_GPIO_PORT, &gpio_init_struct);   /* 初始化接收引脚 */

#if USART_EN_RX
        HAL_NVIC_EnableIRQ(USART_UX_IRQn);                      /* 使能USART1中断通道 */
        HAL_NVIC_SetPriority(USART_UX_IRQn, 3, 3);              /* 抢占优先级3，子优先级3 */
#endif
    }
}

/**
 * @brief       Rx传输回调函数(每收到1个字节进一次)
 * @param       huart: UART句柄类型指针
 * @retval      无
 */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    uint16_t next;

    if (huart->Instance == USART_UX)                /* 如果是串口1 */
    {
        next = (s_rx_in + 1) % USART_RX_FIFO_SIZE;

        if (next != s_rx_out)                       /* 环形缓冲没满才写入(满了就丢弃新数据) */
        {
            s_rx_fifo[s_rx_in] = g_rx_buffer[0];
            s_rx_in = next;
        }

        /* 重新开启一次中断接收 */
        HAL_UART_Receive_IT(&g_uart1_handle, (uint8_t *)g_rx_buffer, RXBUFFERSIZE);
    }
}

/**
 * @brief       串口1中断服务函数
 * @param       无
 * @retval      无
 */
void USART_UX_IRQHandler(void)
{
#if SYS_SUPPORT_OS                                  /* 使用OS */
    OSIntEnter();
#endif

    HAL_UART_IRQHandler(&g_uart1_handle);           /* 调用HAL库中断处理公用函数 */

#if SYS_SUPPORT_OS                                  /* 使用OS */
    OSIntExit();
#endif
}

#endif
