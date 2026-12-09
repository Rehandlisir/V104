/**
  ******************************************************************************
  * @file    vnf1048f.c
  * @brief   VNF1048F 智能高边开关控制器驱动 (实现文件)
  *
  * SPI 协议要点 (datasheet DS13084 Rev 8, 第6章):
  *   - 32bit 帧, CPOL=0 / CPHA=0, MSB first, SCK <= 8MHz
  *   - 帧结构: [命令字节: OC1 OC0 + A5..A0] + [24bit 数据: D23..D1 + 奇校验位D0]
  *   - 帧内应答: 首字节为全局状态字节 GSB, 随后 3 字节为寻址寄存器内容
  *   - 解锁序列 (GoToUnlocked, 两帧):
  *       帧1: 写 CR#3, UNLOCK=1
  *       帧2: 写 CR#1, EN=1 (GOSTBY=0)  -> 进入 Unlocked
  *   - HS_GATE 开关: Unlocked 态下写 CR#1 的 OUTCTL 位 (1=开, 0=关)
  *   - 看门狗: Unlocked 态须在 tWD 内翻转 CR#3.WD_TRIG, 否则自动进入 Locked
  *   - HWLO 引脚拉高后寄存器写入被硬件锁存禁止 (SR1.HWLO_ST=1)
  ******************************************************************************
  */
#include "vnf1048f.h"

/* ========================================================================== */
/*                              模块内部变量                                  */
/* ========================================================================== */
static SPI_HandleTypeDef hspi4;            /* SPI4 句柄 (本驱动独占, 全工程唯一) */
static uint8_t s_wd_trig = 0;              /* WD_TRIG 翻转状态缓存            */
static uint8_t s_unlocked = 0;             /* 当前解锁状态缓存                */
static uint8_t s_outctl   = 0;             /* HS 开关状态缓存 (OUTCTL)        */
/* 注: 本项目不使用低电流旁路, CR1.BYPASSCTL 恒写 0 */

/* 阈值查找表, 单位 mV (datasheet Table 15/16/17) */
const uint16_t VNF1048F_OVC_THR_MV[VNF1048F_OVC_THR_NUM] =
{
      6,   7,   9,  10,  12,  13,  14,  15,
     16,  17,  18,  19,  20,  22,  23,  25,
     27,  28,  30,  32,  34,  37,  39,  42,
     45,  48,  51,  54,  61,  70,  79,  89
};

const uint16_t VNF1048F_HSHT_THR_MV[VNF1048F_HSHT_THR_NUM] =
{
     20,  23,  26,  30,  35,  40,  46,  53,
     61,  70,  80,  92, 106, 121, 139, 160
};

const uint16_t VNF1048F_VDS_THR_MV[VNF1048F_VDS_THR_NUM] =
{
    300, 350, 400, 450, 500, 550, 600, 650,
    700, 750, 800, 850, 900, 950,1000,1050,
   1100,1150,1200,1250,1300,1350,1400,1450,
   1500,1550,1600,1650,1700,1750,1800
};

/* 注: NTC 阈值为 VNTC 电压 (mV), 档位 0 最冷(110.92mV), 档位 10 最热(37.5mV) */
const uint16_t VNF1048F_NTC_THR_MV[VNF1048F_NTC_THR_NUM] =
{
    111,  99,  88,  79,  70,  63,  57,  51,
     46,  41,  38,  38,  38,  38,  38,  38
};

/* 默认参数配置: 按项目需求修改 */
static const VNF1048F_Config_t s_default_cfg =
{
    .ovc_thr_idx  = 16u,                  /* 过流阈值 26.5mV            */
    .hsht_thr_idx = 12u,                  /* 硬短路阈值 105.6mV         */
    .vds_thr_idx  = 8u,                   /* MOS 去饱和阈值 700mV       */
    .ntc_thr_idx  = 5u,                   /* MOS 过温 NTC 阈值 63mV     */
    .t_nom        = 10u,                  /* 熔断标称时间 = b{10,1}=21s */
    .wd_time      = VNF1048F_WD_TIME_100MS,
    .dis_out_mode = 0u,
};

/* ========================================================================== */
/*                          内部工具函数                                      */
/* ========================================================================== */

/**
  * @brief  计算 24bit 数据字的奇校验位 (bit0)
  *         奇校验: 含校验位在内的 24bit 中 "1" 的个数为奇数
  */
static uint8_t vnf_odd_parity(uint32_t data)
{
    uint32_t v = data >> 1u;                    /* 校验覆盖 D23..D1 */
    v ^= v >> 16u;
    v ^= v >> 8u;
    v ^= v >> 4u;
    v ^= v >> 2u;
    v ^= v >> 1u;
    return ((v & 1u) == 0u) ? 1u : 0u;          /* D23..D1 偶数个1 -> 校验位=1 */
}

/**
  * @brief  校验从器件读回的 24bit 数据奇校验 (含 bit0), 返回 1 表示通过
  */
static uint8_t vnf_check_parity(uint32_t data)
{
    uint32_t v = data;
    v ^= v >> 16u;
    v ^= v >> 8u;
    v ^= v >> 4u;
    v ^= v >> 2u;
    v ^= v >> 1u;
    return (uint8_t)(v & 1u);
}

/**
  * @brief  执行一次完整 32bit ST-SPI 帧传输 (CS 拉低 -> 完整32时钟收发 -> CS 拉高)
  * @note   VNF1048F 帧长度必须是完整 32bit (CSN 低期间时钟数 != 32 会置 SPIE),
  *         且首字节应答为全局状态字节, 必须单次完成 32bit 收发, 不能分段。
  *         STM32G474 硬件 SPI 单帧最大 16bit, 不支持原生 32bit 移位,
  *         故采用 8bit DataSize 连续 burst 发送 4 字节实现 32bit 帧:
  *           (1) 4 字节通过单次 HAL_SPI_TransmitReceive 连续传输, SCLK 中间不停顿;
  *           (2) CSN 在 4 字节全部收发完成前全程保持低电平, 传输完成后才拉高。
  *         注意: 本函数内不要插入耗时操作; 若系统存在高频中断导致 HAL 轮询
  *         循环被长时间打断, 建议调用期间关闭相关中断或降低中断负载。
  * @param  cmd:    命令字节 (OC + 地址)
  * @param  txdata: 发送的 24bit 数据 (读/信息操作时为 0)
  * @param  rxdata: 收到的 24bit 数据 (可为 NULL)
  * @param  gsb:    收到的全局状态字节 (可为 NULL)
  */
