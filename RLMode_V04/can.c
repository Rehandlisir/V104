/**
 * @file    can.c
 * @brief   STM32G474 双路 FDCAN 驱动 + 无参任务集成
 *
 * 硬件接口:
 *   CAN1 (系统 FDCAN, CAN FD 500K/2M): PA12=TX, PA11=RX (AF9_FDCAN1),
 *        PA9=EN, PA8=ERR, PA10=STB
 *   CAN2 (Agilex 机械臂, 经典 CAN 1Mbps): PB6=TX, PB5=RX (AF9_FDCAN2),
 *        PD6=EN, PD5=ERR, PD7=STB
 *
 * 架构:
 *   - 时钟使能/GPIO/EN·STB/NVIC 全部在 HAL_FDCAN_MspInit() 回调中完成;
 *     EN/STB 仅在此拉高一次, 运行期不再操作 (用户要求)。
 *   - FDCAN 内核时钟源 (PCLK1) 在 HAL_FDCAN_MspInit() 中配置。
 *   - 两路共用 HAL_FDCAN_RxFifo0Callback(), 按 Instance 分发, 接收与解析
 *     全部在 ISR 内完成:
 *       FDCAN1 -> 按节点表分发 memcpy 到各节点联合体实例;
 *                 MFCM 节点提供已清偏移的 joystic_x / joystic_y;
 *       FDCAN2 -> 校验 DLC=8 后直接调用 AgilexArm_RxParse() 更新机械臂状态。
 *   - 主循环只保留周期发送/巡检任务 (CAN1 控制帧 + 节点在线巡检),
 *     不再有接收任务。
 *
 * 位时序 (写死, 前提: FDCAN 内核时钟 = PCLK1 = 168MHz):
 *   位时间 Tq 数 = PCLK1 / 波特率, 采样点 = (1 + TSEG1) / Tq总数
 *   CAN1 仲裁 500K: 168M/500k=336Tq -> Prescaler=4, 84Tq/bit, 采样点 83.3%
 *   CAN1 数据  2M:  168M/2M=84Tq    -> Prescaler=2, 42Tq/bit, 采样点 78.6%
 *   CAN2     1M:   168M/1M=168Tq  -> Prescaler=14, 12Tq/bit, 采样点 75.0%
 *   注意: PCLK1 != 168MHz 时需按新时钟重算。
 */
#include "./BSP/Can_Driver/can.h"
#include "agilex_arm.h"
#include <string.h>

/* ==================== 硬件引脚 ==================== */

/* CAN2 (Agilex 机械臂专用) */
#define ARM_CAN2_TX_PORT        GPIOB
#define ARM_CAN2_TX_PIN         GPIO_PIN_6
#define ARM_CAN2_RX_PORT        GPIOB
#define ARM_CAN2_RX_PIN         GPIO_PIN_5
#define ARM_CAN2_GPIO_AF        GPIO_AF9_FDCAN2
#define ARM_CAN2_TRX_PORT       GPIOD
#define ARM_CAN2_EN_PIN         GPIO_PIN_6
#define ARM_CAN2_ERR_PIN        GPIO_PIN_5
#define ARM_CAN2_STB_PIN        GPIO_PIN_7

/* CAN1 (系统 FDCAN) */
#define CAN1_TX_PORT            GPIOA
#define CAN1_TX_PIN             GPIO_PIN_12
#define CAN1_RX_PORT            GPIOA
#define CAN1_RX_PIN             GPIO_PIN_11
#define CAN1_GPIO_AF            GPIO_AF9_FDCAN1
#define CAN1_TRX_PORT           GPIOA
#define CAN1_EN_PIN             GPIO_PIN_9
#define CAN1_ERR_PIN            GPIO_PIN_8
#define CAN1_STB_PIN            GPIO_PIN_10

/* 收发器极性 (两路同型号, 默认按带 EN / /STB / /ERR 的 TJA1043 类):
 *   EN=1 且 STB=1 -> 正常工作; ERR=0 -> 报错 (输入上拉)
 * 极性不同只改这 5 个电平宏。 */
#define FDCAN_EN_NORMAL_LEVEL      GPIO_PIN_SET
#define FDCAN_STB_NORMAL_LEVEL     GPIO_PIN_SET
#define FDCAN_ERR_ASSERTED_LEVEL   GPIO_PIN_RESET

/* ==================== 位时序 (按 PCLK1 = 168MHz 写死) ==================== */
#define ARM_CAN2_NOMINAL_PRESCALER    14U   /* 1Mbps: 12Tq/bit, TSEG1=8, TSEG2=3 */
#define ARM_CAN2_NOMINAL_SJW          1U
#define ARM_CAN2_NOMINAL_TSEG1        8U
#define ARM_CAN2_NOMINAL_TSEG2        3U

