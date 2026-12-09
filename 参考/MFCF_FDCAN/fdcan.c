  /**
 * @FilePath     : /MFCM/Drivers/BSP/CAN/fdcan.c
 * @Description  : MFCM(STM32H743IITX) 双路FDCAN驱动
 *                 FDCAN1 = 系统总线(PM/ESP/RK3588/PLM/RLM/AMOLED, MFCM=0x02)
 *                 FDCAN2 = JSM遥杆总线(JSM=0x01, MFCM=0x02)
 *                 两路均为FDCAN模式(FD+BRS): 仲裁段500Kbps / 数据段2Mbps
 *                 接收采用中断方式(RX FIFO0新报文中断), 无需周期接收轮询任务
 * @Author       : lisir lisir@rehand.com
 * @Version      : 1.0.0 MFCM专用版本
 * @LastEditTime : 2026-12-03
 * @2024 by Rehand Medical Technology Co., LTD, All Rights Reserved.
 */

#include <string.h>
#include <math.h>
#include "./BSP/CAN/can.h"
#include "./BSP/KEY/key.h"
#include "./BSP/RGB/lp50xx_driver.h"

/* ===================== 时钟与位时序说明 =====================
 * FDCAN内核时钟: RCC_FDCANCLKSOURCE_PLL (PLL1Q输出)
 * 系统时钟400MHz时 PLL1Q = 200MHz
 *
 * 仲裁段 500Kbps: 200M / (NominalPrescaler * (Seg1 + Seg2 + 1))
 *                = 200M / (10 * (31 + 8 + 1)) = 500K, 采样点80%
 * 数据段 2Mbps:   200M / (DataPrescaler * (DSeg1 + DSeg2 + 1))
 *                = 200M / (10 * (7 + 2 + 1))  = 2M,  采样点80%
 * 若PLL1Q分频配置改变, 请同步修改以下位时序参数
 */
#define FDCAN_KERNEL_CLK_MHZ        200     /* FDCAN内核时钟频率(MHz) */

/* 仲裁段位时序 */
#define FDCAN_NOMINAL_PRESCALER     10
#define FDCAN_NOMINAL_SJW           8
#define FDCAN_NOMINAL_SEG1          31
#define FDCAN_NOMINAL_SEG2          8

/* 数据段位时序(BRS) */
#define FDCAN_DATA_PRESCALER        10
#define FDCAN_DATA_SJW              2
#define FDCAN_DATA_SEG1             7
#define FDCAN_DATA_SEG2             2

/* ===================== DLC转换表 ===================== */
static const uint8_t dlc_to_bytes[] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64
};

/* FDCAN句柄 */
FDCAN_HandleTypeDef hfdcan1;
FDCAN_HandleTypeDef hfdcan2;

/* ===================== 全局数据联合体 ===================== */
/* FDCAN1 下行数据(MFCM->系统总线, ID=0x02), 内含CAN2整合数据 */
MFCM_CAN1_node_Data g_can1_tx_data = {0};

/* FDCAN2 下行数据(MFCM->JSM, ID=0x02) */
MFCM_CAN2_node_Data g_can2_tx_data = {0};

/* FDCAN2 上行JSM节点数据(JSM->MFCM, ID=0x01) */
JSM_node_Data g_jsm_rx_data = {0};

/* FDCAN1 上行各节点数据, 按节点ID筛选赋值 */
ESP_node_Data    g_esp_rx_data   = {0};     /* ID=0x03 */
RK3576_node_Data g_rk_rx_data    = {0};     /* ID=0x04 */
PM_node_Data     g_pm_rx_data    = {0};     /* ID=0x01 */
PLM_node_Data    g_plm_rx_data   = {0};     /* ID=0x05 */
RLM_node_Data    g_rlm_rx_data   = {0};     /* ID=0x06 */
AMOLED_node_Data g_amoled_rx_data = {0};    /* ID=0x07 */

