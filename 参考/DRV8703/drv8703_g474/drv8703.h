/**
 * @file    drv8703.h
 * @brief   DRV8703-Q1 单路 H 桥栅极驱动器 SPI 驱动 (STM32G474 / HAL)
 *
 * 硬件连接 (4 路推杆, 共用一路 SPI2, 通过独立片选访问):
 *   SPI2:  PB13=CLK, PB15=MOSI(SDI), PB14=MISO(SDO, 需外部上拉, GPIO 配置为上拉)
 *   片选:  PB12=CS1, PD10=CS2, PD9=CS3, PD8=CS4          (低有效)
 *   nSLEEP:PC14(1), PF3(2), PF8(3), PF2(4)               (高 = 唤醒)
 *   nFAULT:PC15(1), PF4(2), PF9(3), PF10(4)              (低 = 故障, 开漏需上拉)
 *   nWDFLT:PC13(1), PF5(2), PF7(3), PB0(4)               (低 = 看门狗故障, 开漏需上拉)
 *
 * SPI 时序 (数据手册 6.5.1.1):
 *   CPOL=0, CPHA=1  ->  STM32 HAL: SPI_POLARITY_LOW + SPI_PHASE_2EDGE  (SPI Mode 1)
 *   16-bit 字, MSB 先行, SCLK 空闲必须为低
 *   SDI 帧:  [W15][A14..A11][X10..X8][D7..D0]
 *   SDO 帧:  [X15..X8][D7..D0]  (低 8 位为寄存器数据)
 *
 * 工作模式: 标准 PWM 接口 (MODE 引脚 = Hi-Z, 数据手册表 6-5)
 *   本驱动仅负责 SPI 配置、故障监测、看门狗和电流采样;
 *   IN1/IN2 的 PWM 驱动由用户在外部自行实现 (定时器 PWM 输出)。
 *   0x02 寄存器的 IN1/PH、IN2/EN 位保持 0, 与 IN1/IN2 引脚逻辑"或"不影响外部控制。
 *
 * 注意: SPI 设置在退出睡眠/UVLO 后复位, 每次唤醒后必须重新执行
 *       DRV8703_InitChannel() 重新写配置。
 */
#ifndef DRV8703_H
#define DRV8703_H

#include "stm32g4xx_hal.h"
#include <stdint.h>

/* ============================ 通道数量 ============================ */
#define DRV8703_NUM_CHANNELS    4u

/* ============================ SPI 参数 ============================ */
#define DRV8703_SPI_TIMEOUT_MS  10u
#define DRV8703_T_WAKEUP_MS     2u      /* nSLEEP 拉高后到输出可用 t(wu)=1ms, 取 2ms 裕量 */
#define DRV8703_CS_GAP_US       2u      /* 两帧之间 nSCS 高电平时间 t(HI_SCS), 取裕量 */

/* ============================ 寄存器地址 ============================ */
#define DRV8703_REG_FAULT_STATUS    0x00u  /* FAULT 状态 (R)  : 读该地址同时复位看门狗 */
#define DRV8703_REG_VDS_GDF_STATUS  0x01u  /* VDS/GDF 状态 (R) */
#define DRV8703_REG_MAIN_CTRL       0x02u  /* 主控制 (R/W)    : LOCK / IN1 / IN2 / CLR_FLT */
#define DRV8703_REG_IDRIVE_WD       0x03u  /* IDRIVE/WD (R/W) */
#define DRV8703_REG_VDS_CTRL        0x04u  /* VDS 控制 (R/W) */
#define DRV8703_REG_CONFIG          0x05u  /* 配置控制 (R/W) */

/* ---- 0x00 FAULT 状态 ---- */
#define DRV8703_FAULT_FLT       (1u << 7)   /* 综合故障标志 */
#define DRV8703_FAULT_WDFLT     (1u << 6)   /* 看门狗故障 */
#define DRV8703_FAULT_GDF       (1u << 5)   /* 栅极驱动故障 */
#define DRV8703_FAULT_OCP       (1u << 4)   /* FET 过流 (VDS 监测) */
#define DRV8703_FAULT_VM_UVFL   (1u << 3)   /* VM 欠压 */
#define DRV8703_FAULT_VCP_UVFL  (1u << 2)   /* 电荷泵欠压 */
#define DRV8703_FAULT_OTSD      (1u << 1)   /* 过热关断 */
#define DRV8703_FAULT_OTW       (1u << 0)   /* 过热警告 */

