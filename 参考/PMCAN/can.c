/*
 * @Description  : 
 * @Version      : V1.0.0
 * @Author       : lisir lisir@rehand.com
 * @Date         : 2025-10-10 16:38:25
 * @LastEditors  : lisir lisir@rehand.com
 * @LastEditTime : 2025-10-10 16:38:25
 * @FilePath     : can.c
 * Copyright 2025 Marvin, All Rights Reserved. 
 * 2025-10-10 16:38:25
 */


#include "./BSP/CAN/can.h"
#include <string.h>
//#include "./BSP/LED/led.h"
#include "./SYSTEM/delay/delay.h"
#include "./SYSTEM/usart/usart.h"
#include "./BSP/MOTER_DRIVE/moterdriver.h"
#include "./BSP/Common_Algorithm/common.h"

ESP_Trans_Data esp_data;
/* ===================== 时钟与位时序说明 =====================*/

#define CAN1_NOMINAL_PRESCALER        4U    /* 500K: 84Tq/bit, TSEG1=69, TSEG2=14 */
#define CAN1_NOMINAL_SJW              8U
#define CAN1_NOMINAL_TSEG1            69U
#define CAN1_NOMINAL_TSEG2            14U

#define CAN1_DATA_PRESCALER           2U    /* 2M: 42Tq/bit, DTSEG1=32, DTSEG2=9 */
#define CAN1_DATA_SJW                 8U
#define CAN1_DATA_TSEG1               32U
#define CAN1_DATA_TSEG2               9U
/* ===================== DLC转换表 ===================== */
static const uint8_t dlc_to_bytes[] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64
};

/* FDCAN句柄 */
FDCAN_HandleTypeDef hfdcan1;


/* ===================== 全局数据联合体 ===================== */
/* FDCAN1 下行数据(MFCM->系统总线, ID=0x02), 内含CAN2整合数据 */
PM_node_Data g_can1_tx_data = {0};


/* FDCAN1 上行各节点数据, 按节点ID筛选赋值 */
MFCM_CAN1_node_Data     g_mfcf_rx_data;     /* CAN1上行, ID=0x02 */
ESP_node_Data           g_esp_rx_data;    /* CAN1上行, ID=0x03 */
RK3576_node_Data        g_rk_rx_data;     /* CAN1上行, ID=0x04 */
PLM_node_Data           g_plm_rx_data;    /* CAN1上行, ID=0x05 */
RLM_node_Data           g_rlm_rx_data;    /* CAN1上行, ID=0x06 */
AMOLED_node_Data        g_amoled_rx_data; /* CAN1上行, ID=0x07 */

/* ===================== 节点在线监控 ===================== */
/* 掉线判定阈值: 一般取节点发送周期的3~5倍(如节点100ms一帧, 阈值设300~500ms) */
#define CAN_NODE_OFFLINE_TIMEOUT_MS   1000

typedef struct {
    uint32_t last_rx_tick;   /* 最近一次收到该节点报文的系统tick */
    uint8_t  online;         /* 1=在线 0=离线(含从未收到) */
} CAN_NodeMonitor_t;

static CAN_NodeMonitor_t can1_monitor[8] = {0};  /* CAN1按节点ID索引(0x02~0x07) */




/* ===================== 内部工具函数 ===================== */

/* 字节长度 -> DLC寄存器编码(高16位格式)
 * FDCAN的DLC字段只有4bit: 0~8字节与编码一一对应, 9~15分别代表12/16/20/24/32/48/64字节
 * 不能直接把字节数写入, 否则超过8字节时编码溢出4bit被截断(如16<<16 -> DLC=0) */
static uint32_t length_to_dlc(uint8_t length)
{
    uint8_t code;

    if (length <= 8U)       code = length;
    else if (length <= 12U) code = 9U;
    else if (length <= 16U) code = 10U;
    else if (length <= 20U) code = 11U;
    else if (length <= 24U) code = 12U;
    else if (length <= 32U) code = 13U;
    else if (length <= 48U) code = 14U;
    else                    code = 15U;

    return ((uint32_t)code) << 16;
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

    /* 仲裁段500K @168M内核时钟 */
    hfdcan1.Init.NominalPrescaler     = CAN1_NOMINAL_PRESCALER;
    hfdcan1.Init.NominalSyncJumpWidth = CAN1_NOMINAL_SJW;
    hfdcan1.Init.NominalTimeSeg1      = CAN1_NOMINAL_TSEG1;
    hfdcan1.Init.NominalTimeSeg2      = CAN1_NOMINAL_TSEG2;

    /* 数据段2M @168M内核时钟 */
    hfdcan1.Init.DataPrescaler        = CAN1_DATA_PRESCALER;
    hfdcan1.Init.DataSyncJumpWidth    = CAN1_DATA_SJW;
    hfdcan1.Init.DataTimeSeg1         = CAN1_DATA_TSEG1;
    hfdcan1.Init.DataTimeSeg2         = CAN1_DATA_TSEG2;

    /* 消息RAM:  */

    hfdcan1.Init.StdFiltersNbr        = 1;
    hfdcan1.Init.ExtFiltersNbr        = 0;
    hfdcan1.Init.TxFifoQueueMode      = FDCAN_TX_FIFO_OPERATION;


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
    CAN1_NONESTB();
    return 0;
}



