/**
  ******************************************************************************
  * @file    vnf1048f.h
  * @brief   VNF1048F 智能高边开关控制器驱动 (头文件)
  *          基于 ST 数据手册 DS13084 Rev 8
  *
  * 硬件连接 (STM32G474QETx):
  *   PE11  MCU_SPI4_CS     -> CSN   片选 (低有效)
  *   PE12  MCU_SPI4_SCK    -> SCK   时钟
  *   PE13  MCU_SPI4_MISO   -> SDO   芯片数据输出
  *   PE14  MCU_SPI4_MOSI   -> SDI   芯片数据输入
  *   PF13  12V_PWR_DIAG    <- DIAG  故障开漏输出 (需外部上拉, MCU 输入)
  *   PF14  MCU_12V_HWLO     -> HWLO 硬件锁存输入 (拉高后禁止写控制寄存器)
  ******************************************************************************
  */
#ifndef __VNF1048F_H
#define __VNF1048F_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32g4xx_hal.h"

/* ========================================================================== */
/*                          用户可配置项 (引脚/超时)                          */
/* ========================================================================== */
#define VNF1048F_CS_PORT            GPIOE
#define VNF1048F_CS_PIN             GPIO_PIN_11     /* PE11  CSN  */

#define VNF1048F_SCK_PORT           GPIOE
#define VNF1048F_SCK_PIN            GPIO_PIN_12     /* PE12  SCK  */
#define VNF1048F_MISO_PORT          GPIOE
#define VNF1048F_MISO_PIN           GPIO_PIN_13     /* PE13  SDO(MISO) */
#define VNF1048F_MOSI_PORT          GPIOE
#define VNF1048F_MOSI_PIN           GPIO_PIN_14     /* PE14  SDI(MOSI) */
#define VNF1048F_SPI_AF             GPIO_AF5_SPI4

#define VNF1048F_DIAG_PORT          GPIOF
#define VNF1048F_DIAG_PIN           GPIO_PIN_13     /* PF13  DIAG 输入 */

#define VNF1048F_HWLO_PORT          GPIOF
#define VNF1048F_HWLO_PIN           GPIO_PIN_14     /* PF14  HWLO 输出 */

#define VNF1048F_PRECHG_PORT        GPIOD
#define VNF1048F_PRECHG_PIN         GPIO_PIN_2      /* PD2   VC24_POWER_ON 预充电开关 */

/* 上电时序参数 (阻塞式, 在 VNF1048F_Init 内完成) */
#define VNF1048F_PRECHG_READY_MV    22000u  /* 预充电完成门限: VC24 >= 22V (~92% of 24V) */
#define VNF1048F_PRECHG_TIMEOUT_MS  300u    /* 预充电超时 (ms)                          */
#define VNF1048F_OVERLAP_MS         10u     /* HS 开后与预充电重叠 (make-before-break)  */
#define VNF1048F_VERIFY_DELAY_MS    10u     /* 预充电关断后的放电观察窗口 (ms)          */

#define VNF1048F_SPI_TIMEOUT_MS     10u             /* SPI 传输超时    */
#define VNF1048F_SPI_MAX_HZ         8000000u        /* SCK 上限 8MHz   */

/* ========================================================================== */
/*                              寄存器地址定义                                */
/* ========================================================================== */
/* 控制寄存器 (RAM, R/W) */
#define VNF1048F_REG_CR1            0x01u   /* CR#1: CONTROLS  (OUTCTL/EN/GOSTBY...) */
#define VNF1048F_REG_CR2            0x02u   /* CR#2: CONFIG 1  (T_NOM/OVC_THR/HSHT_THR/VDS_THR) */
#define VNF1048F_REG_CR3            0x03u   /* CR#3: CONFIG 2  (UNLOCK/NTC_THR/WD_TIME/WD_TRIG) */