/* ===================== 节点在线监控 ===================== */
/* 掉线判定阈值: 一般取节点发送周期的3~5倍(如节点100ms一帧, 阈值设300~500ms) */
#define CAN_NODE_OFFLINE_TIMEOUT_MS   1000

typedef struct {
    uint32_t last_rx_tick;   /* 最近一次收到该节点报文的系统tick */
    uint8_t  online;         /* 1=在线 0=离线(含从未收到) */
} CAN_NodeMonitor_t;

static CAN_NodeMonitor_t can1_monitor[8] = {0};  /* CAN1按节点ID索引(0x01~0x07) */
static CAN_NodeMonitor_t can2_jsm_monitor = {0}; /* CAN2只有JSM一个上行节点 */

/* ===================== 内部工具函数 ===================== */

/* 字节长度 -> DLC寄存器编码(高16位格式) */
static uint32_t length_to_dlc(uint8_t length)
{
    return ((uint32_t)FDCAN_DLC_SIZE(length)) << 16;
}

/* DLC寄存器编码 -> 实际字节长度 */
static uint8_t dlc_to_length(uint32_t dlc)
{
    uint32_t index = (dlc >> 16) & 0x0F;
    if (index >= (sizeof(dlc_to_bytes) / sizeof(dlc_to_bytes[0]))) return 0;
    return dlc_to_bytes[index];
}

/* 按接收帧内容填充节点联合体: 先清零再拷贝有效字节, 防止残留脏数据
 * 本函数在接收中断中调用; 主循环读取侧请用FDCAN_IRQ_ENTER()/FDCAN_IRQ_EXIT()
 * 临界区保护, 避免多字节字段读到"半新半旧"的撕裂数据 */
static void node_data_fill(void *node, const uint8_t *src, uint8_t len, uint8_t cap)
{
    uint8_t copy_len = (len > cap) ? cap : len;
    memset(node, 0, cap);
    memcpy(node, src, copy_len);
}

/* ===================== 初始化 ===================== */