/* ===================== Msp底层初始化 ===================== */
void HAL_FDCAN_MspInit(FDCAN_HandleTypeDef *fdcanHandle)
{
    GPIO_InitTypeDef GPIO_InitStruct = {0};
    RCC_PeriphCLKInitTypeDef PeriphClkInit = {0};

    /* FDCAN内核时钟选择PLL (PCK1输出, 为168M) */
    PeriphClkInit.PeriphClockSelection = RCC_PERIPHCLK_FDCAN;
    PeriphClkInit.FdcanClockSelection  = RCC_FDCANCLKSOURCE_PCLK1;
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
        HAL_GPIO_Init(CAN1_EN_PORT, &GPIO_InitStruct);

        /* 上电默认开启收发器 */
        HAL_GPIO_WritePin(CAN1_EN_PORT, CAN1_EN_GPIO_PIN, GPIO_PIN_SET);
        HAL_GPIO_WritePin(CAN1_STB_PORT, CAN1_STB_GPIO_PIN, GPIO_PIN_SET);

        /* ERR输入引脚 */
        GPIO_InitStruct.Pin   = CAN1_ERR_GPIO_PIN;
        GPIO_InitStruct.Mode  = GPIO_MODE_INPUT;
        GPIO_InitStruct.Pull  = GPIO_NOPULL;
        GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
        HAL_GPIO_Init(CAN1_ERR_PORT, &GPIO_InitStruct);

        /* 接收中断 */
        HAL_NVIC_SetPriority(FDCAN1_IT0_IRQn, 1, 2);
        HAL_NVIC_EnableIRQ(FDCAN1_IT0_IRQn);
    }
}

/* ===================== 中断服务函数 ===================== */
void FDCAN1_IT0_IRQHandler(void)
{
    HAL_FDCAN_IRQHandler(&hfdcan1);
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
                case MFCM_CAN1_Node_ID:
                    node_data_fill(&g_mfcf_rx_data, rx_data, len, sizeof(g_mfcf_rx_data.buffer));
                    break;
                case ESP_Node_ID:
                    node_data_fill(&g_esp_rx_data, rx_data, len, sizeof(g_esp_rx_data.buffer));
                    esp_data_trans();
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
                rx_header.Identifier != PM_Node_ID)
            {
                can1_monitor[rx_header.Identifier].last_rx_tick = HAL_GetTick();
                can1_monitor[rx_header.Identifier].online = 1;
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



/* CAN1下行联合体整包发送, ID = PM_Node_ID(0x02) */
uint8_t CAN1_Send_Union(void)
{
    return FDCAN1_Send_Msg(PM_Node_ID, g_can1_tx_data.buffer,
                           sizeof(g_can1_tx_data.buffer));
}





/* ===================== 时间片轮询任务函数 =====================
 * 接收已由中断回调完成, 时间片中只需调度以下两个发送任务 */

/* CAN1发送任务: 整合CAN2数据后整包下发系统总线 */
void CAN1_Send_Task(void)
{
    CAN1_Send_Union();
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


/* 节点在线巡检任务: 主循环每100ms调用一次
 * 只监测与其它节点的通讯状态: 超时判掉线 -> 置离线标志并清零该节点数据
 * (只在掉线瞬间执行一次; 节点恢复发帧后由接收回调自动重新置在线) */
void CAN1_NodeMonitor_Task(void)
{
    uint32_t now = HAL_GetTick();
    uint8_t i;

    for (i = PM_Node_ID; i <= AMOLED_Node_ID; i++)
    {
         if (i == PM_Node_ID) continue;   /* 跳过本机ID */
        if (can1_monitor[i].online &&
            (now - can1_monitor[i].last_rx_tick > CAN_NODE_OFFLINE_TIMEOUT_MS))
        {
            can1_monitor[i].online = 0;
            /* 掉线清零对应节点数据, 关中断防止与接收回调竞争 */
            FDCAN_IRQ_ENTER();
            switch (i)
            {
                case MFCM_CAN1_Node_ID:     memset(&g_mfcf_rx_data, 0, sizeof(g_mfcf_rx_data)); break;
                case ESP_Node_ID:    
                    memset(&g_esp_rx_data, 0, sizeof(g_esp_rx_data));
                    esp_data_trans();
                    break;
                case RK3588_Node_ID: memset(&g_rk_rx_data, 0, sizeof(g_rk_rx_data)); break;
                case PLM_node_ID:    memset(&g_plm_rx_data, 0, sizeof(g_plm_rx_data)); break;
                case RLM_node_ID:    memset(&g_rlm_rx_data, 0, sizeof(g_rlm_rx_data)); break;
                case AMOLED_Node_ID: memset(&g_amoled_rx_data, 0, sizeof(g_amoled_rx_data)); break;
                default: break;
            }
            FDCAN_IRQ_EXIT();
        }
    }

}
//ESP数据转换
void esp_data_trans(void)
{
    
	/* 单位转换为 rad/s*/
    float  omega_z_rad =g_esp_rx_data.fields.gyr_z/100.0f * 0.017453f; // 将角速度从度转换为弧度
    /*角速度应用卡尔曼滤波*/
    esp_data.omega_z = kalman_update(&omega_z_filter, omega_z_rad);
    /*轴向加速度*/
	esp_data.z_g = g_esp_rx_data.fields.acc_z/100.0f;
    /*三轴转向角*/
	esp_data.roll_angle = g_esp_rx_data.fields.roll/100.0f;
	esp_data.pitch_angle = g_esp_rx_data.fields.pitch/100.0f;
    esp_data.yaw_angle = g_esp_rx_data.fields.yaw/100.0f;  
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