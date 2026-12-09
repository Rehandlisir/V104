/**
 * @file    drv8703.c
 * @brief   DRV8703-Q1 驱动实现 (STM32G474 / HAL / SPI Mode 1 / 16-bit)
 */
#include "drv8703.h"

/* ============================ 模块状态 ============================ */
SPI_HandleTypeDef hspi2;                    /* DRV8703 专用 SPI2 句柄 */
static SPI_HandleTypeDef *s_spi = &hspi2;   /* 默认使用 hspi2 */

static const DRV8703_PinMap_t s_pins[DRV8703_NUM_CHANNELS] = {
    /* 推杆 1 */
    { GPIOC, GPIO_PIN_14,  GPIOC, GPIO_PIN_15,  GPIOC, GPIO_PIN_13,  GPIOB, GPIO_PIN_12 },
    /* 推杆 2 */
    { GPIOF, GPIO_PIN_3,   GPIOF, GPIO_PIN_4,   GPIOF, GPIO_PIN_5,   GPIOD, GPIO_PIN_10 },
    /* 推杆 3 */
    { GPIOF, GPIO_PIN_8,   GPIOF, GPIO_PIN_9,   GPIOF, GPIO_PIN_10,  GPIOF, GPIO_PIN_7  },
    /* 推杆 4 */
    { GPIOF, GPIO_PIN_2,   GPIOF, GPIO_PIN_10,  GPIOB, GPIO_PIN_0,   GPIOD, GPIO_PIN_8  },
};

/* 每通道配置副本 (电流换算用) */
static DRV8703_Config_t s_cfg[DRV8703_NUM_CHANNELS];

/* 放大器增益查找表 */
static const float s_gain_table[4] = { 10.0f, 19.8f, 39.4f, 78.0f };

/* ============================ 内部工具 ============================ */

HAL_StatusTypeDef DRV8703_SpiInit(void)
{
    GPIO_InitTypeDef gpio = {0};

    /* 1. 使能时钟 (G474: SPI2 挂载在 APB1, 内核时钟 170MHz) */
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_SPI2_CLK_ENABLE();

    /* 2. SPI2 引脚复用配置 (AF5)
     *    PB13 = SPI2_SCK  (SCLK, 空闲必须为低, CPOL=0)
     *    PB15 = SPI2_MOSI (SDI, 推挽)
     *    PB14 = SPI2_MISO (SDO, 器件开漏输出 -> 必须上拉) */
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_NOPULL;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF5_SPI2;
    gpio.Pin       = GPIO_PIN_13 | GPIO_PIN_15;
    HAL_GPIO_Init(GPIOB, &gpio);

    gpio.Pull = GPIO_PULLUP;
    gpio.Pin  = GPIO_PIN_14;
    HAL_GPIO_Init(GPIOB, &gpio);

    /* 3. SPI2 外设配置 (数据手册 6.5.1.1: CPOL=0, CPHA=1, 16-bit, MSB 先行,
     *    nSCS 为 GPIO 软件控制, 16 个完整 SCLK 周期/帧) */
    hspi2.Instance               = SPI2;
    hspi2.Init.Mode              = SPI_MODE_MASTER;
    hspi2.Init.Direction         = SPI_DIRECTION_2LINES;
    hspi2.Init.DataSize          = SPI_DATASIZE_16BIT;
    hspi2.Init.CLKPolarity       = SPI_POLARITY_LOW;    /* CPOL = 0 */
    hspi2.Init.CLKPhase          = SPI_PHASE_2EDGE;     /* CPHA = 1 -> SPI Mode 1 */
    hspi2.Init.NSS               = SPI_NSS_SOFT;        /* 4 路片选由 GPIO 控制 */
    hspi2.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_256;  /* 170MHz/256 = 664kHz */
    hspi2.Init.FirstBit          = SPI_FIRSTBIT_MSB;
    hspi2.Init.TIMode            = SPI_TIMODE_DISABLE;
    hspi2.Init.CRCCalculation    = SPI_CRCCALCULATION_DISABLE;
    hspi2.Init.CRCPolynomial     = 7;
    hspi2.Init.CRCLength         = SPI_CRC_LENGTH_DATASIZE;
    hspi2.Init.NSSPMode          = SPI_NSS_PULSE_DISABLE;

    return HAL_SPI_Init(&hspi2);
}