/* FDCAN1 初始化: 系统总线, FD+BRS 500K/2M */
uint8_t MX_FDCAN1_Init(void)
{
    HAL_FDCAN_DeInit(&hfdcan1);                             /* 先清除以前的设置 */

    hfdcan1.Instance = FDCAN1;
    hfdcan1.Init.FrameFormat          = FDCAN_FRAME_FD_BRS; /* FDCAN模式, 数据段使能BRS */
    hfdcan1.Init.Mode                 = FDCAN_MODE_NORMAL;
    hfdcan1.Init.AutoRetransmission   = ENABLE;
    hfdcan1.Init.TransmitPause        = ENABLE;
    hfdcan1.Init.ProtocolException    = DISABLE;

    /* 仲裁段500K @200M内核时钟 */
    hfdcan1.Init.NominalPrescaler     = FDCAN_NOMINAL_PRESCALER;
    hfdcan1.Init.NominalSyncJumpWidth = FDCAN_NOMINAL_SJW;
    hfdcan1.Init.NominalTimeSeg1      = FDCAN_NOMINAL_SEG1;
    hfdcan1.Init.NominalTimeSeg2      = FDCAN_NOMINAL_SEG2;

    /* 数据段2M @200M内核时钟 */
    hfdcan1.Init.DataPrescaler        = FDCAN_DATA_PRESCALER;
    hfdcan1.Init.DataSyncJumpWidth    = FDCAN_DATA_SJW;
    hfdcan1.Init.DataTimeSeg1         = FDCAN_DATA_SEG1;
    hfdcan1.Init.DataTimeSeg2         = FDCAN_DATA_SEG2;

    /* 消息RAM: FDCAN1从0开始 */
    hfdcan1.Init.MessageRAMOffset     = 0;
    hfdcan1.Init.StdFiltersNbr        = 1;
    hfdcan1.Init.ExtFiltersNbr        = 0;
    hfdcan1.Init.RxFifo0ElmtsNbr      = 16;
    hfdcan1.Init.RxFifo0ElmtSize      = FDCAN_DATA_BYTES_64;
    hfdcan1.Init.RxBuffersNbr         = 0;
    hfdcan1.Init.TxEventsNbr          = 0;
    hfdcan1.Init.TxBuffersNbr         = 0;
    hfdcan1.Init.TxFifoQueueElmtsNbr  = 16;
    hfdcan1.Init.TxFifoQueueMode      = FDCAN_TX_FIFO_OPERATION;
    hfdcan1.Init.TxElmtSize           = FDCAN_DATA_BYTES_64;

    if (HAL_FDCAN_Init(&hfdcan1) != HAL_OK)
    {
        return 1;
    }

    /* 全接收掩码滤波 -> FIFO0, 节点ID筛选由接收任务软件完成 */
    FDCAN_FilterTypeDef fdccan1_filter =
    {
        .IdType      = FDCAN_STANDARD_ID,
        .FilterIndex = 0,
        .FilterType  = FDCAN_FILTER_MASK,
        .FilterConfig = FDCAN_FILTER_TO_RXFIFO0,
        .FilterID1   = 0x0000,
        .FilterID2   = 0x0000
    };
    if (HAL_FDCAN_ConfigFilter(&hfdcan1, &fdccan1_filter) != HAL_OK)
    {
        return 2;
    }
    /* 拒收所有不匹配的标准帧/扩展帧, 拒收远程帧 */
    if (HAL_FDCAN_ConfigGlobalFilter(&hfdcan1, FDCAN_REJECT, FDCAN_REJECT,
                                     FDCAN_FILTER_REMOTE, FDCAN_FILTER_REMOTE) != HAL_OK)
    {
        return 3;
    }

    if (HAL_FDCAN_Start(&hfdcan1) != HAL_OK)
    {
        return 4;
    }

    /* 使能RX FIFO0新报文中断, 接收走中断 */
    HAL_FDCAN_ActivateNotification(&hfdcan1, FDCAN_IT_RX_FIFO0_NEW_MESSAGE, 0);

    /* 打开CAN1收发器、退出待机 */
    CAN1_ENABLE();
    CAN1_STB_DIS();
    return 0;
}