/* 状态寄存器 (RAM) */
#define VNF1048F_REG_SR1            0x11u   /* 诊断 + 保护标志             */
#define VNF1048F_REG_SR2            0x12u   /* 电流检测 ADC (13bit)        */
#define VNF1048F_REG_SR3            0x13u   /* TJ + NTC ADC (10bit x2)     */
#define VNF1048F_REG_SR4            0x14u   /* VOUT + VDS ADC (10bit x2)   */
#define VNF1048F_REG_SR5            0x15u   /* 自检: VDS                   */
#define VNF1048F_REG_SR6            0x16u   /* 自检: STUCK ON              */
#define VNF1048F_REG_SR7            0x17u   /* 自检: 电流检测              */
#define VNF1048F_REG_SR8            0x18u   /* HSHT SAR 快速电流           */

/* 特殊地址 */
#define VNF1048F_ADDR_CLR_ALL       0x3Fu   /* 读并清操作: 清除所有状态寄存器 */
#define VNF1048F_ADDR_SW_RESET      0x3Fu   /* 信息读操作(0xFF命令): 软复位   */

/* ROM 器件信息地址 */
#define VNF1048F_ROM_COMPANY        0x00u   /* 0x00 */
#define VNF1048F_ROM_FAMILY         0x01u   /* 0x01 */
#define VNF1048F_ROM_PROD1          0x02u   /* 0x55 */
#define VNF1048F_ROM_PROD2          0x03u   /* 0x52 */
#define VNF1048F_ROM_PROD3          0x04u   /* 0x05 */
#define VNF1048F_ROM_PROD4          0x05u   /* 0x4A */
#define VNF1048F_ROM_SILICON        0x0Au   /* 0x02 */

/* ========================================================================== */
/*                          命令字节 (操作码 OC[1:0])                         */
/* ========================================================================== */
#define VNF1048F_OC_WRITE           0x00u   /* 00: 写寄存器     */
#define VNF1048F_OC_READ            0x40u   /* 01: 读寄存器     */
#define VNF1048F_OC_RDCLEAR         0x80u   /* 10: 读并清状态   */
#define VNF1048F_OC_INFO            0xC0u   /* 11: 读器件信息   */

/* ========================================================================== */
/*                          CR#1 位定义 (地址 01h)                            */
/* ========================================================================== */
#define VNF1048F_CR1_GOSTBY         (1uL << 11)  /* 进入 Standby 模式     */
#define VNF1048F_CR1_EN             (1uL << 10)  /* 使能(Unlocked 模式)   */
#define VNF1048F_CR1_S_T_START      (1uL <<  9)  /* 启动自检              */
#define VNF1048F_CR1_S_T_STOP       (1uL <<  8)  /* 停止自检              */
#define VNF1048F_CR1_S_T_CFG_POS    5u           /* 自检选择 [7:5]        */
#define VNF1048F_CR1_OUTCTL         (1uL <<  4)  /* HS_GATE 开关控制位!   */
#define VNF1048F_CR1_BYPASSCTL      (1uL <<  3)  /* 低电流旁路开关(本项目不使用, 恒写0) */

/* ========================================================================== */
/*                          CR#2 位定义 (地址 02h)                            */
/* ========================================================================== */
#define VNF1048F_CR2_T_NOM_POS      16u          /* 熔断标称时间 [23:16]  */
#define VNF1048F_CR2_OVC_THR_POS    11u          /* 过流阈值   [15:11]    */
#define VNF1048F_CR2_HSHT_THR_POS   7u           /* 硬短路阈值 [10:7]     */
#define VNF1048F_CR2_VDS_THR_POS    2u           /* 去饱和阈值 [6:2]      */
#define VNF1048F_CR2_WD_TRIG        (1uL <<  1)  /* WD_TRIG 镜像位        */

/* ========================================================================== */
/*                          CR#3 位定义 (地址 03h)                            */
/* ========================================================================== */
#define VNF1048F_CR3_UNLOCK         (1uL <<  9)  /* 解锁 GOSTBY/EN        */
#define VNF1048F_CR3_NTC_THR_POS    5u           /* NTC 过温阈值 [8:5]    */
#define VNF1048F_CR3_WD_TIME_POS    3u           /* 看门狗周期   [4:3]    */
#define VNF1048F_CR3_DIS_OUT_MODE   (1uL <<  2)  /* 锁定态输出关断选择    */
#define VNF1048F_CR3_WD_TRIG        (1uL <<  1)  /* 看门狗触发位(需翻转)  */