void DRV8703_AttachSpi(SPI_HandleTypeDef *hspi)
{
    s_spi = hspi;
}

static void CS_Low(uint8_t ch)  { HAL_GPIO_WritePin(s_pins[ch].CS_Port, s_pins[ch].CS_Pin, GPIO_PIN_RESET); }
static void CS_High(uint8_t ch) { HAL_GPIO_WritePin(s_pins[ch].CS_Port, s_pins[ch].CS_Pin, GPIO_PIN_SET); }

/**
 * @brief 执行一次 16-bit SPI 事务 (nSCS 拉低期间必须 16 个完整 SCLK 周期)
 * @return SDO 低 8 位数据 (高 8 位不用考虑)
 */
static uint8_t DRV8703_Transfer(uint8_t ch, uint16_t frame)
{
    uint16_t rx = 0;

    if (s_spi == NULL) {
        return 0;
    }
    CS_Low(ch);
    /* HAL 16-bit DataSize 时, Length 为 16-bit 字个数 */
    (void)HAL_SPI_TransmitReceive(s_spi, (uint8_t *)&frame, (uint8_t *)&rx, 1u, DRV8703_SPI_TIMEOUT_MS);
    CS_High(ch);
    /* 两帧之间 nSCS 高电平保持 */
    for (volatile uint32_t i = 0; i < (DRV8703_CS_GAP_US * 50u); i++) { __NOP(); }

    return (uint8_t)(rx & 0x00FFu);
}

/* ============================ GPIO 初始化 ============================ */

void DRV8703_GpioInit(void)
{
    GPIO_InitTypeDef gpio = {0};
    uint8_t ch;

    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();

    /* 输出: nSLEEP(推挽), CS(推挽, 默认高 = 不选中) */
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;

    for (ch = 0; ch < DRV8703_NUM_CHANNELS; ch++) {
        /* nSLEEP 默认低 = 睡眠, 上电后由 InitChannel 唤醒 */
        gpio.Pin = s_pins[ch].nSLEEP_Pin;
        HAL_GPIO_WritePin(s_pins[ch].nSLEEP_Port, s_pins[ch].nSLEEP_Pin, GPIO_PIN_RESET);
        HAL_GPIO_Init(s_pins[ch].nSLEEP_Port, &gpio);

        /* CS 默认高 */
        gpio.Pin = s_pins[ch].CS_Pin;
        HAL_GPIO_WritePin(s_pins[ch].CS_Port, s_pins[ch].CS_Pin, GPIO_PIN_SET);
        HAL_GPIO_Init(s_pins[ch].CS_Port, &gpio);
    }

    /* 输入: nFAULT / nWDFLT (器件开漏输出, 板上应有上拉; GPIO 再配上拉增强) */
    gpio.Mode = GPIO_MODE_INPUT;
    gpio.Pull = GPIO_PULLUP;
    for (ch = 0; ch < DRV8703_NUM_CHANNELS; ch++) {
        gpio.Pin = s_pins[ch].nFAULT_Pin;
        HAL_GPIO_Init(s_pins[ch].nFAULT_Port, &gpio);
        gpio.Pin = s_pins[ch].nWDFLT_Pin;
        HAL_GPIO_Init(s_pins[ch].nWDFLT_Port, &gpio);
    }
}

/* ============================ 配置 ============================ */