/* ---- 0x01 VDS/GDF 状态 ---- */
#define DRV8703_VDS_H2_GDF      (1u << 7)
#define DRV8703_VDS_L2_GDF      (1u << 6)
#define DRV8703_VDS_H1_GDF      (1u << 5)
#define DRV8703_VDS_L1_GDF      (1u << 4)
#define DRV8703_VDS_H2_VDS      (1u << 3)
#define DRV8703_VDS_L2_VDS      (1u << 2)
#define DRV8703_VDS_H1_VDS      (1u << 1)
#define DRV8703_VDS_L1_VDS      (1u << 0)

/* ---- 0x02 主控制 ---- */
#define DRV8703_LOCK_UNLOCK     (0x03u << 3) /* 写 011b 解锁全部寄存器 */
#define DRV8703_LOCK_LOCKED     (0x06u << 3) /* 写 110b 锁定 (除 0x02 外) */
#define DRV8703_CTRL_IN1        (1u << 2)    /* IN1/PH (与引脚"或") */
#define DRV8703_CTRL_IN2        (1u << 1)    /* IN2/EN (与引脚"或") */
#define DRV8703_CTRL_CLR_FLT    (1u << 0)    /* 写 1 清除故障位 */

/* ---- 0x03 IDRIVE/WD ---- */
/* TDEAD [7:6] 死区时间 */
typedef enum {
    DRV8703_TDEAD_120NS = 0x00u,
    DRV8703_TDEAD_240NS = 0x01u << 6,
    DRV8703_TDEAD_480NS = 0x02u << 6,
    DRV8703_TDEAD_960NS = 0x03u << 6,
} DRV8703_Tdead_t;

/* WD_DLY [4:3] 看门狗超时 */
typedef enum {
    DRV8703_WD_DLY_10MS  = 0x00u,
    DRV8703_WD_DLY_20MS  = 0x01u << 3,
    DRV8703_WD_DLY_50MS  = 0x02u << 3,
    DRV8703_WD_DLY_100MS = 0x03u << 3,
} DRV8703_WdDelay_t;

#define DRV8703_WD_EN           (1u << 5)

/* IDRIVE [2:0] 峰值源电流@VM=13.5V (灌电流约为源电流 2 倍) */
typedef enum {
    DRV8703_IDRIVE_10MA  = 0x00u,  /*  10mA src /  20mA snk */
    DRV8703_IDRIVE_20MA  = 0x01u,  /*  20mA src /  40mA snk */
    DRV8703_IDRIVE_50MA  = 0x02u,  /*  50mA src /  95mA snk */
    DRV8703_IDRIVE_70MA  = 0x03u,  /*  70mA src / 125mA snk */
    DRV8703_IDRIVE_105MA = 0x04u,  /* 105mA src / 180mA snk */
    DRV8703_IDRIVE_155MA = 0x05u,  /* 155mA src / 260mA snk */
    DRV8703_IDRIVE_210MA = 0x06u,  /* 210mA src / 350mA snk */
    DRV8703_IDRIVE_260MA = 0x07u,  /* 260mA src / 430mA snk */
} DRV8703_Idrive_t;

/* ---- 0x04 VDS 控制 ---- */
#define DRV8703_SO_LIM_3V6      (1u << 7)   /* SO 输出限幅 3.6V */

/* VDS [6:4] OCP 阈值 */
typedef enum {
    DRV8703_VDS_OCP_060MV  = 0x00u << 4,
    DRV8703_VDS_OCP_145MV  = 0x01u << 4,
    DRV8703_VDS_OCP_170MV  = 0x02u << 4,
    DRV8703_VDS_OCP_200MV  = 0x03u << 4,
    DRV8703_VDS_OCP_120MV  = 0x04u << 4,
    DRV8703_VDS_OCP_240MV  = 0x05u << 4,
    DRV8703_VDS_OCP_480MV  = 0x06u << 4,
    DRV8703_VDS_OCP_960MV  = 0x07u << 4,
} DRV8703_VdsLevel_t;

#define DRV8703_DIS_H2_VDS      (1u << 3)
#define DRV8703_DIS_L2_VDS      (1u << 2)
#define DRV8703_DIS_H1_VDS      (1u << 1)
#define DRV8703_DIS_L1_VDS      (1u << 0)

/* ---- 0x05 配置控制 ---- */
/* TOFF [7:6] 电流斩波关断时间 */
typedef enum {
    DRV8703_TOFF_25US  = 0x00u,
    DRV8703_TOFF_50US  = 0x01u << 6,
    DRV8703_TOFF_100US = 0x02u << 6,
    DRV8703_TOFF_200US = 0x03u << 6,
} DRV8703_Toff_t;

#define DRV8703_CHOP_DISABLE    (1u << 5)   /* CHOP_IDS=1 禁用电流调节 */

