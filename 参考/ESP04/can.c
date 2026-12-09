/**
 * @FilePath     : /ESP/Drivers/BSP/CAN/can.c
 * @Description  :  CAN
 * @Author       : lisir lisir@rehand.com
 * @Version      : 0.0.1
 * @LastEditors  : error: error: git config user.name & please set dead value or install git && error: git config user.email & please set dead value or install git & please set dead value or install git
 * @LastEditTime : 2025-05-12 15:00:00
 * @2024 by Rehand Medical Technology Co., LTD, All Rights Reserved.
**/

#include "./BSP/CAN/can.h"
#include "./SYSTEM/delay/delay.h"
#include "./SYSTEM/usart/usart.h"
FDCAN_TxHeaderTypeDef fdcan1_TxHeader;

FDCAN_HandleTypeDef hfdcan1;

CAN1_TxData_t g_can1_tx;            /* 待周期发送的控制帧 */

#define CAN1_NOMINAL_PRESCALER        4U    /* 500K: 84Tq/bit, TSEG1=69, TSEG2=14 */
#define CAN1_NOMINAL_SJW              8U
#define CAN1_NOMINAL_TSEG1            69U
#define CAN1_NOMINAL_TSEG2            14U

#define CAN1_DATA_PRESCALER           2U    /* 2M: 42Tq/bit, DTSEG1=32, DTSEG2=9 */
#define CAN1_DATA_SJW                 8U
#define CAN1_DATA_TSEG1               32U
#define CAN1_DATA_TSEG2               9U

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


/**
 * @brief       FDCAN初始化
 * @param       tsjw    : 重新同步跳跃时间单元.范围: 1~3;
 * @param       tbs2    : 时间段2的时间单元.范围: 1~8;
 * @param       tbs1    : 时间段1的时间单元.范围: 1~16;
 * @param       brp     : 波特率分频器.范围: 1~1024;
 *   @note      以上4个参数, 在函数内部会减1, 所以, 任何一个参数都不能等于0
 *              CAN挂在APB1上面, 其输入时钟频率为 Fpclk1 = PCLK1 = 168Mhz
 *              tq     = brp * tpclk1;
 *              波特率 = Fpclk1 / ((tbs1 + tbs2 + 1) * brp);
                仲裁段 500K / 数据段 2M (计算过程见文件头) 
                 * 位时序 (写死, 前提: FDCAN 内核时钟 = PCLK1 = 168MHz):
 *   位时间 Tq 数 = PCLK1 / 波特率 / Prescaler, 采样点 = (1 + TSEG1) / Tq总数
 *   CAN1 仲裁 500K: Prescaler=28 -> 6MHz Tq, 12Tq/bit, 采样点 75%
 *   CAN1 数据  2M:  Prescaler=14 -> 12MHz Tq, 6Tq/bit, 采样点 66.7%
 *             
 * @retval      0,  初始化成功; 其他, 初始化失败;
 */
uint8_t MX_FDCAN1_Init(void)
{
  hfdcan1.Instance = FDCAN1;
  hfdcan1.Init.ClockDivider = FDCAN_CLOCK_DIV1;
  hfdcan1.Init.FrameFormat = FDCAN_FRAME_FD_BRS;//FDCAN_FRAME_CLASSIC;
  hfdcan1.Init.Mode = FDCAN_MODE_NORMAL;
  hfdcan1.Init.AutoRetransmission =ENABLE;// DISABLE;
  hfdcan1.Init.TransmitPause = DISABLE;
  hfdcan1.Init.ProtocolException = DISABLE;
  hfdcan1.Init.NominalPrescaler =CAN1_NOMINAL_PRESCALER;// 2;
  hfdcan1.Init.NominalSyncJumpWidth =CAN1_NOMINAL_SJW;// 4;
  hfdcan1.Init.NominalTimeSeg1 = CAN1_NOMINAL_TSEG1;//62;
  hfdcan1.Init.NominalTimeSeg2 =CAN1_NOMINAL_TSEG2;// 21;
  hfdcan1.Init.DataPrescaler = CAN1_DATA_PRESCALER;//1;
  hfdcan1.Init.DataSyncJumpWidth = CAN1_DATA_SJW;//1;
  hfdcan1.Init.DataTimeSeg1 = CAN1_DATA_TSEG1;//1;
  hfdcan1.Init.DataTimeSeg2 = CAN1_DATA_TSEG2;//1;
  hfdcan1.Init.StdFiltersNbr = 0;
  hfdcan1.Init.ExtFiltersNbr = 0;
  hfdcan1.Init.TxFifoQueueMode = FDCAN_TX_FIFO_OPERATION;
  if (HAL_FDCAN_Init(&hfdcan1) != HAL_OK)
  {
    return 1;
  }
  HAL_FDCAN_Start(&hfdcan1);                               //开启FDCAN
  return 0;
}
 