/* FDCAN2 初始化: JSM总线, FD+BRS 500K/2M */
uint8_t MX_FDCAN2_Init(void)
{
    HAL_FDCAN_DeInit(&hfdcan2);

    hfdcan2.Instance = FDCAN2;
    hfdcan2.Init.FrameFormat          = FDCAN_FRAME_FD_BRS; /* FDCAN模式, 数据段使能BRS */
    hfdcan2.Init.Mode                 = FDCAN_MODE_NORMAL;
    hfdcan2.Init.AutoRetransmission   = ENABLE;
    hfdcan2.Init.TransmitPause        = ENABLE;
    hfdcan2.Init.ProtocolException    = DISABLE;

    hfdcan2.Init.NominalPrescaler     = FDCAN_NOMINAL_PRESCALER;
    hfdcan2.Init.NominalSyncJumpWidth = FDCAN_NOMINAL_SJW;
    hfdcan2.Init.NominalTimeSeg1      = FDCAN_NOMINAL_SEG1;
    hfdcan2.Init.NominalTimeSeg2      = FDCAN_NOMINAL_SEG2;

    hfdcan2.Init.DataPrescaler        = FDCAN_DATA_PRESCALER;
    hfdcan2.Init.DataSyncJumpWidth    = FDCAN_DATA_SJW;
    hfdcan2.Init.DataTimeSeg1         = FDCAN_DATA_SEG1;
    hfdcan2.Init.DataTimeSeg2         = FDCAN_DATA_SEG2;

    /* 消息RAM: FDCAN1占用0~575词, FDCAN2从1024开始 */
    hfdcan2.Init.MessageRAMOffset     = 1024;
    hfdcan2.Init.StdFiltersNbr        = 1;
    hfdcan2.Init.ExtFiltersNbr        = 0;
    hfdcan2.Init.RxFifo0ElmtsNbr      = 16;
    hfdcan2.Init.RxFifo0ElmtSize      = FDCAN_DATA_BYTES_64;
    hfdcan2.Init.RxBuffersNbr         = 0;
    hfdcan2.Init.TxEventsNbr          = 0;
    hfdcan2.Init.TxBuffersNbr         = 0;
    hfdcan2.Init.TxFifoQueueElmtsNbr  = 16;
    hfdcan2.Init.TxFifoQueueMode      = FDCAN_TX_FIFO_OPERATION;
    hfdcan2.Init.TxElmtSize           = FDCAN_DATA_BYTES_64;

    if (HAL_FDCAN_Init(&hfdcan2) != HAL_OK)
    {
        return 1;
    }

    FDCAN_FilterTypeDef fdccan2_filter =
    {
        .IdType      = FDCAN_STANDARD_ID,
        .FilterIndex = 0,
        .FilterType  = FDCAN_FILTER_MASK,
        .FilterConfig = FDCAN_FILTER_TO_RXFIFO0,
        .FilterID1   = 0x0000,
        .FilterID2   = 0x0000
    };
    if (HAL_FDCAN_ConfigFilter(&hfdcan2, &fdccan2_filter) != HAL_OK)
    {
        return 2;
    }
    if (HAL_FDCAN_ConfigGlobalFilter(&hfdcan2, FDCAN_REJECT, FDCAN_REJECT,
                                     FDCAN_FILTER_REMOTE, FDCAN_FILTER_REMOTE) != HAL_OK)
    {
        return 3;
    }

    if (HAL_FDCAN_Start(&hfdcan2) != HAL_OK)
    {
        return 4;
    }

    /* 使能RX FIFO0新报文中断, 接收走中断 */
    HAL_FDCAN_ActivateNotification(&hfdcan2, FDCAN_IT_RX_FIFO0_NEW_MESSAGE, 0);

    return 0;
}

/* 双路CAN统一初始化, 供时间片调度器启动时调用 */
uint8_t MFCM_FDCAN_Init(void)
{
    uint8_t ret = MX_FDCAN1_Init();
    if (ret != 0) return ret;
    return MX_FDCAN2_Init();
}