#define CAN1_NOMINAL_PRESCALER        4U    /* 500K: 84Tq/bit, TSEG1=69, TSEG2=14 */
#define CAN1_NOMINAL_SJW              8U
#define CAN1_NOMINAL_TSEG1            69U
#define CAN1_NOMINAL_TSEG2            14U

#define CAN1_DATA_PRESCALER           2U    /* 2M: 42Tq/bit, DTSEG1=32, DTSEG2=9 */
#define CAN1_DATA_SJW                 8U
#define CAN1_DATA_TSEG1               32U
#define CAN1_DATA_TSEG2               9U

/* ==================== 过滤器 ====================
 * 新版 HAL (fdcan V2): 消息 RAM 布局由驱动编译期固定 (无需也不允许用户
 * 划分), 仅需 Init.StdFiltersNbr <= 28。RxFIFO0 深度固定 3 元素 (不可调),
 * 依赖 ISR 内即时取帧: 两路均在中断里取空 FIFO, 不会堆积溢出。
 *
 * CAN2 只放行机械臂上行反馈 ID (AgilexArm_RxParse 可解析的范围):
 *   0x251~0x266 关节高/低速反馈, 0x2A1~0x2A8 状态/位姿/关节角,
 *   0x470~0x47F 参数查询应答, 0x481~0x486 关节末端 V/acc 周期反馈。 */
#define ARM_FB_ID_JOINT_MIN           0x251U
#define ARM_FB_ID_JOINT_MAX           0x266U
#define ARM_FB_ID_STATUS_MIN          0x2A1U
#define ARM_FB_ID_STATUS_MAX          0x2A8U
#define ARM_FB_ID_PARAM_MIN           0x470U
#define ARM_FB_ID_PARAM_MAX           0x47FU
#define ARM_FB_ID_ENDVACC_MIN         0x481U
#define ARM_FB_ID_ENDVACC_MAX         0x486U
#define ARM_CAN2_FILTER_NBR           4U

/* ==================== 内部状态 ==================== */

static FDCAN_HandleTypeDef s_hfdcan1;    /* CAN1: 系统 FD */
static FDCAN_HandleTypeDef s_hfdcan2;    /* CAN2: Agilex 机械臂经典 CAN 1Mbps */

/* CAN1 节点数据实例: 类型定义在 can.h, 新增节点在此定义新实例 */
PM_node_Data            g_pm_rx_data;      /* CAN11上行, ID=0x01 */
MFCM_CAN1_node_Data     g_mfcm_rx_data;   /* CAN11上行, ID=0x02 */
ESP_node_Data           g_esp_rx_data;    /* CAN11上行, ID=0x03 */
RK3576_node_Data        g_rk_rx_data;     /* CAN11上行, ID=0x04 */
PLM_node_Data           g_plm_rx_data;    /* CAN11上行, ID=0x05 */
AMOLED_node_Data        g_amoled_rx_data; /* CAN11上行, ID=0x07 */

RLM_node_Data g_can1_tx;                               /* 周期发送的控制帧 */

/* CAN1 上行节点 ID 列表: 仅用于硬件过滤器配置 (顺序 = can.h 节点下标枚举) */
static const uint16_t s_can1_filter_ids[CAN1_NODE_NBR] = {
    PM_Node_ID,             /* CAN1_NODE_PM */
    MFCM_CAN1_Node_ID,      /* CAN1_NODE_MFCM */
    ESP_Node_ID,            /* CAN1_NODE_ESP */
    RK3588_Node_ID,         /* CAN1_NODE_RK3576 */
    PLM_node_ID,            /* CAN1_NODE_PLM */
    AMOLED_Node_ID          /* CAN1_NODE_AMOLED */
};

/* CAN1 节点在线监控: ISR 收帧刷新 last_rx_tick 并置 online;
 * CAN1_NodeMonitor_Task 超时巡检, 掉线瞬间置 offline 并清零该节点数据 */
typedef struct {
    uint32_t last_rx_tick;  /* 最近一次收帧时刻 */
    uint8_t  online;        /* 1=在线, 0=离线 (含从未收到) */
} Can1_Monitor_t;

static Can1_Monitor_t s_can1_monitor[CAN1_NODE_NBR];

/**
 * @brief  节点报文 ID 转接收下标
 * @return 有效下标 (Can1_NodeIdx_t); ID 不在节点列表内返回 CAN1_NODE_NBR
 */
uint8_t CAN1_NodeIndexOf(uint16_t id)
{
    switch (id) {
    case PM_Node_ID:        return CAN1_NODE_PM;
    case MFCM_CAN1_Node_ID: return CAN1_NODE_MFCM;
    case ESP_Node_ID:       return CAN1_NODE_ESP;
    case RK3588_Node_ID:    return CAN1_NODE_RK3576;
    case PLM_node_ID:       return CAN1_NODE_PLM;
    case AMOLED_Node_ID:    return CAN1_NODE_AMOLED;
    default:                return CAN1_NODE_NBR;
    }
}