void HAL_FDCAN_MspInit(FDCAN_HandleTypeDef* fdcanHandle)
{
 
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  RCC_PeriphCLKInitTypeDef PeriphClkInit = {0};
  if(fdcanHandle->Instance==FDCAN1)
  {
    PeriphClkInit.PeriphClockSelection = RCC_PERIPHCLK_FDCAN;
    PeriphClkInit.FdcanClockSelection = RCC_FDCANCLKSOURCE_PCLK1;
    if (HAL_RCCEx_PeriphCLKConfig(&PeriphClkInit) != HAL_OK)
    {
      ;
    }
    __HAL_RCC_FDCAN_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    /**FDCAN1 GPIO Configuration
    PA11     ------> FDCAN1_RX
    PA12     ------> FDCAN1_TX
    //以下接口硬件做了上拉暂不处理 
    PA1     ------> MCU_CAN_EN
    PA2     ------> MCU_CAN_STB
    PA3     ------> MCU_CAN_ERR  
    */
    GPIO_InitStruct.Pin = GPIO_PIN_11|GPIO_PIN_12;
    GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
    GPIO_InitStruct.Alternate = GPIO_AF9_FDCAN1;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

    GPIO_InitStruct.Pin = GPIO_PIN_1|GPIO_PIN_2;
    GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
    GPIO_InitStruct.Pull = GPIO_PULLUP;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_1, GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_2, GPIO_PIN_SET);     
  }
}
 

/**
 * @brief       配置发送报文头 (FD 帧使能 BRS, 数据段切换到 2M)
 * @param       id      : 标准 ID
 * @param       len     : 有效数据字节数
 */
static void fdcan1_fill_tx_header(uint32_t id, uint32_t len)
{
    fdcan1_TxHeader.Identifier = id;
    fdcan1_TxHeader.IdType = FDCAN_STANDARD_ID;
    fdcan1_TxHeader.TxFrameType = FDCAN_DATA_FRAME;
    fdcan1_TxHeader.DataLength = length_to_dlc(len);
    fdcan1_TxHeader.ErrorStateIndicator = FDCAN_ESI_ACTIVE;
    fdcan1_TxHeader.BitRateSwitch = FDCAN_BRS_ON;
    fdcan1_TxHeader.FDFormat = FDCAN_FD_CAN;
    fdcan1_TxHeader.TxEventFifoControl = FDCAN_NO_TX_EVENTS;
    fdcan1_TxHeader.MessageMarker = 0;
}

/* float×100 转 int16, 带饱和限幅, 防止溢出回绕 */
static int16_t float_to_i16_x100(float value)
{
    float scaled = value * 100.0f;
    if (scaled > 32767.0f)  scaled = 32767.0f;
    if (scaled < -32768.0f) scaled = -32768.0f;
    return (int16_t)scaled;
}

/**
 * @brief       把 IMU 数据 ×100 装入 CAN 发送联合体 g_can1_tx
 *              字段顺序: 3轴加速度 / 3轴角速度 / pitch-roll-yaw
 *              单位: 0.01 m/s² / 0.01 dps / 0.01° (小端 int16)
 * @param       data : 指向 LSM6DS3DR_DATA (gl_gyr_data)
 */
void FDCAN1_PackImuData(const LSM6DS3DR_DATA *data)
{
    if (data == NULL)
    {
        return;
    }
    g_can1_tx.fields.acc_x = float_to_i16_x100(data->acc[0]);
    g_can1_tx.fields.acc_y = float_to_i16_x100(data->acc[1]);
    g_can1_tx.fields.acc_z = float_to_i16_x100(data->acc[2]);
    g_can1_tx.fields.gyr_x = float_to_i16_x100(data->gyr[0]);
    g_can1_tx.fields.gyr_y = float_to_i16_x100(data->gyr[1]);
    g_can1_tx.fields.gyr_z = float_to_i16_x100(data->gyr[2]);
    g_can1_tx.fields.pitch = float_to_i16_x100(data->pitch);
    g_can1_tx.fields.roll  = float_to_i16_x100(data->roll);
    g_can1_tx.fields.yaw   = float_to_i16_x100(data->yaw);
}

/**
 * @brief       以联合体形式发送: 整包发送 g_can1_tx (fields 填好后一次发出)
 * @param       id      : 标准 ID
 * @retval      0, 发送成功; 1, 发送失败;
 */
uint8_t FDCAN1_SendUnionData(uint32_t id)
{
    uint32_t len = sizeof(CAN1_TxData_t);                /* 联合体总长 20 字节 */

    fdcan1_fill_tx_header(id, len);
    if (HAL_FDCAN_AddMessageToTxFifoQ(&hfdcan1, &fdcan1_TxHeader, g_can1_tx.buffer) != HAL_OK)
    {
        return 1;    /* 入队失败(FIFO满/总线off等) */
    }
    return 0;
}




 