static VNF1048F_Status_t vnf_transfer(uint8_t cmd, uint32_t txdata,
                                      uint32_t *rxdata, uint8_t *gsb)
{
    uint8_t tx[4], rx[4] = {0u, 0u, 0u, 0u};
    HAL_StatusTypeDef st;

    if (hspi4.Instance != SPI4)             /* 尚未初始化检查 */
    {
        return VNF1048F_ERR_PARAM;
    }

    /* 32bit 帧打包: 命令字节 + 24bit 数据, MSB first */
    tx[0] = cmd;
    tx[1] = (uint8_t)(txdata >> 16u);
    tx[2] = (uint8_t)(txdata >> 8u);
    tx[3] = (uint8_t)(txdata);

    /* (2) CSN 拉低, 在整个 32bit 帧收发期间保持为低 */
    HAL_GPIO_WritePin(VNF1048F_CS_PORT, VNF1048F_CS_PIN, GPIO_PIN_RESET);

    /* (1) 单次 HAL 调用连续 burst 收发 4 字节, SCLK 连续无间隙 */
    st = HAL_SPI_TransmitReceive(&hspi4, tx, rx, 4u, VNF1048F_SPI_TIMEOUT_MS);

    /* 4 字节全部收发完成后才拉高 CSN, 帧结束 */
    HAL_GPIO_WritePin(VNF1048F_CS_PORT, VNF1048F_CS_PIN, GPIO_PIN_SET);

    if (st != HAL_OK)
    {
        return VNF1048F_ERR_SPI;
    }

    if (gsb != NULL)
    {
        *gsb = rx[0];
    }
    if (rxdata != NULL)
    {
        *rxdata = ((uint32_t)rx[1] << 16u) | ((uint32_t)rx[2] << 8u) | (uint32_t)rx[3];
    }

    /* GSB bit5 SPIE: 器件报告 SPI 错误(帧长错/SDI卡死/校验错) */
    if (rx[0] & VNF1048F_GSB_SPIE)
    {
        return VNF1048F_ERR_SPIE;
    }

    return VNF1048F_OK;
}

/**
  * @brief  拼装待写控制寄存器数据字 (有效位 + WD_TRIG 镜像位 bit1 + 奇校验 bit0)
  */
static uint32_t vnf_make_cr_word(uint32_t field)
{
    uint32_t d = field | ((uint32_t)s_wd_trig << 1u);
    d |= vnf_odd_parity(d);
    return d;
}

/* ========================================================================== */
/*                        硬件初始化 (GPIO + SPI4)                            */
/* ========================================================================== */
void VNF1048F_MspInit(void)
{
    GPIO_InitTypeDef gpio = {0};

    /* GPIO / SPI 时钟 */
    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();
    __HAL_RCC_SPI4_CLK_ENABLE();

    /* CS 片选: 推挽输出, 默认高 (未选中) */
    gpio.Pin   = VNF1048F_CS_PIN;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(VNF1048F_CS_PORT, &gpio);
    HAL_GPIO_WritePin(VNF1048F_CS_PORT, VNF1048F_CS_PIN, GPIO_PIN_SET);

    /* SPI4 引脚: SCK/MISO/MOSI 复用推挽 (AF5) */
    gpio.Pin       = VNF1048F_SCK_PIN | VNF1048F_MISO_PIN | VNF1048F_MOSI_PIN;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_NOPULL;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = VNF1048F_SPI_AF;
    HAL_GPIO_Init(GPIOE, &gpio);

    /* PF13 DIAG: 故障开漏输出, MCU 配置为输入 + 上拉 */
    gpio.Pin  = VNF1048F_DIAG_PIN;
    gpio.Mode = GPIO_MODE_INPUT;
    gpio.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(VNF1048F_DIAG_PORT, &gpio);

    /* PF14 HWLO: MCU 推挽输出, 默认低 (不锁定寄存器) */
    gpio.Pin   = VNF1048F_HWLO_PIN;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(VNF1048F_HWLO_PORT, &gpio);
    HAL_GPIO_WritePin(VNF1048F_HWLO_PORT, VNF1048F_HWLO_PIN, GPIO_PIN_RESET);

    /* PD2 VC24_POWER_ON: 预充电开关, 推挽输出, 默认低 (不预充电) */
    __HAL_RCC_GPIOD_CLK_ENABLE();
    gpio.Pin  = VNF1048F_PRECHG_PIN;
    HAL_GPIO_Init(VNF1048F_PRECHG_PORT, &gpio);
    HAL_GPIO_WritePin(VNF1048F_PRECHG_PORT, VNF1048F_PRECHG_PIN, GPIO_PIN_RESET);
}

/**
  * @brief  SPI4 初始化 (内部): 主时钟 168MHz, 预分频 32 -> SCK = 5.25MHz
  * @note   8bit DataSize, 4 字节连续 burst 构成 32bit ST-SPI 帧
  */