/* ===================== Msp底层初始化 ===================== */
void HAL_FDCAN_MspInit(FDCAN_HandleTypeDef *fdcanHandle)
{
    GPIO_InitTypeDef GPIO_InitStruct = {0};
    RCC_PeriphCLKInitTypeDef PeriphClkInit = {0};

    /* FDCAN内核时钟选择PLL (PLL1Q输出, 系统时钟400M时为200M) */
    PeriphClkInit.PeriphClockSelection = RCC_PERIPHCLK_FDCAN;
    PeriphClkInit.FdcanClockSelection  = RCC_FDCANCLKSOURCE_PLL;
    if (HAL_RCCEx_PeriphCLKConfig(&PeriphClkInit) != HAL_OK)
    {
        /* 时钟配置失败 */
        return;
    }

    if (fdcanHandle->Instance == FDCAN1)
    {
        __HAL_RCC_FDCAN_CLK_ENABLE();
        CAN1_RX_GPIO_CLK_ENABLE();
        CAN1_TX_GPIO_CLK_ENABLE();
        CAN1_EN_GPIO_CLK_ENABLE();
        CAN1_STB_GPIO_CLK_ENABLE();
        CAN1_ERR_GPIO_CLK_ENABLE();

        /* PA11 PA12 AF9 FDCAN1 */
        GPIO_InitStruct.Pin       = CAN1_RX_GPIO_PIN | CAN1_TX_GPIO_PIN;
        GPIO_InitStruct.Mode      = GPIO_MODE_AF_PP;
        GPIO_InitStruct.Pull      = GPIO_PULLUP;
        GPIO_InitStruct.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
        GPIO_InitStruct.Alternate = GPIO_AF9_FDCAN1;
        HAL_GPIO_Init(CAN1_RX_GPIO_PORT, &GPIO_InitStruct);

        /* EN STB 推挽输出 */
        GPIO_InitStruct.Pin   = CAN1_EN_GPIO_PIN | CAN1_STB_GPIO_PIN;
        GPIO_InitStruct.Mode  = GPIO_MODE_OUTPUT_PP;
        GPIO_InitStruct.Pull  = GPIO_PULLUP;
        GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
        HAL_GPIO_Init(CAN1_EN_GPIO_PORT, &GPIO_InitStruct);

        /* 上电默认开启收发器 */
        HAL_GPIO_WritePin(CAN1_EN_GPIO_PORT, CAN1_EN_GPIO_PIN, GPIO_PIN_SET);
        HAL_GPIO_WritePin(CAN1_STB_GPIO_PORT, CAN1_STB_GPIO_PIN, GPIO_PIN_SET);

        /* ERR输入引脚 */
        GPIO_InitStruct.Pin   = CAN1_ERR_GPIO_PIN;
        GPIO_InitStruct.Mode  = GPIO_MODE_INPUT;
        GPIO_InitStruct.Pull  = GPIO_NOPULL;
        GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
        HAL_GPIO_Init(CAN1_ERR_GPIO_PORT, &GPIO_InitStruct);

        /* 接收中断 */
        HAL_NVIC_SetPriority(FDCAN1_IT0_IRQn, 1, 2);
        HAL_NVIC_EnableIRQ(FDCAN1_IT0_IRQn);
    }
    else if (fdcanHandle->Instance == FDCAN2)
    {
        __HAL_RCC_FDCAN_CLK_ENABLE();
        CAN2_RX_GPIO_CLK_ENABLE();
        CAN2_TX_GPIO_CLK_ENABLE();

        /* PB12 PB13 AF9 FDCAN2 */
        GPIO_InitStruct.Pin       = CAN2_RX_GPIO_PIN | CAN2_TX_GPIO_PIN;
        GPIO_InitStruct.Mode      = GPIO_MODE_AF_PP;
        GPIO_InitStruct.Pull      = GPIO_PULLUP;
        GPIO_InitStruct.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
        GPIO_InitStruct.Alternate = GPIO_AF9_FDCAN2;
        HAL_GPIO_Init(CAN2_RX_GPIO_PORT, &GPIO_InitStruct);

        /* 接收中断 */
        HAL_NVIC_SetPriority(FDCAN2_IT0_IRQn, 1, 1);
        HAL_NVIC_EnableIRQ(FDCAN2_IT0_IRQn);
    }
}

/* ===================== 中断服务函数 ===================== */
void FDCAN1_IT0_IRQHandler(void)
{
    HAL_FDCAN_IRQHandler(&hfdcan1);
}

void FDCAN2_IT0_IRQHandler(void)
{
    HAL_FDCAN_IRQHandler(&hfdcan2);
}