void DRV8703_ConfigDefault(DRV8703_Config_t *cfg)
{
    cfg->tdead        = DRV8703_TDEAD_480NS;
    cfg->wd_en        = 0u;                     /* 默认关闭看门狗, 需要时置 1 并周期喂狗 */
    cfg->wd_delay     = DRV8703_WD_DLY_50MS;
    cfg->idrive       = DRV8703_IDRIVE_155MA;   /* 按 FET Qg 与目标上升时间选择 */

    cfg->so_lim       = DRV8703_SO_LIM_3V6;     /* SO 输出限幅保护 3.3V ADC */
    cfg->vds_ocp      = DRV8703_VDS_OCP_480MV;  /* 按最大电流 x RDS(on) 选取 */
    cfg->dis_h2_vds   = 0u;
    cfg->dis_l2_vds   = 0u;
    cfg->dis_h1_vds   = 0u;
    cfg->dis_l1_vds   = 0u;

    cfg->toff         = DRV8703_TOFF_25US;
    cfg->chop_disable = 0u;                     /* 启用 PWM 电流斩波限流 */
    cfg->vref_scale   = DRV8703_VREF_SCL_100;
    cfg->sh_en        = 1u;                     /* SO 采样保持, 制动期间保持读数 */
    cfg->gain_cs      = DRV8703_GAIN_19_8VV;

    cfg->lock_after_init = 1u;

    cfg->sense_res_ohm = 0.005f;                /* 5mR, 按实际硬件修改 */
    cfg->amp_offset_v  = 0.05f;                 /* VIO 典型 50mV */
    cfg->adc_vref_v    = 3.3f;
}

/* ============================ SPI 寄存器访问 ============================ */

uint8_t DRV8703_WriteReg(uint8_t ch, uint8_t addr, uint8_t data)
{
    /* 写帧: W15=0, A14..11=addr, D7..0=data */
    uint16_t frame = (uint16_t)((addr & 0x0Fu) << 11) | (uint16_t)data;
    return DRV8703_Transfer(ch, frame);     /* SDO 返回写入前旧值 */
}

uint8_t DRV8703_ReadReg(uint8_t ch, uint8_t addr)
{
    /* 读帧: W15=1, A14..11=addr */
    uint16_t frame = 0x8000u | (uint16_t)((addr & 0x0Fu) << 11);
    return DRV8703_Transfer(ch, frame);
}

uint8_t DRV8703_ModifyReg(uint8_t ch, uint8_t addr, uint8_t clear_mask, uint8_t set_mask)
{
    uint8_t v = DRV8703_ReadReg(ch, addr);
    v = (uint8_t)((v & (uint8_t)~clear_mask) | set_mask);
    DRV8703_WriteReg(ch, addr, v);
    return v;
}

void DRV8703_Lock(uint8_t ch)
{
    /* LOCK [5:3] 写 110b 锁定 (除 0x02 外全部寄存器) */
    DRV8703_ModifyReg(ch, DRV8703_REG_MAIN_CTRL, DRV8703_LOCK_UNLOCK, DRV8703_LOCK_LOCKED);
}

void DRV8703_Unlock(uint8_t ch)
{
    DRV8703_ModifyReg(ch, DRV8703_REG_MAIN_CTRL, DRV8703_LOCK_LOCKED, DRV8703_LOCK_UNLOCK);
}

void DRV8703_ClearFault(uint8_t ch)
{
    /* CLR_FLT 写 1 清故障, 再写 0 复位该位 */
    DRV8703_ModifyReg(ch, DRV8703_REG_MAIN_CTRL, 0x00u, DRV8703_CTRL_CLR_FLT);
    DRV8703_ModifyReg(ch, DRV8703_REG_MAIN_CTRL, DRV8703_CTRL_CLR_FLT, 0x00u);
}

/* ============================ 通道初始化 ============================ */