static void VNF1048F_SPI4Init(void)
{
    __HAL_RCC_SPI4_CLK_ENABLE();

    hspi4.Instance               = SPI4;
    hspi4.Init.Mode              = SPI_MODE_MASTER;
    hspi4.Init.Direction         = SPI_DIRECTION_2LINES;      /* 全双工: 需读回 GSB/寄存器 */
    hspi4.Init.DataSize          = SPI_DATASIZE_8BIT;         /* 8bit x 4字节连续 burst = 32bit 帧 */
    hspi4.Init.CLKPolarity       = SPI_POLARITY_LOW;          /* CPOL = 0                  */
    hspi4.Init.CLKPhase          = SPI_PHASE_1EDGE;           /* CPHA = 0                  */
    hspi4.Init.NSS               = SPI_NSS_SOFT;              /* 软件控制 CS (PE11)        */
    hspi4.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_32;
    hspi4.Init.FirstBit          = SPI_FIRSTBIT_MSB;
    hspi4.Init.TIMode            = SPI_TIMODE_DISABLE;
    hspi4.Init.CRCCalculation    = SPI_CRCCALCULATION_DISABLE;

    if (HAL_SPI_Init(&hspi4) != HAL_OK)
    {
        /* 初始化失败: 后续 vnf_transfer 的 HAL 调用会返回错误,
         * 由 VNF1048F_Init -> vnf_core_init 的器件ID校验兜底报错 */
    }
}

/* ========================================================================== */
/*                        SPI 基础读写函数                                    */
/* ========================================================================== */

/**
  * @brief  写寄存器 (OC=00). 数据字 bit1=WD_TRIG 镜像, bit0=奇校验自动添加
  * @note   控制寄存器仅在 Unlocked 态可写; Standby/Locked/Wake-up 态写入无效
  */
VNF1048F_Status_t VNF1048F_WriteReg(uint8_t addr, uint32_t data)
{
    return vnf_transfer((uint8_t)(VNF1048F_OC_WRITE | (addr & 0x3Fu)),
                        vnf_make_cr_word(data), NULL, NULL);
}

/**
  * @brief  读寄存器 (OC=01), 并校验奇校验
  * @param  data: 读回的 24bit 数据 (含校验位)
  * @param  gsb:  全局状态字节 (可为 NULL)
  */
VNF1048F_Status_t VNF1048F_ReadReg(uint8_t addr, uint32_t *data, uint8_t *gsb)
{
    VNF1048F_Status_t s;
    uint8_t  gsb_local;
    uint32_t rd;

    s = vnf_transfer((uint8_t)(VNF1048F_OC_READ | (addr & 0x3Fu)), 0u, &rd, &gsb_local);
    if (s != VNF1048F_OK)
    {
        return s;
    }
    if (!vnf_check_parity(rd))
    {
        return VNF1048F_ERR_PARITY;
    }
    if (data != NULL)
    {
        *data = rd;
    }
    if (gsb != NULL)
    {
        *gsb = gsb_local;
    }
    return VNF1048F_OK;
}

/**
  * @brief  读并清状态寄存器 (OC=10): 发送数据中置 1 的位对应的锁存标志被清除
  */
VNF1048F_Status_t VNF1048F_ReadClearStatus(uint8_t addr, uint32_t clear_mask, uint32_t *data)
{
    uint32_t tx = (clear_mask & ~1uL) | vnf_odd_parity(clear_mask);
    return vnf_transfer((uint8_t)(VNF1048F_OC_RDCLEAR | (addr & 0x3Fu)), tx, data, NULL);
}

/**
  * @brief  清除所有状态寄存器 (OC=10, 地址 0x3F)
  */
VNF1048F_Status_t VNF1048F_ClearAllStatus(void)
{
    return vnf_transfer((uint8_t)(VNF1048F_OC_RDCLEAR | VNF1048F_ADDR_CLR_ALL), 0u, NULL, NULL);
}

/**
  * @brief  软复位: 所有控制寄存器恢复默认, 状态寄存器清零 (命令字节 0xFF)
  * @note   数据域不能全为 1, 否则被判为 SDI 卡死错误
  */
VNF1048F_Status_t VNF1048F_SoftwareReset(void)
{
    return vnf_transfer((uint8_t)(VNF1048F_OC_INFO | VNF1048F_ADDR_SW_RESET), 0u, NULL, NULL);
}

/**
  * @brief  读 ROM 器件信息 (OC=11)
  */
VNF1048F_Status_t VNF1048F_ReadDeviceInfo(uint8_t rom_addr, uint8_t *value, uint8_t *gsb)
{
    VNF1048F_Status_t s;
    uint32_t rd;

    s = vnf_transfer((uint8_t)(VNF1048F_OC_INFO | (rom_addr & 0x3Fu)), 0u, &rd, gsb);
    if (s != VNF1048F_OK)
    {
        return s;
    }
    if (value != NULL)
    {
        *value = (uint8_t)((rd >> 16u) & 0xFFu);
    }
    return VNF1048F_OK;
}

/* ========================================================================== */
/*                          模式控制                                          */
/* ========================================================================== */

/**
  * @brief  GoToUnlocked 两帧序列: 帧1 写 CR#3.UNLOCK=1, 帧2 写 CR#1.EN=1
  * @note   UNLOCK 位在下一有效帧后自动复位; EN 置位须紧跟其后
  */
VNF1048F_Status_t VNF1048F_GoToUnlocked(void)
{
    VNF1048F_Status_t s;
    uint32_t rd;

    /* 帧1: UNLOCK=1 (保持 WD_TIME/DIS_OUT_MODE/WD_TRIG 现有配置) */
    s = vnf_transfer((uint8_t)(VNF1048F_OC_WRITE | VNF1048F_REG_CR3),
                     vnf_make_cr_word(VNF1048F_CR3_UNLOCK), NULL, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }

    /* 帧2: EN=1, GOSTBY=0; OUTCTL/BYPASSCTL 用当前缓存值避免意外改变输出 */
    s = vnf_transfer((uint8_t)(VNF1048F_OC_WRITE | VNF1048F_REG_CR1),
                     vnf_make_cr_word(VNF1048F_CR1_EN |
                                      ((s_outctl != 0u) ? VNF1048F_CR1_OUTCTL : 0u)),
                     NULL, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }

    /* 回读 CR#1 确认 EN 已置位 (EN=0 说明未进入 Unlocked, 如 HWLO 锁定) */
    s = VNF1048F_ReadReg(VNF1048F_REG_CR1, &rd, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }
    if ((rd & VNF1048F_CR1_EN) == 0u)
    {
        s_unlocked = 0u;
        return VNF1048F_ERR_STATE;
    }

    s_unlocked = 1u;
    return VNF1048F_OK;
}