/* ==================== DLC <-> 字节数 (两路公共) ==================== */

/* 字节数转 HAL DataLength 编码 (9~11 向上取整到 12, FD 固定档位) */
static uint32_t length_to_dlc(uint8_t length)
{
    if (length <= 8U)  return (uint32_t)length << 16;
    if (length <= 12U) return FDCAN_DLC_BYTES_12;
    if (length <= 16U) return FDCAN_DLC_BYTES_16;
    if (length <= 20U) return FDCAN_DLC_BYTES_20;
    if (length <= 24U) return FDCAN_DLC_BYTES_24;
    if (length <= 32U) return FDCAN_DLC_BYTES_32;
    if (length <= 48U) return FDCAN_DLC_BYTES_48;
    return FDCAN_DLC_BYTES_64;
}

/* HAL DataLength 编码转字节数 (0~64); ISR 解析帧头时使用 */
uint8_t FDCAN_DlcToBytes(uint32_t hal_data_length)
{
    static const uint8_t table[16] = {
        0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 12U, 16U, 20U, 24U, 32U, 48U, 64U
    };
    return table[(hal_data_length >> 16) & 0x0FU];
}

/* ==================== HAL MspInit 回调 (时钟使能/GPIO/EN·STB/NVIC) ==================== */

/**
 * @brief  HAL 底层初始化回调 (HAL_FDCAN_Init 内部调用, 每实例一次)
 * @note   时钟使能与 GPIO 配置按官方模式放在此回调; EN/STB 在此拉高一次,
 *         运行期不再操作; FDCAN 时钟源已在工程其他位置配置, 此处不重复。
 */
void HAL_FDCAN_MspInit(FDCAN_HandleTypeDef *hfdcan)
{
    GPIO_InitTypeDef gpio = {0};
    __HAL_RCC_FDCAN_CLK_ENABLE();
    RCC_PeriphCLKInitTypeDef PeriphClkInit = {0};
    // 统一配置FDCAN时钟源为PCLK1（FDCAN1/FDCAN2共享时钟配置）
    PeriphClkInit.PeriphClockSelection = RCC_PERIPHCLK_FDCAN;
    PeriphClkInit.FdcanClockSelection = RCC_FDCANCLKSOURCE_PCLK1;
    if (HAL_RCCEx_PeriphCLKConfig(&PeriphClkInit) != HAL_OK) {
            return;
    }
    if (hfdcan->Instance == FDCAN1) {
        __HAL_RCC_GPIOA_CLK_ENABLE();

        /* PA12 TX / PA11 RX, 复用 AF9 */
        gpio.Pin       = CAN1_TX_PIN | CAN1_RX_PIN;
        gpio.Mode      = GPIO_MODE_AF_PP;
        gpio.Pull      = GPIO_NOPULL;
        gpio.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
        gpio.Alternate = CAN1_GPIO_AF;
        HAL_GPIO_Init(CAN1_TX_PORT, &gpio);

        /* PA9 EN / PA10 STB 推挽输出, 拉高一次进入正常工作模式 */
        gpio.Pin   = CAN1_EN_PIN | CAN1_STB_PIN;
        gpio.Mode  = GPIO_MODE_OUTPUT_PP;
        gpio.Pull  = GPIO_NOPULL;
        gpio.Speed = GPIO_SPEED_FREQ_LOW;
        HAL_GPIO_Init(CAN1_TRX_PORT, &gpio);
        HAL_GPIO_WritePin(CAN1_TRX_PORT, CAN1_EN_PIN | CAN1_STB_PIN,
                          FDCAN_EN_NORMAL_LEVEL);

        /* PA8 ERR 上拉输入 (收发器错误状态) */
        gpio.Pin  = CAN1_ERR_PIN;
        gpio.Mode = GPIO_MODE_INPUT;
        gpio.Pull = GPIO_PULLUP;
        HAL_GPIO_Init(CAN1_TRX_PORT, &gpio);

        /* CAN1 优先级高于 CAN2: 系统节点帧优先分发, 机械臂解析随后执行 */
        HAL_NVIC_SetPriority(FDCAN1_IT0_IRQn, 1U, 1U);
        HAL_NVIC_EnableIRQ(FDCAN1_IT0_IRQn);

    } else if (hfdcan->Instance == FDCAN2) {
        __HAL_RCC_GPIOB_CLK_ENABLE();   /* CAN2 TX/RX */
        __HAL_RCC_GPIOD_CLK_ENABLE();   /* CAN2 收发器控制脚 */
        /* PB6 TX / PB5 RX, 复用 AF9 */
        gpio.Pin       = ARM_CAN2_TX_PIN | ARM_CAN2_RX_PIN;
        gpio.Mode      = GPIO_MODE_AF_PP;
        gpio.Pull      = GPIO_NOPULL;
        gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
        gpio.Alternate = ARM_CAN2_GPIO_AF;
        HAL_GPIO_Init(ARM_CAN2_TX_PORT, &gpio);
        /* PD6 EN / PD7 STB 推挽输出, 拉高一次进入正常工作模式 */
        gpio.Pin   = ARM_CAN2_EN_PIN | ARM_CAN2_STB_PIN;
        gpio.Mode  = GPIO_MODE_OUTPUT_PP;
        gpio.Pull  = GPIO_NOPULL;
        gpio.Speed = GPIO_SPEED_FREQ_LOW;
        HAL_GPIO_Init(ARM_CAN2_TRX_PORT, &gpio);
        HAL_GPIO_WritePin(ARM_CAN2_TRX_PORT, ARM_CAN2_EN_PIN | ARM_CAN2_STB_PIN,
                          FDCAN_EN_NORMAL_LEVEL);
        /* PD5 ERR 上拉输入 */
        gpio.Pin  = ARM_CAN2_ERR_PIN;
        gpio.Mode = GPIO_MODE_INPUT;
        gpio.Pull = GPIO_PULLUP;
        HAL_GPIO_Init(ARM_CAN2_TRX_PORT, &gpio);
        HAL_NVIC_SetPriority(FDCAN2_IT0_IRQn, 3U, 0U);
        HAL_NVIC_EnableIRQ(FDCAN2_IT0_IRQn);
    }
}