HAL_StatusTypeDef DRV8703_InitChannel(uint8_t ch, const DRV8703_Config_t *cfg)
{
    uint8_t dummy, v;

    if (ch >= DRV8703_NUM_CHANNELS || cfg == NULL) {
        return HAL_ERROR;
    }
    s_cfg[ch] = *cfg;

    /* 1. 唤醒: nSLEEP 拉高, 等待 t(wu) */
    HAL_GPIO_WritePin(s_pins[ch].nSLEEP_Port, s_pins[ch].nSLEEP_Pin, GPIO_PIN_SET);
    HAL_Delay(DRV8703_T_WAKEUP_MS);

    /* 2. 虚拟读 (确保上电后 SPI 事务可靠, 数据丢弃) */
    dummy = DRV8703_ReadReg(ch, DRV8703_REG_FAULT_STATUS);
    (void)dummy;

    /* 3. 解锁 (上电默认 LOCK=011b 已解锁, 显式写一次确保状态) */
    DRV8703_WriteReg(ch, DRV8703_REG_MAIN_CTRL, (uint8_t)DRV8703_LOCK_UNLOCK);

    /* 4. 0x03: TDEAD / WD / IDRIVE */
    v = (uint8_t)cfg->tdead
      | (cfg->wd_en ? DRV8703_WD_EN : 0u)
      | (uint8_t)cfg->wd_delay
      | (uint8_t)cfg->idrive;
    DRV8703_WriteReg(ch, DRV8703_REG_IDRIVE_WD, v);

    /* 5. 0x04: SO_LIM / VDS(OCP) / VDS 监测使能 */
    v = (uint8_t)cfg->so_lim
      | (uint8_t)cfg->vds_ocp
      | (cfg->dis_h2_vds ? DRV8703_DIS_H2_VDS : 0u)
      | (cfg->dis_l2_vds ? DRV8703_DIS_L2_VDS : 0u)
      | (cfg->dis_h1_vds ? DRV8703_DIS_H1_VDS : 0u)
      | (cfg->dis_l1_vds ? DRV8703_DIS_L1_VDS : 0u);
    DRV8703_WriteReg(ch, DRV8703_REG_VDS_CTRL, v);

    /* 6. 0x05: TOFF / 电流斩波 / VREF 缩放 / SH_EN / GAIN_CS */
    v = (uint8_t)cfg->toff
      | (cfg->chop_disable ? DRV8703_CHOP_DISABLE : 0u)
      | (uint8_t)cfg->vref_scale
      | (cfg->sh_en ? DRV8703_SH_EN : 0u)
      | (uint8_t)cfg->gain_cs;
    DRV8703_WriteReg(ch, DRV8703_REG_CONFIG, v);

    /* 7. 清除上电残留故障位 */
    DRV8703_ClearFault(ch);

    /* 8. IN1/PH、IN2/EN 寄存器位清零 (外部 PWM 控制 IN1/IN2 引脚,
     *    寄存器位与引脚"或", 保持 0 不影响外部控制;
     *    LOCK 位写 000b 为无效序列, 不改变锁定状态) */
    DRV8703_WriteReg(ch, DRV8703_REG_MAIN_CTRL, 0x00u);

    /* 9. 可选锁定配置 */
    if (cfg->lock_after_init) {
        DRV8703_Lock(ch);
    }

    return HAL_OK;
}

HAL_StatusTypeDef DRV8703_InitAll(const DRV8703_Config_t *cfg)
{
    HAL_StatusTypeDef st = HAL_OK;
    uint8_t ch;
    for (ch = 0; ch < DRV8703_NUM_CHANNELS; ch++) {
        if (DRV8703_InitChannel(ch, cfg) != HAL_OK) {
            st = HAL_ERROR;
        }
    }
    return st;
}

/* ============================ 故障监测 / 看门狗 ============================ */