/**
  * @brief  回到 Locked 模式: EN=0 (Locked 态熔断保护全功能开启, OUTCTL 仍决定输出)
  */
VNF1048F_Status_t VNF1048F_GoToLocked(void)
{
    VNF1048F_Status_t s;

    /* 写 CR#1: EN=0 (EN 清零无需 UNLOCK), OUTCTL 保持, BYPASSCTL 恒为 0 */
    s = vnf_transfer((uint8_t)(VNF1048F_OC_WRITE | VNF1048F_REG_CR1),
                     vnf_make_cr_word((s_outctl != 0u) ? VNF1048F_CR1_OUTCTL : 0u),
                     NULL, NULL);
    if (s == VNF1048F_OK)
    {
        s_unlocked = 0u;
    }
    return s;
}

/* ========================================================================== */
/*                          参数配置                                          */
/* ========================================================================== */

/**
  * @brief  写入芯片参数配置 (CR#2 / CR#3), 内部先执行解锁序列
  * @note   配置后处于 Unlocked 态, 须周期调用 VNF1048F_RefreshWatchdog() 喂狗
  */
VNF1048F_Status_t VNF1048F_SetConfig(const VNF1048F_Config_t *cfg)
{
    VNF1048F_Status_t s;
    uint32_t cr2, cr3;

    if (cfg == NULL)
    {
        return VNF1048F_ERR_PARAM;
    }
    if ((cfg->ovc_thr_idx  >= VNF1048F_OVC_THR_NUM)  ||
        (cfg->hsht_thr_idx >= VNF1048F_HSHT_THR_NUM) ||
        (cfg->vds_thr_idx  >= VNF1048F_VDS_THR_NUM)  ||
        (cfg->ntc_thr_idx  >= VNF1048F_NTC_THR_NUM))
    {
        return VNF1048F_ERR_PARAM;
    }

    s = VNF1048F_GoToUnlocked();
    if (s != VNF1048F_OK)
    {
        return s;
    }

    /* CR#2: T_NOM | OVC_THR | HSHT_THR | VDS_THR */
    cr2 = ((uint32_t)cfg->t_nom        << VNF1048F_CR2_T_NOM_POS)    |
          ((uint32_t)cfg->ovc_thr_idx  << VNF1048F_CR2_OVC_THR_POS)  |
          ((uint32_t)cfg->hsht_thr_idx << VNF1048F_CR2_HSHT_THR_POS) |
          ((uint32_t)cfg->vds_thr_idx  << VNF1048F_CR2_VDS_THR_POS);
    s = vnf_transfer((uint8_t)(VNF1048F_OC_WRITE | VNF1048F_REG_CR2),
                     vnf_make_cr_word(cr2), NULL, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }

    /* CR#3: NTC_THR | WD_TIME | DIS_OUT_MODE (UNLOCK=0 已自动复位) */
    cr3 = ((uint32_t)cfg->ntc_thr_idx << VNF1048F_CR3_NTC_THR_POS)  |
          ((uint32_t)cfg->wd_time     << VNF1048F_CR3_WD_TIME_POS)  |
          ((cfg->dis_out_mode != 0u) ? VNF1048F_CR3_DIS_OUT_MODE : 0u);
    s = vnf_transfer((uint8_t)(VNF1048F_OC_WRITE | VNF1048F_REG_CR3),
                     vnf_make_cr_word(cr3), NULL, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }

    return VNF1048F_OK;
}

/**
  * @brief  设置 HS_GATE 状态 (CR#1.OUTCTL)
  * @note   仅从 Locked/Wake-up 进入 Unlocked 才需要 UNLOCK 两帧序列;
  *         已处于 Unlocked 态 (周期喂狗维持) 时, 翻转 OUTCTL 只需一帧直写
  *         CR#1。本函数优先走单帧快速路径; 若回读发现写未生效 (如看门狗超时
  *         已回 Locked), 自动回退到完整解锁序列重试。
  */
VNF1048F_Status_t VNF1048F_SetHsGate(uint8_t on)
{
    VNF1048F_Status_t s;
    uint32_t field, rd;
    uint32_t exp;

    s_outctl = (on != 0u) ? 1u : 0u;
    exp      = VNF1048F_CR1_EN |
               ((s_outctl != 0u) ? VNF1048F_CR1_OUTCTL : 0u);
    field    = exp;

    /* 快速路径: 已处于 Unlocked 态, 单帧直写 CR#1 */
    if (s_unlocked != 0u)
    {
        s = vnf_transfer((uint8_t)(VNF1048F_OC_WRITE | VNF1048F_REG_CR1),
                         vnf_make_cr_word(field), NULL, NULL);
        if (s == VNF1048F_OK)
        {
            s = VNF1048F_ReadReg(VNF1048F_REG_CR1, &rd, NULL);
            if ((s == VNF1048F_OK) && ((rd & exp) == exp))
            {
                return VNF1048F_OK;     /* 单帧完成开关, 无需重复解锁 */
            }
        }
        s_unlocked = 0u;                /* 快速路径失败, 走完整解锁序列 */
    }

    /* ---- 完整解锁序列 (Locked/Wake-up 态或快速路径失败时) ---- */
    /* 帧1: CR#3.UNLOCK=1 */
    s = vnf_transfer((uint8_t)(VNF1048F_OC_WRITE | VNF1048F_REG_CR3),
                     vnf_make_cr_word(VNF1048F_CR3_UNLOCK), NULL, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }
    /* 帧2: CR#1.EN=1 + OUTCTL */
    s = vnf_transfer((uint8_t)(VNF1048F_OC_WRITE | VNF1048F_REG_CR1),
                     vnf_make_cr_word(field), NULL, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }

    /* 回读校验 EN/OUTCTL 已生效 */
    s = VNF1048F_ReadReg(VNF1048F_REG_CR1, &rd, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }
    if ((rd & exp) != exp)
    {
        s_unlocked = 0u;
        return VNF1048F_ERR_STATE;      /* 如 HWLO 锁定 / 解锁序列未生效 */
    }

    s_unlocked = 1u;
    return VNF1048F_OK;
}