/* ===================== RX FIFO0接收中断回调 ===================== */
void HAL_FDCAN_RxFifo0Callback(FDCAN_HandleTypeDef *hfdcan, uint32_t RxFifo0ITs)
{
    if (!(RxFifo0ITs & FDCAN_IT_RX_FIFO0_NEW_MESSAGE)) return;

    FDCAN_RxHeaderTypeDef rx_header;
    uint8_t rx_data[64];

    /* 一次中断可能积压多帧, 排空FIFO避免丢帧 */
    while (HAL_FDCAN_GetRxFifoFillLevel(hfdcan, FDCAN_RX_FIFO0) > 0)
    {
        if (HAL_FDCAN_GetRxMessage(hfdcan, FDCAN_RX_FIFO0, &rx_header, rx_data) != HAL_OK) break;

        uint8_t len = dlc_to_length(rx_header.DataLength);
        if (len == 0) continue;

        if (hfdcan->Instance == FDCAN1)
        {
            /* CAN1: 按上行节点ID筛选, 赋值到对应节点联合体的fields */
            switch (rx_header.Identifier)
            {
                case PM_Node_ID:
                    node_data_fill(&g_pm_rx_data, rx_data, len, sizeof(g_pm_rx_data.buffer));
                    break;
                case ESP_Node_ID:
                    node_data_fill(&g_esp_rx_data, rx_data, len, sizeof(g_esp_rx_data.buffer));
                    break;
                case RK3588_Node_ID:
                    node_data_fill(&g_rk_rx_data, rx_data, len, sizeof(g_rk_rx_data.buffer));
                    break;
                case PLM_node_ID:
                    node_data_fill(&g_plm_rx_data, rx_data, len, sizeof(g_plm_rx_data.buffer));
                    break;
                case RLM_node_ID:
                    node_data_fill(&g_rlm_rx_data, rx_data, len, sizeof(g_rlm_rx_data.buffer));
                    break;
                case AMOLED_Node_ID:
                    node_data_fill(&g_amoled_rx_data, rx_data, len, sizeof(g_amoled_rx_data.buffer));
                    break;
                default:
                    break;
            }
            /* 刷新节点在线监控(本机ID除外) */
            if (rx_header.Identifier >= PM_Node_ID &&
                rx_header.Identifier <= AMOLED_Node_ID &&
                rx_header.Identifier != MFCM_CAN1_Node_ID)
            {
                can1_monitor[rx_header.Identifier].last_rx_tick = HAL_GetTick();
                can1_monitor[rx_header.Identifier].online = 1;
            }
        }
        else if (hfdcan->Instance == FDCAN2)
        {
            /* CAN2: 只接收JSM遥杆节点 0x01, 其它ID丢弃 */
            if (rx_header.Identifier == JSM_Node_ID)
            {
                node_data_fill(&g_jsm_rx_data, rx_data, len, sizeof(g_jsm_rx_data.buffer));
                can2_jsm_monitor.last_rx_tick = HAL_GetTick();
                can2_jsm_monitor.online = 1;
            }
        }
    }
}

/* ===================== 基础发送 ===================== */

/* FDCAN1 基础发送(FD帧, 最大64字节, DLC自动取FD档位) */
uint8_t FDCAN1_Send_Msg(uint32_t id, uint8_t *msg, uint8_t length)
{
    if (length > 64) return 1;

    FDCAN_TxHeaderTypeDef tx_header =
    {
        .Identifier          = id,
        .IdType              = FDCAN_STANDARD_ID,
        .TxFrameType         = FDCAN_DATA_FRAME,
        .DataLength          = length_to_dlc(length),
        .ErrorStateIndicator = FDCAN_ESI_ACTIVE,
        .BitRateSwitch       = FDCAN_BRS_ON,    /* 数据段2M */
        .FDFormat            = FDCAN_FD_CAN,    /* FDCAN模式 */
        .TxEventFifoControl  = FDCAN_NO_TX_EVENTS,
        .MessageMarker       = 0
    };

    if (HAL_FDCAN_AddMessageToTxFifoQ(&hfdcan1, &tx_header, msg) != HAL_OK)
    {
        return 2;
    }
    return 0;
}

/* FDCAN2 基础发送(FD帧, 最大64字节) */
uint8_t FDCAN2_Send_Msg(uint32_t id, uint8_t *msg, uint8_t length)
{
    if (length > 64) return 1;

    FDCAN_TxHeaderTypeDef tx_header =
    {
        .Identifier          = id,
        .IdType              = FDCAN_STANDARD_ID,
        .TxFrameType         = FDCAN_DATA_FRAME,
        .DataLength          = length_to_dlc(length),
        .ErrorStateIndicator = FDCAN_ESI_ACTIVE,
        .BitRateSwitch       = FDCAN_BRS_ON,
        .FDFormat            = FDCAN_FD_CAN,
        .TxEventFifoControl  = FDCAN_NO_TX_EVENTS,
        .MessageMarker       = 0
    };

    if (HAL_FDCAN_AddMessageToTxFifoQ(&hfdcan2, &tx_header, msg) != HAL_OK)
    {
        return 2;
    }
    return 0;
}

