/**
 * @file    drv8703_example.c
 * @brief   DRV8703 4 路推杆驱动使用示例 (STM32G474 / HAL)
 *
 * 本文件展示 CubeMX 外设配置要求 + 主流程调用, 可直接并入 main.c 或作为参考。
 *
 * ============================ 职责划分 ============================
 * 本驱动负责: SPI 配置 (寄存器 0x03~0x05)、故障监测、看门狗、电流采样
 * IN1/IN2 的 PWM 驱动: 由用户在外部自行实现
 *
 * ============================ CubeMX 配置 ============================
 * 1. SPI2: 无需在 CubeMX 中配置, 由 DRV8703_SpiInit() 完成 (drv8703.c):
 *      主机模式 / 全双工 / 16-bit / MSB 先行 / CPOL=0 + CPHA=1 (SPI Mode 1,
 *      数据手册 6.5.1.1 要求) / 软件片选 (4 路 CS 为 GPIO)
 *      / 波特率 664kHz (170MHz APB1 / 256)
 *      PB13=SCK, PB15=MOSI 推挽复用; PB14=MISO 上拉复用 (SDO 开漏需上拉)
 *      (如已在 CubeMX 配置 SPI2, 请勿重复调用 DRV8703_SpiInit, 且参数须一致)
 *
 * 2. IN1/IN2 PWM: 用户自行实现, 接口逻辑参考 (MODE=Hi-Z, 表 6-5):
 *      IN1=1,IN2=0 正转 / IN1=0,IN2=1 反转 / 1,1 制动 / 0,0 滑行
 *      注意: MODE 引脚须悬空 (Hi-Z), 加电/退出睡眠时锁存 PWM 接口模式
 *
 * 3. TIM6 (可选): 1ms update interrupt -> 周期喂狗/故障轮询
 *
 * 4. ADC (SO 电流采样, 4 路推杆各接一路通道): 12bit,
 *      在 DRV8703_SO_AdcRead() 中返回 0..4095 原始值
 *
 * 5. nFAULT 可配置 EXTI 下降沿中断实现实时故障响应 (示例用轮询)
 */

#include "main.h"
#include "drv8703.h"

/* ============================ 用户 ADC 采样实现 ============================ */
/* SO 引脚 ADC 通道表: 按实际硬件修改通道号 */
static const uint32_t s_so_adc_ch[DRV8703_NUM_CHANNELS] = {
    ADC_CHANNEL_1,   /* 推杆 1 SO */
    ADC_CHANNEL_2,   /* 推杆 2 SO */
    ADC_CHANNEL_3,   /* 推杆 3 SO */
    ADC_CHANNEL_4,   /* 推杆 4 SO */
};

ADC_HandleTypeDef hadc1;    /* CubeMX 生成 */
extern TIM_HandleTypeDef htim6;

uint16_t DRV8703_SO_AdcRead(uint8_t ch)
{
    ADC_ChannelConfTypeDef cfg = {0};
    uint16_t raw = 0;

    if (ch >= DRV8703_NUM_CHANNELS) {
        return 0u;
    }
    cfg.Channel = s_so_adc_ch[ch];
    cfg.Rank = ADC_REGULAR_RANK_1;
    cfg.SamplingTime = ADC_SAMPLETIME_47CYCLES_5;
    if (HAL_ADC_ConfigChannel(&hadc1, &cfg) != HAL_OK) {
        return 0u;
    }
    if (HAL_ADC_Start(&hadc1) == HAL_OK) {
        if (HAL_ADC_PollForConversion(&hadc1, 5) == HAL_OK) {
            raw = (uint16_t)HAL_ADC_GetValue(&hadc1);
        }
        HAL_ADC_Stop(&hadc1);
    }
    return raw;
}

/* ============================ 1ms 周期任务 (TIM6, 可选) ============================ */
/* 仅用于喂看门狗 + 故障轮询 */

DRV8703_FaultInfo_t g_fault[DRV8703_NUM_CHANNELS];