VNF1048F_Status_t VNF1048F_HsGateOn(void)  { return VNF1048F_SetHsGate(1u); }
VNF1048F_Status_t VNF1048F_HsGateOff(void) { return VNF1048F_SetHsGate(0u); }

/**
  * @brief  查询 HS 驱动器实际状态 (SR#1.OUTST, 1=已导通)
  */
VNF1048F_Status_t VNF1048F_GetHsGateStatus(uint8_t *on)
{
    VNF1048F_Status_t s;
    uint32_t rd;

    if (on == NULL)
    {
        return VNF1048F_ERR_PARAM;
    }
    s = VNF1048F_ReadReg(VNF1048F_REG_SR1, &rd, NULL);
    if (s == VNF1048F_OK)
    {
        *on = (rd & VNF1048F_SR1_OUTST) ? 1u : 0u;
    }
    return s;
}

/* ========================================================================== */
/*                          看门狗                                            */
/* ========================================================================== */

/**
  * @brief  喂看门狗: 翻转 CR#3.WD_TRIG. Unlocked 态须在 tWD (50~200ms) 内调用
  * @note   建议定时器中断或主循环周期调用, 周期取 wd_time 的一半以下
  */
VNF1048F_Status_t VNF1048F_RefreshWatchdog(void)
{
    VNF1048F_Status_t s;
    uint32_t rd;

    s_wd_trig ^= 1u;    /* 翻转触发位 */

    /* 重写 CR#3: 保留 NTC_THR/WD_TIME (UNLOCK 只写 0), WD_TRIG 为新翻转值 */
    s = vnf_transfer((uint8_t)(VNF1048F_OC_WRITE | VNF1048F_REG_CR3),
                     vnf_make_cr_word(0u), NULL, NULL);
    if (s != VNF1048F_OK)
    {
        s_unlocked = 0u;    /* 喂狗失败, 器件可能在 tWD 后进入 Locked */
        return s;
    }

    /* 回读确认 WD_TRIG 已翻转成功 (失败说明可能被 HWLO 锁定/已回 Locked) */
    s = VNF1048F_ReadReg(VNF1048F_REG_CR3, &rd, NULL);
    if (s == VNF1048F_OK)
    {
        uint8_t mirror = (rd & VNF1048F_CR3_WD_TRIG) ? 1u : 0u;
        if (mirror != s_wd_trig)
        {
            s_unlocked = 0u;
            return VNF1048F_ERR_STATE;
        }
    }
    return s;
}

/* ========================================================================== */
/*                          诊断 / 辅助                                       */
/* ========================================================================== */

VNF1048F_Status_t VNF1048F_ReadSR1(uint32_t *sr1)
{
    return VNF1048F_ReadReg(VNF1048F_REG_SR1, sr1, NULL);
}

/**
  * @brief  读取并解析 SR#1 + GSB, 识别具体故障类型 (读操作, 不清除锁存标志)
  * @param  info: 故障信息输出结构体
  * @note   可周期调用实时监测; 故障处理流程:
  *         1) GetFaultInfo() 定位故障  2) 排除根因 (过载/短路/过温等)
  *         3) ClearLatchedFaults() 清锁存位重新武装
  */
VNF1048F_Status_t VNF1048F_GetFaultInfo(VNF1048F_FaultInfo_t *info)
{
    VNF1048F_Status_t s;
    uint32_t rd;
    uint8_t  gsb;

    if (info == NULL)
    {
        return VNF1048F_ERR_PARAM;
    }

    info->sr1 = 0u;
    info->gsb = 0u;
    info->fault_active = 0u;

    s = VNF1048F_ReadReg(VNF1048F_REG_SR1, &rd, &gsb);
    if (s != VNF1048F_OK)
    {
        return s;                       /* SPI 错误 / 数据校验失败 */
    }

    info->sr1 = rd;
    info->gsb = gsb;

    /* ---- 锁存型故障 (R/C 位, 读清后才能复位重新武装) ---- */
    info->hard_short    = ((rd & VNF1048F_SR1_HSHT)          != 0u) ? 1u : 0u;
    info->desat         = ((rd & VNF1048F_SR1_VDS_MAX)       != 0u) ? 1u : 0u;
    info->fuse_latch    = ((rd & VNF1048F_SR1_FUSE_LATCH)    != 0u) ? 1u : 0u;
    info->mos_overtemp  = ((rd & VNF1048F_SR1_NTC_OVT)       != 0u) ? 1u : 0u;
    info->vgs_low       = ((rd & VNF1048F_SR1_VGS_LOW)       != 0u) ? 1u : 0u;
    info->wd_fail       = ((rd & VNF1048F_SR1_WD_FAIL)       != 0u) ? 1u : 0u;
    info->bypass_sat    = ((rd & VNF1048F_SR1_BYPASS_SAT)    != 0u) ? 1u : 0u;
    info->dis_out_fault = ((rd & VNF1048F_SR1_DIS_OUT_FAULT) != 0u) ? 1u : 0u;

    /* ---- 实时状态位 ---- */
    info->ovc_now       = ((rd & VNF1048F_SR1_OVC)     != 0u) ? 1u : 0u;
    info->dev_overtemp  = ((rd & VNF1048F_SR1_DEV_OVT)  != 0u) ? 1u : 0u;
    info->vs_uv         = ((rd & VNF1048F_SR1_VS_UV)    != 0u) ? 1u : 0u;
    info->cp_low        = ((rd & VNF1048F_SR1_CP_LOW)   != 0u) ? 1u : 0u;

    /* ---- 模式 / 器件状态 ---- */
    info->locked_mode   = ((rd & VNF1048F_SR1_LOCKEDM) != 0u) ? 1u : 0u;
    info->wakeup_mode   = ((rd & VNF1048F_SR1_WAKEUPM) != 0u) ? 1u : 0u;
    info->hwlo_locked   = ((rd & VNF1048F_SR1_HWLO_ST) != 0u) ? 1u : 0u;
    info->out_on        = ((rd & VNF1048F_SR1_OUTST)   != 0u) ? 1u : 0u;

    /* ---- GSB 全局异常 ---- */
    info->dev_err       = ((gsb & VNF1048F_GSB_DE)     != 0u) ? 1u : 0u;
    info->fail_safe     = ((gsb & VNF1048F_GSB_FS)     != 0u) ? 1u : 0u;
    info->diag_evt      = ((gsb & VNF1048F_GSB_DIAGS)  != 0u) ? 1u : 0u;
    info->spie          = ((gsb & VNF1048F_GSB_SPIE)   != 0u) ? 1u : 0u;

    /* 综合判定: 任一故障/异常 */
    if (((rd & (VNF1048F_SR1_LATCHED_MASK | VNF1048F_SR1_OVC |
                VNF1048F_SR1_DEV_OVT | VNF1048F_SR1_VS_UV |
                VNF1048F_SR1_CP_LOW))       != 0u) ||
        ((gsb & (VNF1048F_GSB_DE | VNF1048F_GSB_FS |
                 VNF1048F_GSB_DIAGS))       != 0u))
    {
        info->fault_active = 1u;
    }

    return VNF1048F_OK;
}