/* CAN1下行联合体整包发送, ID = MFCM_CAN1_Node_ID(0x02) */
uint8_t CAN1_Send_Union(void)
{
    return FDCAN1_Send_Msg(MFCM_CAN1_Node_ID, g_can1_tx_data.buffer,
                           sizeof(g_can1_tx_data.buffer));
}

/* CAN2下行联合体整包发送, ID = MFCM_CAN2_Node_ID(0x02) */
uint8_t CAN2_Send_Union(void)
{
    return FDCAN2_Send_Msg(MFCM_CAN2_Node_ID, g_can2_tx_data.buffer,
                           sizeof(g_can2_tx_data.buffer));
}

/* ===================== CAN2数据整合 ===================== */

/* 将CAN2上行的JSM数据整合到FDCAN1下行联合体, 随CAN1_Send_Task一起下发
 * accel/gyro/mag/barometric/altitude/media_volume/OnOff_Sta等字段
 * 由MFCM本地传感器与按键逻辑填充, 此处不覆盖 */
void CAN2_Data_Integrate(void)
{
    /* g_jsm_rx_data/g_amoled_rx_data由接收中断更新, 关中断拷贝避免撕裂数据 */
    FDCAN_IRQ_ENTER();

    //JSM透传
    g_can1_tx_data.fields.joystic_x = g_jsm_rx_data.fields.joystic_x;
    g_can1_tx_data.fields.joystic_y = g_jsm_rx_data.fields.joystic_y;
    g_can1_tx_data.fields.JSM_ERROR_CODE =g_jsm_rx_data.fields.joy_lock_flag;

    //本地数据在各个模块内部透传

    //AMOLED数据透传
    g_can1_tx_data.fields.media_volume =g_amoled_rx_data.fields.media_volume;

    FDCAN_IRQ_EXIT();
}

/* ===================== 时间片轮询任务函数 =====================
 * 接收已由中断回调完成, 时间片中只需调度以下两个发送任务 */

/* CAN1发送任务: 整合CAN2数据后整包下发系统总线 */
void CAN1_Send_Task(void)
{
    CAN2_Data_Integrate();
    CAN1_Send_Union();
}

/* CAN2发送任务: 向JSM下发灯光/按键控制联合体 */
void CAN2_Send_Task(void)
{
    g_can2_tx_data.fields.OneKey_cmd = mul_key_state.OnOff_Sta;
    g_can2_tx_data.fields.Custom_Button_coloreCmd = LED_COLOR_BLUE;
    g_can2_tx_data.fields.Custom_Button_bright_Cmd=100;
    g_can2_tx_data.fields.Horn_Button_colore_Cmd=LED_COLOR_BLUE;
    g_can2_tx_data.fields.Horn_Buttonbright_cmd =200;
    g_can2_tx_data.fields.SpeedUp_Keycolore_cmd =LED_COLOR_BLUE;
    g_can2_tx_data.fields.SpeedUp_Keybright_cmd =100;
    g_can2_tx_data.fields.SpeedDown_Keycolore_cmd =LED_COLOR_BLUE;
    g_can2_tx_data.fields.SpeedDown_Keybright_cmd =100;
    g_can2_tx_data.fields.ambien_lightcolore =LED_COLOR_BLUE;
    g_can2_tx_data.fields.ambien_lightbright =255;
    g_can2_tx_data.fields.ambien_lightmode =1;
    CAN2_Send_Union();
}

/* CAN1下行数据全部清零并立即下发一帧, 供关机状态调用
 * 注意: 调用后应停止调度CAN1_Send_Task, 否则CAN2_Data_Integrate会重新填入JSM数据 */