/* VREF_SCL [4:3] VREF 缩放 */
typedef enum {
    DRV8703_VREF_SCL_100 = 0x00u,
    DRV8703_VREF_SCL_75  = 0x01u << 3,
    DRV8703_VREF_SCL_50  = 0x02u << 3,
    DRV8703_VREF_SCL_25  = 0x03u << 3,
} DRV8703_VrefScale_t;

#define DRV8703_SH_EN           (1u << 2)   /* SO 采样保持 (制动期间 SO 输出 Hi-Z 保持) */

/* GAIN_CS [1:0] 电流采样放大器增益 */
typedef enum {
    DRV8703_GAIN_10VV    = 0x00u,
    DRV8703_GAIN_19_8VV  = 0x01u,
    DRV8703_GAIN_39_4VV  = 0x02u,
    DRV8703_GAIN_78VV    = 0x03u,
} DRV8703_GainCs_t;

/* ============================ 引脚映射 ============================ */
typedef struct {
    GPIO_TypeDef *nSLEEP_Port;  uint32_t nSLEEP_Pin;
    GPIO_TypeDef *nFAULT_Port;  uint32_t nFAULT_Pin;
    GPIO_TypeDef *nWDFLT_Port;  uint32_t nWDFLT_Pin;
    GPIO_TypeDef *CS_Port;      uint32_t CS_Pin;
} DRV8703_PinMap_t;

/* ============================ IN1/IN2 控制逻辑参考 ============================ */
/* 标准 PWM 接口 (MODE=Hi-Z) 逻辑 (表 6-5), 供用户外部实现 PWM 驱动时参考:
 *   IN1=0,IN2=0 : 滑行 Hi-Z    IN1=1,IN2=0 : 正转
 *   IN1=0,IN2=1 : 反转         IN1=1,IN2=1 : 制动(低侧慢衰减)
 * TI 标准 PWM 接口推荐用法 (慢衰减斩波):
 *   正转: IN1 恒高, IN2 = PWM (低电平时间 = 有效驱动占比)
 *   反转: IN2 恒高, IN1 = PWM (低电平时间 = 有效驱动占比) */

/* ============================ 配置 ============================ */
typedef struct {
    /* 0x03 */
    DRV8703_Tdead_t   tdead;
    uint8_t           wd_en;            /* 1 = 启用看门狗, 需周期性调用 DRV8703_FeedWatchdog */
    DRV8703_WdDelay_t wd_delay;
    DRV8703_Idrive_t  idrive;
    /* 0x04 */
    uint8_t           so_lim;           /* DRV8703_SO_LIM_3V6 或 0 */
    DRV8703_VdsLevel_t vds_ocp;
    uint8_t           dis_h2_vds;       /* 1 = 禁用对应 FET 的 VDS 监测 */
    uint8_t           dis_l2_vds;
    uint8_t           dis_h1_vds;
    uint8_t           dis_l1_vds;
    /* 0x05 */
    DRV8703_Toff_t     toff;
    uint8_t            chop_disable;    /* 1 = 禁用 PWM 电流斩波 */
    DRV8703_VrefScale_t vref_scale;
    uint8_t            sh_en;           /* 1 = SO 采样保持 */
    DRV8703_GainCs_t   gain_cs;
    /* 锁定 */
    uint8_t            lock_after_init; /* 初始化完成后锁定寄存器 (须解锁才能再写) */
    /* 电流采样换算 (SO -> ADC) */
    float              sense_res_ohm;   /* 低侧采样电阻 R(SENSE) */
    float              amp_offset_v;    /* 放大器输出偏移 VIO, 典型 0.05V */
    float              adc_vref_v;      /* MCU ADC 参考电压, 如 3.3 */
} DRV8703_Config_t;

/* ============================ 故障信息 ============================ */
typedef struct {
    uint8_t fault;          /* 0x00 bit7 综合故障 */
    uint8_t wdflt;
    uint8_t gdf;
    uint8_t ocp;
    uint8_t vm_uvfl;
    uint8_t vcp_uvfl;
    uint8_t otsd;
    uint8_t otw;
    uint8_t vds_gdf;        /* 0x01 原始值 (8 个半桥 FET 级故障位) */
    uint8_t pin_fault;      /* nFAULT 引脚电平状态 (1 = 引脚为低, 故障) */
    uint8_t pin_wdflt;      /* nWDFLT 引脚电平状态 */
} DRV8703_FaultInfo_t;

/* ============================ 对外接口 ============================ */

/* 由用户工程提供 (CubeMX 生成的 ADC), 在 main 中赋值给驱动 */
extern SPI_HandleTypeDef hspi2;     /* 驱动内部定义并初始化 */