uint8_t DRV8703_UpdateFaults(uint8_t ch, DRV8703_FaultInfo_t *out)
{
    uint8_t st0, st1, has_fault = 0u;

    if (ch >= DRV8703_NUM_CHANNELS) {
        return 0u;
    }
    st0 = DRV8703_ReadReg(ch, DRV8703_REG_FAULT_STATUS);
    st1 = DRV8703_ReadReg(ch, DRV8703_REG_VDS_GDF_STATUS);

    if (out != NULL) {
        out->fault     = (uint8_t)((st0 & DRV8703_FAULT_FLT)      ? 1u : 0u);
        out->wdflt     = (uint8_t)((st0 & DRV8703_FAULT_WDFLT)    ? 1u : 0u);
        out->gdf       = (uint8_t)((st0 & DRV8703_FAULT_GDF)      ? 1u : 0u);
        out->ocp       = (uint8_t)((st0 & DRV8703_FAULT_OCP)      ? 1u : 0u);
        out->vm_uvfl   = (uint8_t)((st0 & DRV8703_FAULT_VM_UVFL)  ? 1u : 0u);
        out->vcp_uvfl  = (uint8_t)((st0 & DRV8703_FAULT_VCP_UVFL) ? 1u : 0u);
        out->otsd      = (uint8_t)((st0 & DRV8703_FAULT_OTSD)     ? 1u : 0u);
        out->otw       = (uint8_t)((st0 & DRV8703_FAULT_OTW)      ? 1u : 0u);
        out->vds_gdf   = st1;
        out->pin_fault = (HAL_GPIO_ReadPin(s_pins[ch].nFAULT_Port, s_pins[ch].nFAULT_Pin) == GPIO_PIN_RESET) ? 1u : 0u;
        out->pin_wdflt = (HAL_GPIO_ReadPin(s_pins[ch].nWDFLT_Port, s_pins[ch].nWDFLT_Pin) == GPIO_PIN_RESET) ? 1u : 0u;
    }

    if (st0 != 0u) {
        has_fault = 1u;
    }
    /* 引脚低电平 = 故障有效 */
    if (HAL_GPIO_ReadPin(s_pins[ch].nFAULT_Port, s_pins[ch].nFAULT_Pin) == GPIO_PIN_RESET ||
        HAL_GPIO_ReadPin(s_pins[ch].nWDFLT_Port, s_pins[ch].nWDFLT_Pin) == GPIO_PIN_RESET) {
        has_fault = 1u;
    }
    return has_fault;
}

void DRV8703_FeedWatchdog(uint8_t ch)
{
    if (ch < DRV8703_NUM_CHANNELS) {
        /* 读地址 0x00 复位看门狗计时器 */
        (void)DRV8703_ReadReg(ch, DRV8703_REG_FAULT_STATUS);
    }
}

void DRV8703_SetSleep(uint8_t ch, uint8_t wake)
{
    /* 唤醒后 SPI 配置复位, 需重新调用 DRV8703_InitChannel;
     * IN1/IN2 由用户外部 PWM 控制, 睡眠时建议用户自行将 PWM 置滑行态 */
    if (ch == 0xFFu) {
        uint8_t i;
        for (i = 0; i < DRV8703_NUM_CHANNELS; i++) {
            HAL_GPIO_WritePin(s_pins[i].nSLEEP_Port, s_pins[i].nSLEEP_Pin,
                              wake ? GPIO_PIN_SET : GPIO_PIN_RESET);
        }
    } else if (ch < DRV8703_NUM_CHANNELS) {
        HAL_GPIO_WritePin(s_pins[ch].nSLEEP_Port, s_pins[ch].nSLEEP_Pin,
                          wake ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }
}

/* ============================ 电流采样 ============================ */

uint16_t DRV8703_SO_AdcRead(uint8_t ch);   /* 用户在外部实现 */

float DRV8703_ReadCurrent(uint8_t ch)
{
    float vso;
    if (ch >= DRV8703_NUM_CHANNELS) {
        return -1.0f;
    }
    vso = ((float)DRV8703_SO_AdcRead(ch) / 4095.0f) * s_cfg[ch].adc_vref_v;
    /* I = (VSO - VIO) / (AV x RSENSE) */
    return (vso - s_cfg[ch].amp_offset_v) /
           (s_gain_table[(uint8_t)s_cfg[ch].gain_cs] * s_cfg[ch].sense_res_ohm);
}