void CAN1_Downlink_Clear(void)
{
    memset(&g_can1_tx_data, 0, sizeof(g_can1_tx_data));
    CAN1_Send_Union();
}

/* ===================== 节点在线监控任务 ===================== */

/* CAN1节点在线查询: 1=在线 0=离线(含从未收到该节点报文) */
uint8_t CAN1_Node_IsOnline(uint8_t node_id)
{
    if (node_id > AMOLED_Node_ID) return 0;
    return can1_monitor[node_id].online;
}

/* CAN2 JSM节点在线查询 */
uint8_t CAN2_JSM_IsOnline(void)
{
    return can2_jsm_monitor.online;
}

/* 节点在线巡检任务: 主循环每100ms调用一次
 * 只监测与其它节点的通讯状态: 超时判掉线 -> 置离线标志并清零该节点数据
 * (只在掉线瞬间执行一次; 节点恢复发帧后由接收回调自动重新置在线) */
void CAN_NodeMonitor_Task(void)
{
    uint32_t now = HAL_GetTick();
    uint8_t i;

    for (i = PM_Node_ID; i <= AMOLED_Node_ID; i++)
    {
        if (i == MFCM_CAN1_Node_ID) continue;   /* 跳过本机ID */
        if (can1_monitor[i].online &&
            (now - can1_monitor[i].last_rx_tick > CAN_NODE_OFFLINE_TIMEOUT_MS))
        {
            can1_monitor[i].online = 0;
            /* 掉线清零对应节点数据, 关中断防止与接收回调竞争 */
            FDCAN_IRQ_ENTER();
            switch (i)
            {
                case PM_Node_ID:     memset(&g_pm_rx_data, 0, sizeof(g_pm_rx_data)); break;
                case ESP_Node_ID:    memset(&g_esp_rx_data, 0, sizeof(g_esp_rx_data)); break;
                case RK3588_Node_ID: memset(&g_rk_rx_data, 0, sizeof(g_rk_rx_data)); break;
                case PLM_node_ID:    memset(&g_plm_rx_data, 0, sizeof(g_plm_rx_data)); break;
                case RLM_node_ID:    memset(&g_rlm_rx_data, 0, sizeof(g_rlm_rx_data)); break;
                case AMOLED_Node_ID: memset(&g_amoled_rx_data, 0, sizeof(g_amoled_rx_data)); break;
                default: break;
            }
            FDCAN_IRQ_EXIT();
        }
    }

    /* CAN2 JSM掉线: 摇杆数据清零(摇杆回中、按键释放) */
    if (can2_jsm_monitor.online &&
        (now - can2_jsm_monitor.last_rx_tick > CAN_NODE_OFFLINE_TIMEOUT_MS))
    {
        can2_jsm_monitor.online = 0;
        FDCAN_IRQ_ENTER();
        memset(&g_jsm_rx_data, 0, sizeof(g_jsm_rx_data));
        FDCAN_IRQ_EXIT();
    }
}
/* ===================== 通用工具函数 ===================== */

/* 浮点数转int16_t: 四舍五入 + 限幅, 避免直接强转的超范围未定义行为
 * 注意: 直接(int16_t)f是向零截断且不防溢出, 传感器数据建议用本函数 */
int16_t Float_To_I16(float f)
{
    if (f != f) return 0;                       /* NaN保护 */
    if (f >= (float)INT16_MAX) return INT16_MAX;
    if (f <= (float)INT16_MIN) return INT16_MIN;
    return (int16_t)lroundf(f);                 /* 四舍五入到最近整数 */
}

/* 浮点数×10后转int16_t(0.1单位量化), 四舍五入 + 限幅
 * 例: 加速度1.23g -> 12, 陀螺仪-45.67°/s -> -457 */
int16_t Float_To_I16_X10(float f)
{
    return Float_To_I16(f * 10.0f);
}