/* WD_TIME 取值: 00=50ms, 01=100ms, 10=150ms, 11=200ms */
#define VNF1048F_WD_TIME_50MS       0x0u
#define VNF1048F_WD_TIME_100MS      0x1u
#define VNF1048F_WD_TIME_150MS      0x2u
#define VNF1048F_WD_TIME_200MS      0x3u

/* ========================================================================== */
/*                     全局状态字节 (GSB, 每帧首字节返回)                     */
/* ========================================================================== */
#define VNF1048F_GSB_GSBN           (1uL << 7)   /* 全局状态非(=0 表示有异常) */
#define VNF1048F_GSB_RSTB           (1uL << 6)   /* 复位标志                  */
#define VNF1048F_GSB_SPIE           (1uL << 5)   /* SPI 错误                  */
#define VNF1048F_GSB_AUTOON         (1uL << 4)   /* 旁路去饱和自动开 HS       */
#define VNF1048F_GSB_DIAGS          (1uL << 3)   /* 导致 HS 关断的故障        */
#define VNF1048F_GSB_DE             (1uL << 2)   /* 器件错误(泵/晶振/NVM)     */
#define VNF1048F_GSB_OVC            (1uL << 1)   /* 过流实时标志              */
#define VNF1048F_GSB_FS             (1uL << 0)   /* 失效保护状态              */

/* ========================================================================== */
/*                          SR#1 位定义 (地址 11h)                            */
/* ========================================================================== */
#define VNF1048F_SR1_DIS_OUT_FAULT  (1uL << 18)  /* R/C 锁定态输出关断故障     */
#define VNF1048F_SR1_SELFTEST       (1uL << 17)  /* R   自检状态标志           */
#define VNF1048F_SR1_OUTST          (1uL << 16)  /* R   HS 驱动器状态(1=开)    */
#define VNF1048F_SR1_BYPASS_ST      (1uL << 15)  /* R   旁路开关状态           */
#define VNF1048F_SR1_WAKEUPM        (1uL << 14)  /* R   Wake-up 模式标志       */
#define VNF1048F_SR1_LOCKEDM        (1uL << 13)  /* R   Locked 模式标志        */
#define VNF1048F_SR1_HWLO_ST        (1uL << 12)  /* R   HWLO 引脚电平镜像      */
#define VNF1048F_SR1_VS_UV          (1uL << 11)  /* R   VS 欠压(实时)          */
#define VNF1048F_SR1_HSHT           (1uL << 10)  /* R/C 硬短路锁断             */
#define VNF1048F_SR1_VDS_MAX        (1uL <<  9)  /* R/C MOS 去饱和锁断         */
#define VNF1048F_SR1_BYPASS_SAT     (1uL <<  8)  /* R/C 旁路去饱和锁断         */
#define VNF1048F_SR1_FUSE_LATCH     (1uL <<  7)  /* R/C I2t 熔断锁断           */
#define VNF1048F_SR1_OVC            (1uL <<  6)  /* R   过流警告(实时)         */
#define VNF1048F_SR1_DEV_OVT        (1uL <<  5)  /* R   器件过温(实时)         */
#define VNF1048F_SR1_NTC_OVT        (1uL <<  4)  /* R/C MOS 过温(NTC)锁断      */
#define VNF1048F_SR1_VGS_LOW        (1uL <<  3)  /* R/C VGS 欠压锁断           */
#define VNF1048F_SR1_CP_LOW         (1uL <<  2)  /* R   泵浦欠压(实时)         */
#define VNF1048F_SR1_WD_FAIL        (1uL <<  1)  /* R/C 看门狗失败             */

/* SR1 中所有可锁存的故障位 (复位/重新武装用) */
#define VNF1048F_SR1_LATCHED_MASK   (VNF1048F_SR1_DIS_OUT_FAULT | VNF1048F_SR1_HSHT   | \
                                     VNF1048F_SR1_VDS_MAX        | VNF1048F_SR1_BYPASS_SAT | \
                                     VNF1048F_SR1_FUSE_LATCH     | VNF1048F_SR1_NTC_OVT | \
                                     VNF1048F_SR1_VGS_LOW        | VNF1048F_SR1_WD_FAIL)