void DRV8703_PeriodicTask1ms(void);

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM6) {
        DRV8703_PeriodicTask1ms();
    }
}

void DRV8703_PeriodicTask1ms(void)
{
    uint8_t ch;
    for (ch = 0; ch < DRV8703_NUM_CHANNELS; ch++) {
        /* 读 0x00 地址: 复位看门狗计时器 + 更新故障缓存 */
        if (DRV8703_UpdateFaults(ch, &g_fault[ch]) != 0u) {
            /* 故障处理示例: 通知应用层停止该通道 PWM (由用户实现);
             * 可恢复故障 (OCP/CPUV/GDF 自动重试) 可尝试清故障:
               DRV8703_Unlock(ch); DRV8703_ClearFault(ch); DRV8703_Lock(ch); */
        }
    }
}

/* ============================ 主初始化示例 ============================ */

DRV8703_Config_t g_drv_cfg;

void DRV8703_SystemInit(void)
{
    /* 1. 初始化 SPI2 (Mode 1 / 16bit / 软件片选, 含 SCK/MOSI/MISO 引脚配置) */
    if (DRV8703_SpiInit() != HAL_OK) {
        Error_Handler();
    }

    /* 2. 初始化 GPIO (nSLEEP / nFAULT / nWDFLT / CS) */
    DRV8703_GpioInit();

    /* 3. 配置参数 (4 路相同; 如需不同电流/驱动强度, 定义数组逐路传入) */
    DRV8703_ConfigDefault(&g_drv_cfg);
    g_drv_cfg.idrive       = DRV8703_IDRIVE_155MA;  /* 按 FET Qg 选: Qg=52nC, tr=300ns -> ~170mA */
    g_drv_cfg.vds_ocp      = DRV8703_VDS_OCP_480MV; /* I_ocp = 480mV / RDS(on) */
    g_drv_cfg.sense_res_ohm = 0.005f;               /* 5mR 采样电阻 */
    g_drv_cfg.gain_cs      = DRV8703_GAIN_19_8VV;
    /* 电流斩波限流: I_CHOP = (VREF x VREF_SCL) / (AV x RSENSE)
     * VREF=3.3V, AV=19.8, RSENSE=5mR, SCL=100% -> I_CHOP = 33.3A (满量程)
     * 若需限流 15A: VREF_SCL = 15 x 19.8 x 0.005 / 3.3 = 45% -> DRV8703_VREF_SCL_50 */
    g_drv_cfg.vref_scale   = DRV8703_VREF_SCL_50;
    g_drv_cfg.lock_after_init = 1u;

    /* 4. 初始化 4 路 DRV8703 (唤醒 + 虚拟读 + 写寄存器 + 清故障 + 锁定) */
    (void)DRV8703_InitAll(&g_drv_cfg);

    /* 5. 启动 1ms 周期任务定时器 (喂狗/故障轮询, 可选) */
    HAL_TIM_Base_Start_IT(&htim6);
}

/* ============================ main() 调用顺序 ============================ */
/*
int main(void)
{
    HAL_Init();
    SystemClock_Config();
    MX_GPIO_Init();
    // SPI2 无需 CubeMX 配置, 由 DRV8703_SpiInit() 在 SystemInit 内完成
    MX_TIM6_Init();     // 1ms update interrupt (可选)
    MX_ADC1_Init();
    // TIM1/TIM3 PWM 初始化由用户自行实现 (IN1/IN2 驱动)

    DRV8703_SystemInit();

    while (1)
    {
        // IN1/IN2 PWM 驱动由用户实现

        // 电流采样 (仅正/反转驱动期间有效)
        float i1 = DRV8703_ReadCurrent(0);
        (void)i1;

        // 故障状态查询 (g_fault 由 PeriodicTask1ms 更新)
        DRV8703_FaultInfo_t *f = &g_fault[0];
        (void)f;

        HAL_Delay(10);
    }
}
*/