/**
 * @brief 初始化 SPI2 (DRV8703 专用, 全部按数据手册 6.5.1.1 要求配置):
 *        主机模式 / 全双工 / 16-bit / MSB 先行 / CPOL=0 + CPHA=1 (SPI Mode 1)
 *        / 软件片选 (4 路 CS 为 GPIO) / 波特率 664kHz (170MHz APB1 / 256)
 *        同时配置 PB13(SCK)/PB15(MOSI) 推挽复用, PB14(MISO) 上拉复用
 *        (器件 SDO 为开漏输出, 必须上拉)
 * @return HAL_OK 成功
 * @note   若使用 CubeMX 生成的 MX_SPI2_Init() 代替本函数, 需保证相同参数
 */
HAL_StatusTypeDef DRV8703_SpiInit(void);

/**
 * @brief 设置驱动使用的 SPI 句柄 (可选, 默认为内部初始化的 hspi2)
 */
void DRV8703_AttachSpi(SPI_HandleTypeDef *hspi);

/**
 * @brief 初始化 4 路通道的 GPIO (nSLEEP/FAULT/WDFLT/CS), 并将 nSLEEP 拉低进入睡眠
 */
void DRV8703_GpioInit(void);

/**
 * @brief 载入默认配置 (按需修改后传入 InitChannel)
 */
void DRV8703_ConfigDefault(DRV8703_Config_t *cfg);

/**
 * @brief 初始化单路通道: 唤醒 -> 虚拟读 -> 清故障 -> 写全部配置寄存器
 * @param ch  通道号 0..3
 * @param cfg 配置参数 (可 4 路各不相同)
 * @return HAL_OK 成功
 * @note   SPI 设置在退出睡眠/UVLO 后复位, 故唤醒后必须重新调用本函数
 */
HAL_StatusTypeDef DRV8703_InitChannel(uint8_t ch, const DRV8703_Config_t *cfg);

/**
 * @brief 便捷接口: 使用默认配置初始化 4 路通道
 */
HAL_StatusTypeDef DRV8703_InitAll(const DRV8703_Config_t *cfg);

/* ---------------- SPI 寄存器访问 ---------------- */
/**
 * @brief 写寄存器, 返回 SDO 移出的写入前寄存器旧值 (可用于校验)
 */
uint8_t DRV8703_WriteReg(uint8_t ch, uint8_t addr, uint8_t data);

/**
 * @brief 读寄存器
 */
uint8_t DRV8703_ReadReg(uint8_t ch, uint8_t addr);

/**
 * @brief 修改寄存器 (读-改-写)
 */
uint8_t DRV8703_ModifyReg(uint8_t ch, uint8_t addr, uint8_t clear_mask, uint8_t set_mask);

/**
 * @brief 锁定寄存器配置 (仅 0x02 可写), DRV8703_Unlock() 解锁
 */
void DRV8703_Lock(uint8_t ch);
void DRV8703_Unlock(uint8_t ch);

/**
 * @brief 清除故障位 (写 CLR_FLT=1 再写 0)
 */
void DRV8703_ClearFault(uint8_t ch);

/* ---------------- 故障监测 / 看门狗 ---------------- */
/**
 * @brief 读取并缓存通道故障信息 (SPI 读 0x00/0x01 + nFAULT/nWDFLT 引脚)
 * @return 1 = 存在故障 (含 OTW 过热警告), 0 = 正常
 * @note   读 0x00 地址同时复位器件看门狗计时器
 */
uint8_t DRV8703_UpdateFaults(uint8_t ch, DRV8703_FaultInfo_t *out);

/**
 * @brief 喂看门狗 (读地址 0x00), 启用 WD_EN 后须以 WD_DLY 设定间隔周期调用
 */
void DRV8703_FeedWatchdog(uint8_t ch);

/**
 * @brief 睡眠/唤醒控制
 * @param ch   通道, 0xFF = 全部
 * @param wake 1 = 唤醒, 0 = 睡眠
 * @note  唤醒后 SPI 配置复位, 需重新调用 DRV8703_InitChannel
 */
void DRV8703_SetSleep(uint8_t ch, uint8_t wake);

/* ---------------- 电流采样 ---------------- */
/**
 * @brief 读取电机电流 (A)
 * @return I = (VSO - VIO) / (AV * RSENSE); 仅在正/反转驱动期间有效,
 *         制动(慢衰减)期间电流不流过采样电阻, 读数为无效;
 *         若启用 SH_EN, 制动期间 SO 保持上次采样值
 */
float DRV8703_ReadCurrent(uint8_t ch);

/**
 * @brief 用户需实现的 SO 引脚 ADC 采样函数 (返回 0..4095 原始值)
 *        例如: HAL_ADC_PollForConversion / DMA + map[ch] 通道表
 */
uint16_t DRV8703_SO_AdcRead(uint8_t ch);

#endif /* DRV8703_H */