/* ========================================================================== */
/*                SR#2/3/4 测量位域 (datasheet Table 39/40/41)                */
/* ========================================================================== */
#define VNF1048F_SR2_CURR_MASK      0x00007FFCuL  /* CURR_SENSE 13bit (14:2) */
#define VNF1048F_SR3_TJ_MASK        0x007FE000uL  /* TJ 10bit (22:13)        */
#define VNF1048F_SR3_NTC_MASK       0x00000FFCuL  /* NTC 10bit (11:2)        */
#define VNF1048F_SR4_VDS_MASK       0x007FE000uL  /* VDS 10bit (22:13)       */
#define VNF1048F_SR4_VOUT_MASK      0x00000FFCuL  /* VOUT 10bit (11:2)       */

/* ========================================================================== */
/*                            阈值查找表 (datasheet 表15/16/17)               */
/* ========================================================================== */
#define VNF1048F_OVC_THR_NUM        32u   /* 过流阈值档位数 6~89.3 mV   */
#define VNF1048F_HSHT_THR_NUM       16u   /* 硬短路阈值档位数 20~160 mV */
#define VNF1048F_VDS_THR_NUM        31u   /* 去饱和阈值档位数 300~1800 mV (31 保留) */
#define VNF1048F_NTC_THR_NUM        16u   /* NTC 阈值档位数             */

/* 阈值查找表 (单位: mV, 定义在 vnf1048f.c) */
extern const uint16_t VNF1048F_OVC_THR_MV[VNF1048F_OVC_THR_NUM];
extern const uint16_t VNF1048F_HSHT_THR_MV[VNF1048F_HSHT_THR_NUM];
extern const uint16_t VNF1048F_VDS_THR_MV[VNF1048F_VDS_THR_NUM];
extern const uint16_t VNF1048F_NTC_THR_MV[VNF1048F_NTC_THR_NUM];

/* ========================================================================== */
/*                          芯片参数配置结构体                                */
/* ========================================================================== */
typedef struct
{
    uint8_t ovc_thr_idx;    /* CR2.OVC_THR  [0..31],  见 VNF1048F_OVC_THR_MV[]  */
    uint8_t hsht_thr_idx;   /* CR2.HSHT_THR [0..15],  见 VNF1048F_HSHT_THR_MV[] */
    uint8_t vds_thr_idx;    /* CR2.VDS_THR  [0..30],  见 VNF1048F_VDS_THR_MV[]  */
    uint8_t ntc_thr_idx;    /* CR3.NTC_THR  [0..15],  见 VNF1048F_NTC_THR_MV[]  */
    uint8_t t_nom;          /* CR2.T_NOM [0..255], 熔断标称时间 = b{t_nom,1} 秒 (1~511s) */
    uint8_t wd_time;        /* CR3.WD_TIME,  VNF1048F_WD_TIME_xxx */
    uint8_t dis_out_mode;   /* CR3.DIS_OUT_MODE: 0=锁定态保持输出 1=锁定态关断输出 */
} VNF1048F_Config_t;

/* ========================================================================== */
/*                            返回状态枚举                                    */
/* ========================================================================== */
typedef enum
{
    VNF1048F_OK          = 0,   /* 成功              */
    VNF1048F_ERR_PARAM   = -1,  /* 参数错误          */
    VNF1048F_ERR_SPI     = -2,  /* SPI 传输失败      */
    VNF1048F_ERR_PARITY  = -3,  /* 读回数据奇校验错  */
    VNF1048F_ERR_SPIE    = -4,  /* 器件报告 SPI 错误 */
    VNF1048F_ERR_VERIFY  = -5,  /* 写后回读校验失败  */
    VNF1048F_ERR_STATE   = -6   /* 器件状态不允许    */
} VNF1048F_Status_t;