/* ==================== 共用接收回调 (ISR 上下文) ==================== */

/* 分发宏: 帧长与该节点联合体 buffer 档位一致才覆盖写入, 同时刷新在线监控
 * (fields 与 buffer 共用内存, memcpy 到 buffer 即更新 fields 字段视图) */
#define CAN1_DISPATCH(node, inst)                                       \
    if (len == sizeof((inst).buffer)) {                                 \
        memcpy((inst).buffer, data, len);                               \
        s_can1_monitor[CAN1_NODE_##node].last_rx_tick = HAL_GetTick();  \
        s_can1_monitor[CAN1_NODE_##node].online       = 1U;             \
    }

/**
 * @brief  CAN1: 取空 RX FIFO0, 按上行节点 ID 显式分发到对应节点联合体
 * @note   帧长与该节点档位不符则丢弃, 各节点互不覆盖;
 *         业务直接读 g_xxx_rx_data.fields 字段视图
 */
static void Can1_RxFifo0ToNodes(FDCAN_HandleTypeDef *hfdcan)
{
    FDCAN_RxHeaderTypeDef header;
    uint8_t data[CAN1_MAX_DLC];
    uint8_t len;

    while (HAL_FDCAN_GetRxFifoFillLevel(hfdcan, FDCAN_RX_FIFO0) > 0U) {
        if (HAL_FDCAN_GetRxMessage(hfdcan, FDCAN_RX_FIFO0,
                                   &header, data) != HAL_OK) {
            break;
        }
        if (header.IdType != FDCAN_STANDARD_ID) {
            continue;                       /* 只处理标准帧 */
        }
        len = FDCAN_DlcToBytes(header.DataLength);

        switch ((uint16_t)header.Identifier) {
        case PM_Node_ID:        CAN1_DISPATCH(PM,     g_pm_rx_data);      break;
        case MFCM_CAN1_Node_ID: CAN1_DISPATCH(MFCM,   g_mfcm_rx_data);    break;
        case ESP_Node_ID:       CAN1_DISPATCH(ESP,    g_esp_rx_data);     break;
        case RK3588_Node_ID:    CAN1_DISPATCH(RK3576, g_rk_rx_data);      break;
        case PLM_node_ID:       CAN1_DISPATCH(PLM,    g_plm_rx_data);     break;
        case AMOLED_Node_ID:    CAN1_DISPATCH(AMOLED, g_amoled_rx_data);  break;
        default:                break;      /* 表外 ID 已被硬件过滤, 理论到不了 */
        }
    }
}

/**
 * @brief  CAN2: 取空 RX FIFO0, 在中断中直接解析机械臂上行反馈
 * @note   机械臂协议固定 DLC=8; 非 8 字节帧丢弃, 防止 AgilexArm_RxParse
 *         按 8 字节读取时越界。ISR 内只做字段解析, 无阻塞操作。
 */
static void Can2_RxFifo0ToArm(FDCAN_HandleTypeDef *hfdcan)
{
    FDCAN_RxHeaderTypeDef header;
    uint8_t data[ARM_CAN2_MAX_DLC];
    uint8_t dlc;

    while (HAL_FDCAN_GetRxFifoFillLevel(hfdcan, FDCAN_RX_FIFO0) > 0U) {
        if (HAL_FDCAN_GetRxMessage(hfdcan, FDCAN_RX_FIFO0,
                                   &header, data) != HAL_OK) {
            break;
        }
        if (header.IdType != FDCAN_STANDARD_ID) {
            continue;                       /* 只处理标准帧 */
        }
        dlc = FDCAN_DlcToBytes(header.DataLength);
        if (dlc != ARM_CAN2_MAX_DLC) {
            continue;                       /* 协议要求 DLC 固定 8 */
        }
        AgilexArm_RxParse((uint32_t)header.Identifier, data);
    }
}

/**
 * @brief  HAL RX FIFO0 中断回调 (重写弱函数), 两路 FDCAN 共用
 * @note   不要再为任一实例调用 HAL_FDCAN_RegisterRxFifo0Callback,
 *         否则该实例会绕过本回调
 */
void HAL_FDCAN_RxFifo0Callback(FDCAN_HandleTypeDef *hfdcan, uint32_t RxFifo0ITs)
{
    if ((RxFifo0ITs & FDCAN_IT_RX_FIFO0_NEW_MESSAGE) == 0U) {
        return;
    }

    if (hfdcan->Instance == FDCAN1) {
        Can1_RxFifo0ToNodes(hfdcan);
    } else if (hfdcan->Instance == FDCAN2) {
        Can2_RxFifo0ToArm(hfdcan);
    }
}

/* ==================== 底层初始化 ==================== */

/**
 * @brief  初始化 FDCAN1: CAN FD (仲裁 500K / 数据 2M), 按节点 ID 硬件过滤
 * @note   位时序按 PCLK1=168MHz 写死; 硬件过滤器只放行节点表内标准 ID
 */
static HAL_StatusTypeDef Can1_Init(void)
{
    FDCAN_FilterTypeDef filter;
    uint32_t i;

    s_hfdcan1.Instance                  = FDCAN1;
    s_hfdcan1.Init.ClockDivider         = FDCAN_CLOCK_DIV1;  /* 内核时钟不分频, 两实例共享 */
    s_hfdcan1.Init.FrameFormat          = FDCAN_FRAME_FD_BRS;  /* FD + BRS */
    s_hfdcan1.Init.Mode                 = FDCAN_MODE_NORMAL;
    s_hfdcan1.Init.AutoRetransmission   = ENABLE;
    s_hfdcan1.Init.TransmitPause        = DISABLE;
    s_hfdcan1.Init.ProtocolException    = ENABLE;

    /* 仲裁段 500K / 数据段 2M (计算过程见文件头) */
    s_hfdcan1.Init.NominalPrescaler     = CAN1_NOMINAL_PRESCALER;
    s_hfdcan1.Init.NominalSyncJumpWidth = CAN1_NOMINAL_SJW;
    s_hfdcan1.Init.NominalTimeSeg1      = CAN1_NOMINAL_TSEG1;
    s_hfdcan1.Init.NominalTimeSeg2      = CAN1_NOMINAL_TSEG2;
    s_hfdcan1.Init.DataPrescaler        = CAN1_DATA_PRESCALER;
    s_hfdcan1.Init.DataSyncJumpWidth    = CAN1_DATA_SJW;
    s_hfdcan1.Init.DataTimeSeg1         = CAN1_DATA_TSEG1;
    s_hfdcan1.Init.DataTimeSeg2         = CAN1_DATA_TSEG2;

    /* 消息 RAM 布局由新版 HAL 内部固定分配, 无需用户配置 */
    s_hfdcan1.Init.StdFiltersNbr        = CAN1_NODE_NBR;  /* 与下方配置个数一致 */
    s_hfdcan1.Init.ExtFiltersNbr        = 0;
    s_hfdcan1.Init.TxFifoQueueMode      = FDCAN_TX_FIFO_OPERATION;

    if (HAL_FDCAN_Init(&s_hfdcan1) != HAL_OK) {   /* 内部触发 MspInit */
        return HAL_ERROR;
    }

    /* 逐节点精确匹配 -> RX FIFO0, ID 取自 s_can1_filter_ids[] (顺序即过滤器序号);
     * 改 FDCAN_FILTER_RANGE 可按范围收;
     * G4 每个实例最多 28 个标准过滤器元素, CAN1_NODE_NBR 不可超过 28 */
    for (i = 0U; i < CAN1_NODE_NBR; i++) {
        filter.IdType       = FDCAN_STANDARD_ID;
        filter.FilterIndex  = i;
        filter.FilterType   = FDCAN_FILTER_MASK;
        filter.FilterConfig = FDCAN_FILTER_TO_RXFIFO0;
        filter.FilterID1    = s_can1_filter_ids[i];
        filter.FilterID2    = 0x7FFU;             /* 全 1 掩码 = 精确匹配 */
        if (HAL_FDCAN_ConfigFilter(&s_hfdcan1, &filter) != HAL_OK) {
            return HAL_ERROR;
        }
    }

    /* 表外标准帧/扩展帧一律拒绝 */
    if (HAL_FDCAN_ConfigGlobalFilter(&s_hfdcan1, FDCAN_REJECT, FDCAN_REJECT,
                                     FDCAN_FILTER_DISABLE,
                                     FDCAN_FILTER_DISABLE) != HAL_OK) {
        return HAL_ERROR;
    }
    if (HAL_FDCAN_Start(&s_hfdcan1) != HAL_OK) {
        return HAL_ERROR;
    }
    return HAL_FDCAN_ActivateNotification(&s_hfdcan1,
                                          FDCAN_IT_RX_FIFO0_NEW_MESSAGE, 0U);
}

/**
 * @brief  初始化 FDCAN2: Agilex 机械臂专用经典 CAN 1Mbps
 * @note   位时序按 PCLK1=168MHz 写死; 经典模式数据段参数不使用, 仍给合法值;
 *         硬件过滤器只放行机械臂上行反馈 ID, 其余标准/扩展帧全局拒绝
 */
static HAL_StatusTypeDef Can2_Init(void)
{
    static const uint16_t fb_ranges[ARM_CAN2_FILTER_NBR][2] = {
        {ARM_FB_ID_JOINT_MIN,   ARM_FB_ID_JOINT_MAX},
        {ARM_FB_ID_STATUS_MIN,  ARM_FB_ID_STATUS_MAX},
        {ARM_FB_ID_PARAM_MIN,   ARM_FB_ID_PARAM_MAX},
        {ARM_FB_ID_ENDVACC_MIN, ARM_FB_ID_ENDVACC_MAX}
    };
    FDCAN_FilterTypeDef filter;
    uint8_t i;

    s_hfdcan2.Instance                  = FDCAN2;
    s_hfdcan2.Init.ClockDivider         = FDCAN_CLOCK_DIV1;  /* 仅首个实例生效, 与 FDCAN1 一致 */
    s_hfdcan2.Init.FrameFormat          = FDCAN_FRAME_CLASSIC;
    s_hfdcan2.Init.Mode                 = FDCAN_MODE_NORMAL;
    s_hfdcan2.Init.AutoRetransmission   = ENABLE;
    s_hfdcan2.Init.TransmitPause        = DISABLE;
    s_hfdcan2.Init.ProtocolException    = ENABLE;

    /* 1Mbps: Prescaler=14, 12Tq/bit, 采样点 75.0% */
    s_hfdcan2.Init.NominalPrescaler     = ARM_CAN2_NOMINAL_PRESCALER;
    s_hfdcan2.Init.NominalSyncJumpWidth = ARM_CAN2_NOMINAL_SJW;
    s_hfdcan2.Init.NominalTimeSeg1      = ARM_CAN2_NOMINAL_TSEG1;
    s_hfdcan2.Init.NominalTimeSeg2      = ARM_CAN2_NOMINAL_TSEG2;
    s_hfdcan2.Init.DataPrescaler        = 1;
    s_hfdcan2.Init.DataSyncJumpWidth    = 1;
    s_hfdcan2.Init.DataTimeSeg1         = 1;
    s_hfdcan2.Init.DataTimeSeg2         = 1;

    /* 消息 RAM 布局由新版 HAL 内部固定分配, 无需用户配置 */
    s_hfdcan2.Init.StdFiltersNbr        = ARM_CAN2_FILTER_NBR;
    s_hfdcan2.Init.ExtFiltersNbr        = 0;
    s_hfdcan2.Init.TxFifoQueueMode      = FDCAN_TX_FIFO_OPERATION;

    if (HAL_FDCAN_Init(&s_hfdcan2) != HAL_OK) {
        return HAL_ERROR;
    }

    /* 范围过滤器: 只收机械臂反馈 ID -> RX FIFO0, 范围外由全局过滤拒绝 */
    filter.IdType       = FDCAN_STANDARD_ID;
    filter.FilterType   = FDCAN_FILTER_RANGE;
    filter.FilterConfig = FDCAN_FILTER_TO_RXFIFO0;
    for (i = 0U; i < ARM_CAN2_FILTER_NBR; i++) {
        filter.FilterIndex = i;
        filter.FilterID1   = fb_ranges[i][0];
        filter.FilterID2   = fb_ranges[i][1];
        if (HAL_FDCAN_ConfigFilter(&s_hfdcan2, &filter) != HAL_OK) {
            return HAL_ERROR;
        }
    }
    if (HAL_FDCAN_ConfigGlobalFilter(&s_hfdcan2, FDCAN_REJECT, FDCAN_REJECT,
                                     FDCAN_FILTER_DISABLE,
                                     FDCAN_FILTER_DISABLE) != HAL_OK) {
        return HAL_ERROR;
    }
    if (HAL_FDCAN_Start(&s_hfdcan2) != HAL_OK) {
        return HAL_ERROR;
    }
    return HAL_FDCAN_ActivateNotification(&s_hfdcan2,
                                          FDCAN_IT_RX_FIFO0_NEW_MESSAGE, 0U);
}

/* ==================== 发送 ==================== */

/**
 * @brief  发送一帧 CAN2 经典 CAN 标准帧 (机械臂下行指令)
 * @note   机械臂一条指令常需连发 3~4 帧(如 0x152~0x154 + 0x151),
 *         TX FIFO 只有几个槽位, 直接写入会静默丢帧导致"指令时好时坏";
 *         因此这里先有界等待空位, 再做有限次重试, 全部成功后才返回 HAL_OK。
 */
HAL_StatusTypeDef ARM_CAN2_SendStd(uint16_t std_id, const uint8_t *data, uint8_t dlc)
{
    FDCAN_TxHeaderTypeDef tx_header;
    uint8_t tx_buf[ARM_CAN2_MAX_DLC] = {0};
    uint32_t wait;
    uint8_t retry;

    if (dlc > ARM_CAN2_MAX_DLC) {
        return HAL_ERROR;
    }
    for (wait = 0U; wait < 20000U; wait++) {
        if (HAL_FDCAN_GetTxFifoFreeLevel(&s_hfdcan2) != 0U) {
            break;
        }
    }
    if (HAL_FDCAN_GetTxFifoFreeLevel(&s_hfdcan2) == 0U) {
        return HAL_BUSY;                    /* 等待超时, 由上层下个周期重发 */
    }

    tx_header.Identifier          = std_id;
    tx_header.IdType              = FDCAN_STANDARD_ID;
    tx_header.TxFrameType         = FDCAN_DATA_FRAME;
    tx_header.DataLength          = length_to_dlc(dlc);
    tx_header.ErrorStateIndicator = FDCAN_ESI_ACTIVE;
    tx_header.BitRateSwitch       = FDCAN_BRS_OFF;
    tx_header.FDFormat            = FDCAN_CLASSIC_CAN;
    tx_header.TxEventFifoControl  = FDCAN_NO_TX_EVENTS;
    tx_header.MessageMarker       = 0;

    if (data != NULL) {
        memcpy(tx_buf, data, dlc);
    }
    for (retry = 0U; retry < 3U; retry++) {
        if (HAL_FDCAN_AddMessageToTxFifoQ(&s_hfdcan2, &tx_header, tx_buf)
            == HAL_OK) {
            return HAL_OK;
        }
        for (volatile uint32_t d = 0U; d < 400U; d++) {
            (void)d;
        }
    }
    return HAL_ERROR;
}

/**
 * @brief  CAN1 通用 FD 帧发送公共实现 (FD + BRS, 数据段 2Mbps)
 */
static HAL_StatusTypeDef Can1_SendFrame(uint32_t id, uint32_t id_type,
                                        const uint8_t *data, uint8_t len)
{
    FDCAN_TxHeaderTypeDef tx_header;
    uint8_t tx_buf[CAN1_MAX_DLC] = {0};
    uint8_t i;

    if (len > CAN1_MAX_DLC) {
        return HAL_ERROR;
    }
    if (HAL_FDCAN_GetTxFifoFreeLevel(&s_hfdcan1) == 0U) {
        return HAL_BUSY;
    }

    tx_header.Identifier          = id;
    tx_header.IdType              = id_type;
    tx_header.TxFrameType         = FDCAN_DATA_FRAME;
    tx_header.DataLength          = length_to_dlc(len);   /* 9~11 字节取整到 12 */
    tx_header.ErrorStateIndicator = FDCAN_ESI_ACTIVE;
    tx_header.BitRateSwitch       = FDCAN_BRS_ON;         /* 数据段切到 2Mbps */
    tx_header.FDFormat            = FDCAN_FD_CAN;         /* FD 格式 + 数据段 BRS */
    tx_header.TxEventFifoControl  = FDCAN_NO_TX_EVENTS;
    tx_header.MessageMarker       = 0;

    if (data != NULL) {
        for (i = 0; i < len; i++) {
            tx_buf[i] = data[i];
        }
    }
    return HAL_FDCAN_AddMessageToTxFifoQ(&s_hfdcan1, &tx_header, tx_buf);
}

/** @brief CAN1 通用 FD 帧发送: 标准或扩展 ID 由 id 值域决定调用入口 */
HAL_StatusTypeDef CAN1_SendData(uint32_t id, const uint8_t *data, uint8_t len)
{
    if (id > 0x7FFU) {
        return Can1_SendFrame(id, FDCAN_EXTENDED_ID, data, len);
    }
    return Can1_SendFrame(id, FDCAN_STANDARD_ID, data, len);
}

/* ==================== 无参任务集成 (主函数调用) ==================== */

/**
 * @brief  两路 FDCAN 初始化 (上电调用一次)
 * @return HAL_OK 成功; CAN2 为机械臂 1Mbps 经典 CAN, 反馈由 ISR 直接解析
 */
HAL_StatusTypeDef CAN_Init(void)
{
    if (Can1_Init() != HAL_OK) {
        return HAL_ERROR;
    }
    if (Can2_Init() != HAL_OK) {
        return HAL_ERROR;
    }
    return HAL_OK;
}

/** @brief CAN1 发送任务: 把 g_can1_tx 联合体发出 (推荐外部 100ms 调度) */
void CAN1_TxTask(void)
{
    /* 业务直接写 g_can1_tx.fields, 每次调用发出一帧 */
    (void)CAN1_SendData(RLM_node_ID, g_can1_tx.buffer, sizeof(g_can1_tx.buffer));
}

/** @brief CAN1 节点在线判断: 读监控标志, 由 ISR 收帧置位 / 巡检任务超时清除 */
uint8_t CAN1_NodeOnline(uint8_t idx)
{
    if (idx >= CAN1_NODE_NBR) {
        return 0;
    }
    return s_can1_monitor[idx].online != 0U;
}

/* 掉线清零宏: 整块联合体清零 (fields 与 buffer 共用内存, 一起清零) */
#define CAN1_CLEAR(inst)    memset(&(inst), 0, sizeof(inst))

/**
 * @brief  CAN1 节点在线巡检任务 (推荐外部 100ms 调度)
 * @note   超时判掉线: 置离线标志并清零该节点数据, 只在掉线瞬间执行一次;
 *         节点恢复发帧后由 ISR 分发宏自动重新置在线;
 *         判断+清零整体在临界区内, 避免与 ISR 收帧写入竞争
 */
void CAN1_NodeMonitor_Task(void)
{
    uint32_t now, primask;
    uint8_t  i;

    now = HAL_GetTick();
    for (i = 0U; i < CAN1_NODE_NBR; i++) {
        primask = __get_PRIMASK();
        __disable_irq();

        if ((s_can1_monitor[i].online != 0U) &&
            ((now - s_can1_monitor[i].last_rx_tick) > CAN1_NODE_TIMEOUT_MS)) {
            s_can1_monitor[i].online = 0U;
            switch (i) {
            case CAN1_NODE_PM:     CAN1_CLEAR(g_pm_rx_data);      break;
            case CAN1_NODE_MFCM:   CAN1_CLEAR(g_mfcm_rx_data);    break;
            case CAN1_NODE_ESP:    CAN1_CLEAR(g_esp_rx_data);     break;
            case CAN1_NODE_RK3576: CAN1_CLEAR(g_rk_rx_data);      break;
            case CAN1_NODE_PLM:    CAN1_CLEAR(g_plm_rx_data);     break;
            case CAN1_NODE_AMOLED: CAN1_CLEAR(g_amoled_rx_data);  break;
            default:               break;
            }
        }

        __set_PRIMASK(primask);
    }
}

/* ==================== 中断服务入口 / 状态查询 ==================== */

/** @brief FDCAN1 中断服务入口 */
void SYS_CAN1_IRQHandler(void)
{
    HAL_FDCAN_IRQHandler(&s_hfdcan1);
}

/** @brief FDCAN2 中断服务入口 */
void ARM_CAN2_IRQHandler(void)
{
    HAL_FDCAN_IRQHandler(&s_hfdcan2);
}

/** @brief 读 PD5 (MCU_CAN2_ERR), true = 收发器报错 */
uint8_t ARM_CAN2_TransceiverHasError(void)
{
    return (HAL_GPIO_ReadPin(ARM_CAN2_TRX_PORT, ARM_CAN2_ERR_PIN)
            == FDCAN_ERR_ASSERTED_LEVEL);
}

/** @brief 读 PA8 (MCU_CAN1_ERR), true = 收发器报错 */
uint8_t SYS_CAN1_TransceiverHasError(void)
{
    return (HAL_GPIO_ReadPin(CAN1_TRX_PORT, CAN1_ERR_PIN)
            == FDCAN_ERR_ASSERTED_LEVEL);
}