/**
  * @brief  读取 SR#2/3/4 实时测量数据 (电流/结温/NTC/输出电压/VDS)
  * @param  msr: 测量数据输出结构体
  * @note   换算依据 datasheet:
  *           CURR_SENSE 13bit 0~160mV -> 压降 = raw*160/8191 mV
  *             (电流 = 压降/外部分流电阻值, 由硬件确定)
  *           TJ_ADC[9:0] = (TJ+72)*1023/222 -> TJ = ADC*222/1023 - 72 (°C)
  *           VOUT_ADC[9:0] = VOUT/61.2*1024 -> VOUT = ADC*61.2/1024 (V)
  *           NTC/VDS 满量程与外部分压有关, 仅返回原始值
  */
VNF1048F_Status_t VNF1048F_GetMeasure(VNF1048F_Measure_t *msr)
{
    VNF1048F_Status_t s;
    uint32_t rd, raw;

    if (msr == NULL)
    {
        return VNF1048F_ERR_PARAM;
    }
    msr->curr_mv = 0u;
    msr->tj_degc_x10 = 0u;
    msr->ntc_raw = 0u;
    msr->vout_mv = 0u;
    msr->vds_raw = 0u;

    /* SR#2: 电流检测, CURR_SENSE[14:2] 13bit, 满量程 160mV */
    s = VNF1048F_ReadReg(VNF1048F_REG_SR2, &rd, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }
    raw = (rd & VNF1048F_SR2_CURR_MASK) >> 2u;
    msr->curr_mv = (raw * 160u) / 8191u;        /* 0~160mV */

    /* SR#3: 结温 TJ[22:13] 10bit + NTC[11:2] 10bit */
    s = VNF1048F_ReadReg(VNF1048F_REG_SR3, &rd, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }
    raw = (rd & VNF1048F_SR3_TJ_MASK) >> 13u;
    /* TJ = ADC*222/1023 - 72, 输出 0.1°C 分辨率 */
    msr->tj_degc_x10 = ((raw * 2220u) / 1023u) - 720u;
    msr->ntc_raw = (rd & VNF1048F_SR3_NTC_MASK) >> 2u;

    /* SR#4: VDS[22:13] 10bit + VOUT[11:2] 10bit */
    s = VNF1048F_ReadReg(VNF1048F_REG_SR4, &rd, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }
    msr->vds_raw = (rd & VNF1048F_SR4_VDS_MASK) >> 13u;
    raw = (rd & VNF1048F_SR4_VOUT_MASK) >> 2u;
    msr->vout_mv = (raw * 61200u) / 1024u;      /* VOUT = ADC*61.2/1024 V */

    return VNF1048F_OK;
}

/**
  * @brief  查询驱动内部缓存的解锁状态 (1=Unlocked, 0=Locked/未知)
  * @note   该值为缓存: 喂狗失败/解锁回读失败后置 0
  */
uint8_t VNF1048F_IsUnlocked(void)
{
    return s_unlocked;
}

/**
  * @brief  清除 SR#1 中所有锁存故障, 重新武装 MOSFET/旁路开关
  */
VNF1048F_Status_t VNF1048F_ClearLatchedFaults(void)
{
    return VNF1048F_ReadClearStatus(VNF1048F_REG_SR1, VNF1048F_SR1_LATCHED_MASK, NULL);
}

/**
  * @brief  读 PF13 (DIAG) 电平: 0 = 器件报告唤醒/诊断/器件错误
  */
uint8_t VNF1048F_GetDiagPinLevel(void)
{
    return (HAL_GPIO_ReadPin(VNF1048F_DIAG_PORT, VNF1048F_DIAG_PIN) == GPIO_PIN_SET) ? 1u : 0u;
}

/**
  * @brief  控制 PF14 (HWLO): 拉高后器件寄存器写入被硬件锁存禁止
  * @param  level: 1 = 锁定 (禁止写控制寄存器), 0 = 解除
  */