/* ========================================================================== */
/*                              函数接口                                      */
/* ========================================================================== */
/* 底层硬件初始化: 配置 SPI4 + CS/DIAG/HWLO GPIO (VNF1048F_Init 内部已调用) */
void                VNF1048F_MspInit(void);

/* ========================================================================== */
/*              应用层封装 (对外只需以下 5 个接口)                            */
/* ========================================================================== */
/* 一键初始化 + 上电时序 (空参):
 *   SPI4/GPIO 初始化 -> 芯片复位/校验ID/参数配置 -> 预充电 -> HS 导通 ->
 *   关预充电 -> VC24 电压验证。返回 OK 表示 12/24V 输出已建立, 此后 HS 保持
 *   导通; 非 OK 表示上电失败 (已回退 HS 关断+预充电关断, 可用 GetFaultInfo 定位) */
VNF1048F_Status_t   VNF1048F_Init(void);

/* HS_GATE 开关: Unlocked 态单帧直写 (~2us); 意外回 Locked 自动解锁恢复      */
VNF1048F_Status_t   VNF1048F_HsGateOn(void);   /* 打开 12V 输出 (OUTCTL=1) */
VNF1048F_Status_t   VNF1048F_HsGateOff(void);  /* 关闭 12V 输出 (OUTCTL=0) */

/* 10ms 喂狗任务: 每 10ms 调度一次, 内部 5 分频 = 50ms 喂狗 (维持 Unlocked)  */
void                VNF1048F_Task10ms(void);

/* 故障监测任务: 逐位解析 SR#1+GSB 识别具体故障, 锁存故障自动关断+清标志     */
void                VNF1048F_FaultTask(void);

/* ---------- SPI 基础读写 ---------- */
VNF1048F_Status_t   VNF1048F_WriteReg(uint8_t addr, uint32_t data);
VNF1048F_Status_t   VNF1048F_ReadReg(uint8_t addr, uint32_t *data, uint8_t *gsb);
VNF1048F_Status_t   VNF1048F_ReadClearStatus(uint8_t addr, uint32_t clear_mask, uint32_t *data);
VNF1048F_Status_t   VNF1048F_ClearAllStatus(void);
VNF1048F_Status_t   VNF1048F_SoftwareReset(void);
VNF1048F_Status_t   VNF1048F_ReadDeviceInfo(uint8_t rom_addr, uint8_t *value, uint8_t *gsb);

/* ---------- 模式控制 ---------- */
VNF1048F_Status_t   VNF1048F_GoToUnlocked(void);   /* 两帧序列解锁控制寄存器 */
VNF1048F_Status_t   VNF1048F_GoToLocked(void);     /* EN=0 回到 Locked 模式  */

/* ---------- 参数配置 ---------- */
VNF1048F_Status_t   VNF1048F_SetConfig(const VNF1048F_Config_t *cfg);

/* ---------- HS_GATE 控制 (核心功能, 底层接口) ---------- */
VNF1048F_Status_t   VNF1048F_SetHsGate(uint8_t on);
VNF1048F_Status_t   VNF1048F_GetHsGateStatus(uint8_t *on);  /* 读 OUTST 实际状态 */
uint8_t             VNF1048F_IsUnlocked(void);  /* 驱动缓存: 1=Unlocked 0=Locked */

/* ---------- 看门狗: 解锁态下须周期调用(<wd_time 周期)翻转 WD_TRIG ---------- */
VNF1048F_Status_t   VNF1048F_RefreshWatchdog(void);

/* ---------- 诊断/辅助 ---------- */
VNF1048F_Status_t   VNF1048F_ClearLatchedFaults(void);     /* 清 SR1 锁存故障 */
VNF1048F_Status_t   VNF1048F_ReadSR1(uint32_t *sr1);       /* 读保护诊断寄存器 */
uint8_t             VNF1048F_GetDiagPinLevel(void);        /* PF13 DIAG 电平: 0=故障 */
void                VNF1048F_SetHwloPin(uint8_t level);    /* PF14: 1=锁定寄存器写入 */

/* 故障信息结构体: VNF1048F_GetFaultInfo() 填充 */
typedef struct
{
    uint32_t sr1;             /* SR#1 原始值 (24bit)                        */
    uint8_t  gsb;             /* GSB 原始值 (帧首字节)                      */
    /* 锁存型故障: 1=激活, 须 ClearLatchedFaults() 清除后才可重新开启 HS */
    uint8_t  hard_short;      /* HSHT:       硬短路锁断 (大电流, 立即关断)  */
    uint8_t  desat;           /* VDS_MAX:    MOS 去饱和/过流锁断            */
    uint8_t  fuse_latch;      /* FUSE_LATCH: I2t 熔断锁断 (电流时间积分)    */
    uint8_t  mos_overtemp;    /* NTC_OVT:    外部 MOS 过温锁断              */
    uint8_t  vgs_low;         /* VGS_LOW:    栅极电压不足锁断               */
    uint8_t  wd_fail;         /* WD_FAIL:    看门狗失败 (清后须重新解锁)    */
    uint8_t  bypass_sat;      /* BYPASS_SAT: 旁路开关过流锁断              */
    uint8_t  dis_out_fault;   /* DIS_OUT_FAULT: 锁定态输出关断故障          */
    /* 实时状态: 1=当前存在, 读数即此刻状态 */
    uint8_t  ovc_now;         /* OVC:      过流警告 (实时)                  */
    uint8_t  dev_overtemp;    /* DEV_OVT:  器件过温 (实时)                  */
    uint8_t  vs_uv;           /* VS_UV:    电源欠压 (实时)                  */
    uint8_t  cp_low;          /* CP_LOW:   泵浦欠压 (实时)                  */
    /* 模式 / 器件状态 */
    uint8_t  locked_mode;     /* LOCKEDM: 芯片处于 Locked 态                */
    uint8_t  wakeup_mode;     /* WAKEUPM: 芯片处于 Wake-up 态               */
    uint8_t  hwlo_locked;     /* HWLO_ST: HWLO 高, 寄存器写被锁死           */
    uint8_t  out_on;          /* OUTST: HS 驱动器当前导通                   */
    /* GSB 全局异常 */
    uint8_t  dev_err;         /* DE:   器件错误 (电荷泵/晶振/NVM)           */
    uint8_t  fail_safe;       /* FS:   失效保护状态                         */
    uint8_t  diag_evt;        /* DIAGS: 导致 HS 关断的故障事件              */
    uint8_t  spie;            /* SPIE: SPI 通信错误                         */
    uint8_t  fault_active;    /* 综合: 任一故障/异常激活 (=1)               */
} VNF1048F_FaultInfo_t;

/* 测量数据结构体: VNF1048F_GetMeasure() 填充 */
typedef struct
{
    uint32_t curr_mv;         /* 分流电阻压降 mV, 0~160mV (SR#2 13bit)      */
    uint32_t tj_degc_x10;     /* 结温 0.1°C (SR#3 TJ_ADC 反解, 近似)        */
    uint32_t ntc_raw;         /* NTC ADC 原始值 0~1023 (SR#3)               */
    uint32_t vout_mv;         /* OUT 引脚电压 mV, 满量程 61.2V (SR#4)       */
    uint32_t vds_raw;         /* HS 开关压降 ADC 原始值 0~1023 (SR#4)       */
} VNF1048F_Measure_t;

/* 读取并解析 SR#1+GSB, 逐位识别具体故障 (不清除锁存标志, 可随时调用) */
VNF1048F_Status_t   VNF1048F_GetFaultInfo(VNF1048F_FaultInfo_t *info);

/* 读取 SR#2/3/4 实时测量: 电流/结温/NTC/输出电压/VDS */
VNF1048F_Status_t   VNF1048F_GetMeasure(VNF1048F_Measure_t *msr);

/* 根据期望阈值(mV)查找最近档位索引 */
uint8_t             VNF1048F_FindOvcIndex(uint16_t mv);
uint8_t             VNF1048F_FindHshtIndex(uint16_t mv);
uint8_t             VNF1048F_FindVdsIndex(uint16_t mv);
uint8_t             VNF1048F_FindNtcIndex(uint16_t mv);

#ifdef __cplusplus
}
#endif

#endif /* __VNF1048F_H */