void VNF1048F_SetHwloPin(uint8_t level)
{
    HAL_GPIO_WritePin(VNF1048F_HWLO_PORT, VNF1048F_HWLO_PIN,
                      (level != 0u) ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/* ========================================================================== */
/*                        阈值档位查找 (最近值)                               */
/* ========================================================================== */
static uint8_t vnf_find_index(const uint16_t *tbl, uint8_t n, uint16_t mv)
{
    uint8_t  i, best = 0u;
    uint16_t diff, min_diff = 0xFFFFu;

    for (i = 0u; i < n; i++)
    {
        diff = (tbl[i] >= mv) ? (uint16_t)(tbl[i] - mv) : (uint16_t)(mv - tbl[i]);
        if (diff < min_diff)
        {
            min_diff = diff;
            best = i;
        }
    }
    return best;
}

uint8_t VNF1048F_FindOvcIndex(uint16_t mv)  { return vnf_find_index(VNF1048F_OVC_THR_MV,  VNF1048F_OVC_THR_NUM,  mv); }
uint8_t VNF1048F_FindHshtIndex(uint16_t mv) { return vnf_find_index(VNF1048F_HSHT_THR_MV, VNF1048F_HSHT_THR_NUM, mv); }
uint8_t VNF1048F_FindVdsIndex(uint16_t mv)  { return vnf_find_index(VNF1048F_VDS_THR_MV,  VNF1048F_VDS_THR_NUM,  mv); }
uint8_t VNF1048F_FindNtcIndex(uint16_t mv)  { return vnf_find_index(VNF1048F_NTC_THR_MV,  VNF1048F_NTC_THR_NUM,  mv); }

/* ========================================================================== */
/*                          初始化                                            */
/* ========================================================================== */

/**
  * @brief  核心初始化 (内部): 复位 -> 校验ID -> 清状态 -> 写默认参数 -> HS 关断
  * @param  hspi: SPI 句柄
  */
static VNF1048F_Status_t vnf_core_init(void)
{
    VNF1048F_Status_t s;
    uint8_t family = 0u;

    s_wd_trig  = 0u;
    s_unlocked = 0u;

    /* 1. 软复位: 寄存器恢复默认, 状态清零 */
    s = VNF1048F_SoftwareReset();
    if (s != VNF1048F_OK)
    {
        return s;
    }
    HAL_Delay(1u);

    /* 2. 校验器件 ID (ROM 0x01 = 器件家族码, 应为 0x01) */
    s = VNF1048F_ReadDeviceInfo(VNF1048F_ROM_FAMILY, &family, NULL);
    if (s != VNF1048F_OK)
    {
        return s;
    }
    if (family != 0x01u)
    {
        return VNF1048F_ERR_VERIFY;
    }

    /* 3. 清除上电产生的状态标志 (含 BYPASS_SAT 等) */
    s = VNF1048F_ClearAllStatus();
    if (s != VNF1048F_OK)
    {
        return s;
    }

    /* 4. 写入默认参数配置 (内部含解锁序列), 此后处于 Unlocked 态 */
    s = VNF1048F_SetConfig(&s_default_cfg);
    if (s != VNF1048F_OK)
    {
        return s;
    }

    /* 5. 显式关闭 HS_GATE 和旁路: 写 CR#1 = EN=1, OUTCTL=0, BYPASSCTL=0,
     *    并回读校验。本项目不使用旁路, 初始化后旁路保持关断。 */
    s = VNF1048F_SetHsGate(0u);
    return s;
}

/* ========================================================================== */
/*                  应用层封装 (时间片轮询调度接口)                            */
/* ========================================================================== */

static uint8_t s_wd_div = 0u;   /* 10ms 任务分频计数: 5 次 = 50ms 喂一次狗 */

static VNF1048F_Status_t vnf_power_on_sequence(void);   /* 上电时序, 定义见文件末尾 */

/**
  * @brief  一键初始化 + 上电时序 (空参, 阻塞式)
  * @note   SPI4 主时钟 168MHz/32 = 5.25MHz。
  *         流程: SPI/GPIO 初始化 -> 芯片复位/校验ID/参数配置 -> 预充电 ->
  *         HS 导通 -> 关预充电 -> VC24 电压验证。
  * @retval VNF1048F_OK = 上电成功, HS_GATE 此后一直保持导通;
  *         其他 = 失败 (HS 关断+预充电关断, 可用 GetFaultInfo 定位)。
  *         注意: 上电成功后必须周期调用 VNF1048F_Task10ms() 喂狗维持 Unlocked,
  *         否则芯片超时回 Locked 会切断输出; 故障关断由芯片保护硬件完成。
  */
VNF1048F_Status_t VNF1048F_Init(void)
{
    VNF1048F_Status_t s;

    VNF1048F_MspInit();                 /* GPIO/时钟 (PE11~14, PF13/14, PD2) */
    VNF1048F_SPI4Init();                /* SPI4: 8bit, CPOL=0, CPHA=0, 5.25MHz */

    /* 软复位 -> 校验器件ID -> 清状态 -> 写默认参数 -> HS 关断 (带回读校验) */
    s = vnf_core_init();
    if (s != VNF1048F_OK)
    {
        return s;
    }

    /* 上电时序: 预充电 -> HS 导通 -> 关预充电 -> 验证, 成功后 HS 保持导通 */
    return vnf_power_on_sequence();
}

/**
  * @brief  10ms 喂狗任务: 时间片调度, 每 10ms 调用一次
  * @note   内部 5 分频 -> 每 50ms 翻转 WD_TRIG (< wd_time 默认 100ms)。
  *         喂狗失败时驱动缓存自动标记 Locked, 下次 HS 开关会自动重新解锁;
  *         若喂狗连续失败请检查 SPI 通信与 HWLO 引脚电平 (HWLO 必须为低)。
  */
void VNF1048F_Task10ms(void)
{
    if (++s_wd_div >= 5u)
    {
        s_wd_div = 0u;
        (void)VNF1048F_RefreshWatchdog();
    }
}

/**
  * @brief  故障监测任务: 逐位解析 SR#1 + GSB, 识别具体故障类型
  * @note   时间片调度调用 (建议与 Task10ms 同节拍或更低频率)。
  *         读操作不清除锁存标志; 锁存型故障触发时自动关断输出并清锁存位
  *         重新武装 (生产环境建议先排查根因或按故障类型决定是否重合闸)。
  *         需要日志时可直接检查 flt 各字段或 flt.sr1/flt.gsb 原始值。
  */
void VNF1048F_FaultTask(void)
{
    VNF1048F_FaultInfo_t flt;

    if (VNF1048F_GetFaultInfo(&flt) != VNF1048F_OK)
    {
        return;                                 /* SPI 异常, 下个调度周期重试 */
    }
    if (flt.fault_active == 0u)
    {
        return;                                 /* 无故障 */
    }

    /* 锁存型故障: 关断输出 -> 清锁存位重新武装。
     * 实时型故障 (ovc_now/dev_overtemp/vs_uv/cp_low) 由硬件自处理,
     * 上报/记录可在 flt 各字段上扩展。 */
    if ((flt.hard_short || flt.desat || flt.fuse_latch ||
         flt.mos_overtemp || flt.vgs_low || flt.wd_fail) != 0u)
    {
        (void)VNF1048F_HsGateOff();
        (void)VNF1048F_ClearLatchedFaults();
    }
}

/* ========================================================================== */
/*                硬件电源上电时序 (阻塞式, 初始化内一次完成)                  */
/* ========================================================================== */
/*
 * 时序:
 *   1. PD2 = 1 (VC24_POWER_ON): 2A 限流路径给 C20~C23 等输出电容预充电
 *   2. 每 10ms 读 VC24 (GetMeasure 的 VOUT ADC), >= 22V 判定充满,
 *      超时 300ms 判失败 (电容未充满直接开主 MOS 会因浪涌触发 HSHT/FUSE 锁断)
 *   3. VNF1048F_HsGateOn(): 开主 MOS (寄存器回读校验)
 *   4. 保持预充电 10ms, 与主 MOS 短暂并联 (make-before-break, 防输出跌落)
 *   5. PD2 = 0 关预充电, 等 10ms 放电观察窗口
 *   6. 验证: 预充电已关断, 只有主 MOS 真正导通才能维持 VC24 >= 22V;
 *      同时要求 OUTST=1 且无锁存故障
 *   失败回退: HS 关断 + 预充电关断 (锁存故障不清除, 供 GetFaultInfo 定位)
 *   成功后: HS 一直保持导通, 由 Task10ms() 喂狗维持 Unlocked 态;
 *           此后仅当芯片自身保护故障时才关断输出
 */

/**
  * @brief  阻塞式上电时序 (内部, 由 VNF1048F_Init 调用)
  * @retval VNF1048F_OK = 上电成功且验证通过; 其他 = 失败 (已回退安全态)
  */
static VNF1048F_Status_t vnf_power_on_sequence(void)
{
    VNF1048F_Measure_t   msr;
    VNF1048F_FaultInfo_t flt;
    VNF1048F_Status_t    s = VNF1048F_OK;
    uint16_t waited = 0u;

    /* 1. 开预充电 */
    HAL_GPIO_WritePin(VNF1048F_PRECHG_PORT, VNF1048F_PRECHG_PIN, GPIO_PIN_SET);

    /* 2. 等 VC24 充到门限 (10ms 轮询, 超时退出)。
     *    注意: 解锁发生在 vnf_core_init 的 SetConfig 中, 此后看门狗已开始计时
     *    (tWD=100ms), 而预充电最长 300ms, 因此每拍轮询必须顺带喂狗,
     *    否则芯片回 Locked 且 WD_FAIL 锁存 (不清除则无法重新解锁), 上电必失败 */
    while (waited < VNF1048F_PRECHG_TIMEOUT_MS)
    {
        (void)VNF1048F_RefreshWatchdog();   /* 轮询间隙喂狗 (10ms << 100ms) */
        if ((VNF1048F_GetMeasure(&msr) == VNF1048F_OK) &&
            (msr.vout_mv >= VNF1048F_PRECHG_READY_MV))
        {
            break;                          /* 电容已充满 */
        }
        HAL_Delay(10u);
        waited += 10u;
    }
    if (waited >= VNF1048F_PRECHG_TIMEOUT_MS)
    {
        s = VNF1048F_ERR_STATE;             /* 预充电超时 */
    }

    /* 3. 开主 MOS (寄存器写 + 回读校验) */
    if (s == VNF1048F_OK)
    {
        s = VNF1048F_HsGateOn();
    }

    if (s == VNF1048F_OK)
    {
        /* 4. 重叠期: 主 MOS 与预充电并联 10ms */
        HAL_Delay(VNF1048F_OVERLAP_MS);

        /* 5. 关预充电, 进入放电观察窗口 */
        HAL_GPIO_WritePin(VNF1048F_PRECHG_PORT, VNF1048F_PRECHG_PIN, GPIO_PIN_RESET);
        HAL_Delay(VNF1048F_VERIFY_DELAY_MS);

        /* 6. 验证: 预充电关断后 VC24 仍 >= 22V 且驱动级导通、无锁存故障 */
        if ((VNF1048F_GetMeasure(&msr) == VNF1048F_OK)   &&
            (VNF1048F_GetFaultInfo(&flt) == VNF1048F_OK) &&
            (msr.vout_mv >= VNF1048F_PRECHG_READY_MV)    &&
            (flt.out_on != 0u) &&
            ((flt.hard_short || flt.desat || flt.fuse_latch ||
              flt.mos_overtemp || flt.vgs_low) == 0u))
        {
            return VNF1048F_OK;             /* 上电成功, HS 保持导通 */
        }
        s = VNF1048F_ERR_STATE;             /* 验证失败 */
    }

    /* 失败回退: HS 关断 + 预充电关断 */
    (void)VNF1048F_HsGateOff();
    HAL_GPIO_WritePin(VNF1048F_PRECHG_PORT, VNF1048F_PRECHG_PIN, GPIO_PIN_RESET);
    return s;
}
