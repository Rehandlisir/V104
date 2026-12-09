/**
 * @file    bms_jbd.h
 * @brief   JBD (嘉佰达) BMS CAN 协议字段读取与解析接口 (独立业务库)
 *
 * 本模块只做协议解析, 不含 CAN 底层 (由 can.c 集成调用):
 *   - CAN_Init() 调 BMS_Jbd_Init() 清状态
 *   - CAN_BmsQueryTask() 调 BMS_Jbd_QueryTask() 周期发送查询
 *   - CAN2 RX FIFO0 中断回调逐帧调 BMS_Jbd_ParseRxFrame() 解析 (ISR 上下文)
 *
 * 协议要点 (摘自《CAN通讯协议定义--JBD.pdf》):
 *  - 查询机制: 主机发送标准 ID (0x100~0x14A) 指令帧(数据推荐 1 字节 0x5A),
 *              BMS 以相同 ID 回复数据帧, 数据末尾 2 字节为 CRC-16 (覆盖前面全部数据字节)
 *  - 所有多字节字段: 高字节在前 (大端)
 *  - 温度: 绝对温度传输, 值 = 2731 + 实际温度*10 (单位 0.1K)
 *  - CRC 字节序: 文档的位运算法与查表法结果互为字节镜像, 且未明确 CRC 在帧内
 *    的高/低字节顺序, 解析层同时兼容两种字节序 (见 bms_jbd.c BMS_FrameCrcOk)
 *  - 波特率: 协议中文版默认 250K, 英文版写 500K (疑似笔误), 以 BMS 实测为准
 */
#ifndef BMS_JBD_H
#define BMS_JBD_H

#include <stdint.h>

#include "./SYSTEM/sys/sys.h"
/* ============================ 协议常量 ============================ */

/* BMS 响应 ID 定义 */
#define BMS_ID_BASIC_INFO        0x100U  /* 总电压/电流/剩余容量 */
#define BMS_ID_CAPACITY_INFO     0x101U  /* 充满容量/循环次数/RSOC */
#define BMS_ID_BALANCE_PROTECT   0x102U  /* 均衡状态/保护状态 */
#define BMS_ID_MOS_DATE_VER      0x103U  /* FET 状态/生产日期/软件版本 */
#define BMS_ID_CELL_NTC_COUNT    0x104U  /* 电池串数/NTC 个数 */
#define BMS_ID_NTC_1_3           0x105U  /* NTC1~NTC3 温度 */
#define BMS_ID_NTC_4_6           0x106U  /* NTC4~NTC6 温度 (本电池仅 3 探头, 不轮询) */
#define BMS_ID_CELL_FIRST        0x107U  /* Cell1~Cell3 电压, 每帧 3 串 */
#define BMS_ID_CELL_LAST         0x109U  /* Cell7~Cell9 电压 (本电池 8 串, 第 9 串字节为空) */

/* 保护状态位定义 (0x102 BYTE4~5, 见协议注 1)
 *
 * 读取后由内部整理为故障码 BMS_FaultCode_t (见下方), 便于上层使用;
 * 原始位组合仍保留在 protection_status 中, 可按位检查
 */
typedef enum {
    BMS_PROT_CELL_OV        = 1U << 0,   /* 单体过压保护 */
    BMS_PROT_CELL_UV        = 1U << 1,   /* 单体欠压保护 */
    BMS_PROT_PACK_OV        = 1U << 2,   /* 整组过压保护 */
    BMS_PROT_PACK_UV        = 1U << 3,   /* 整组欠压保护 */
    BMS_PROT_CHG_OT         = 1U << 4,   /* 充电过温保护 */
    BMS_PROT_CHG_UT         = 1U << 5,   /* 充电低温保护 */
    BMS_PROT_DSG_OT         = 1U << 6,   /* 放电过温保护 */
    BMS_PROT_DSG_UT         = 1U << 7,   /* 放电低温保护 */
    BMS_PROT_CHG_OC         = 1U << 8,   /* 充电过流保护 */
    BMS_PROT_DSG_OC         = 1U << 9,   /* 放电过流保护 */
    BMS_PROT_SHORT_CIRCUIT  = 1U << 10,  /* 短路保护 */
    BMS_PROT_AFE_ERROR      = 1U << 11,  /* 前端检测 IC 错误 */
    BMS_PROT_MOS_LOCK       = 1U << 12,  /* 软件锁定 MOS */
} BMS_ProtFlag_t;

/* 保护状态位总数 (bit0 ~ bit12) */
#define BMS_PROT_NUM            13U

/* ============================ 故障码定义 ============================ */

/* 故障码: 由 0x102 保护标志整理而来, 每个码对应一种故障状态
 *   0 = 无故障; 1~13 = 对应保护触发, 数值 = 保护位序号 + 1
 * 多个保护同时触发时:
 *   BMS_Jbd_GetFaultCode()      返回优先级最高的一个 (按位序号从小到大)
 *   BMS_Jbd_GetFaultList()      返回全部激活故障码列表 */
typedef enum {
    BMS_FAULT_NONE       = 0,    /* 无故障 */
    BMS_FAULT_CELL_OV    = 1,    /* 单体过压保护 (对应 BMS_PROT_CELL_OV) */
    BMS_FAULT_CELL_UV    = 2,    /* 单体欠压保护 */
    BMS_FAULT_PACK_OV    = 3,    /* 整组过压保护 */
    BMS_FAULT_PACK_UV    = 4,    /* 整组欠压保护 */
    BMS_FAULT_CHG_OT     = 5,    /* 充电过温保护 */
    BMS_FAULT_CHG_UT     = 6,    /* 充电低温保护 */
    BMS_FAULT_DSG_OT     = 7,    /* 放电过温保护 */
    BMS_FAULT_DSG_UT     = 8,    /* 放电低温保护 */
    BMS_FAULT_CHG_OC     = 9,    /* 充电过流保护 */
    BMS_FAULT_DSG_OC     = 10,   /* 放电过流保护 */
    BMS_FAULT_SHORT      = 11,   /* 短路保护 */
    BMS_FAULT_AFE_ERROR  = 12,   /* 前端检测 IC 错误 */
    BMS_FAULT_MOS_LOCK   = 13,   /* 软件锁定 MOS */
} BMS_FaultCode_t;

/* MOSFET 状态位 (0x103 BYTE0~1, 见协议注 2) */
#define BMS_MOS_CHG_ON           (1U << 0)   /* 充电 MOS 打开 */
#define BMS_MOS_DSG_ON           (1U << 1)   /* 放电 MOS 打开 */

/* ============================ 数据模型 ============================ */

#define BMS_CELL_MAX             8U    /* 本电池 8 串 (0x107~0x109, 0x109 仅前 2 串有效) */
#define BMS_NTC_MAX              3U    /* 本电池 3 个 NTC 探头 (仅 0x105) */
#define BMS_FRAME_COUNT          10U   /* 0x100 ~ 0x109 */

typedef struct {
    /* ---- 0x100 基本信息原始值 ---- */
    uint16_t pack_voltage_10mV;          /* 总电压, 单位 10mV */
    int16_t  current_10mA;               /* 电流, 单位 10mA, 充电为正, 放电为负 */
    uint16_t remaining_cap_10mAh;        /* 剩余容量, 单位 10mAh */

    /* ---- 0x101 容量信息 ---- */
    uint16_t full_cap_10mAh;             /* 充满容量, 单位 10mAh */
    uint16_t cycle_count;                /* 放电循环次数 */
    uint16_t rsoc;                       /* 剩余容量百分比 % */

    /* ---- 0x102 均衡与保护 ---- */
    uint16_t balance_status;             /* BYTE0~1: bit0~15 = cell1~16 均衡标志, 1=均衡中 */
    uint16_t balance_status_h;           /* BYTE2~3: bit0~15 = cell17~32 均衡标志 */
    uint16_t protection_status;          /* BYTE4~5: BMS_ProtFlag_t 组合 */

    /* ---- 0x103 MOS/日期/版本 ---- */
    uint16_t mos_status;                 /* BMS_MOS_CHG_ON / BMS_MOS_DSG_ON */
    uint16_t prod_date_raw;              /* 生产日期原始值, 见注 3 */
    uint16_t fw_version;                 /* 软件版本号 */

    /* ---- 0x104 配置 ---- */
    uint8_t  cell_count;                 /* 电池串数 */
    uint8_t  ntc_count;                  /* NTC 探头数 */

    /* ---- 0x105 温度 (已转换为 0.1℃, 仅 3 个探头) ---- */
    int16_t  ntc_temp_0p1C[BMS_NTC_MAX];

    /* ---- 0x107~0x109 单体电压 (单位 mV, 本电池 8 串) ---- */
    uint16_t cell_voltage_mV[BMS_CELL_MAX];

    /* ---- 帧有效性跟踪 ---- */
    uint32_t frame_tick[BMS_FRAME_COUNT];  /* 各 ID 最近一次有效应答时刻 */
    uint32_t last_rx_tick;                 /* 最近一次收到任何有效帧的时刻 */
} BMS_JbdData_t;

/* ============================ 接口 ============================ */

/**
 * @brief  清零 BMS 解析状态 (CAN 底层由 can.c 的 CAN_Init() 统一初始化)
 */
void BMS_Jbd_Init(void);

/**
 * @brief  BMS 查询发送任务 (无参, 建议主循环 10ms 调用)
 *         每次调用轮询 s_query_table 中下一个 ID (0x100~0x105, 0x107~0x109) 发送查询指令
 */
void BMS_Jbd_QueryTask(void);

/**
 * @brief  解析一帧 BMS 应答 (由 can.c 的 CAN2 RX FIFO0 中断回调逐帧调用, ISR 上下文)
 *         流程: 按 ID 筛选 (0x100~0x109) -> CRC 校验 -> 字段解析
 * @param  std_id 标准帧 ID
 * @param  data   帧数据
 * @param  dlc    数据字节数 (已钳位到 0~8)
 */
void BMS_Jbd_ParseRxFrame(uint16_t std_id, const uint8_t *data, uint8_t dlc);

/**
 * @brief  获取解析后的数据结构 (只读)
 */
const BMS_JbdData_t *BMS_Jbd_GetData(void);

/**
 * @brief  BMS 在线判断: 超时未收到任何有效应答则离线
 */
uint8_t BMS_Jbd_IsOnline(void);

/**
 * @brief  判断某帧数据是否在有效期内
 * @param  frame_id 应答 ID (0x100~0x109)
 */
uint8_t BMS_Jbd_FrameValid(uint16_t frame_id);

/* ---- 故障码接口 (内部将 0x102 保护标志整理为故障码, 不额外发 CAN 帧) ---- */

/**
 * @brief  获取当前故障码: 优先级最高 (位序号最小) 的激活保护对应码
 * @retval BMS_FaultCode_t, BMS_FAULT_NONE = 无故障
 */
BMS_FaultCode_t BMS_Jbd_GetFaultCode(void);

/**
 * @brief  获取当前全部激活故障码列表
 * @param  codes   输出数组, 依次写入激活故障码 (BMS_FaultCode_t 值 1~13)
 * @param  max_cnt 数组容量, 传 BMS_PROT_NUM 可保证不截断
 * @retval 实际写入的故障码个数 (0 = 无故障); -1 = 参数错误
 */
int8_t BMS_Jbd_GetFaultList(uint8_t *codes, uint8_t max_cnt);

/**
 * @brief  故障判断: 0x102 保护标志非零即有故障
 * @note   均衡标志非零属正常工作状态, 不参与判断
 */
uint8_t BMS_Jbd_IsFault(void);

/**
 * @brief  取故障码描述文本 (用于日志打印/上位机透传)
 * @param  code 故障码 (BMS_FaultCode_t 值)
 * @retval 描述字符串; 无故障返回 "NONE", 码越界返回 "UNKNOWN"
 */
const char *BMS_Jbd_GetFaultDesc(uint8_t code);

/* ---- 常用换算辅助 (单位换算示例) ---- */
uint32_t BMS_Jbd_GetPackVoltage_mV(void);   /* 总电压 mV */
int32_t  BMS_Jbd_GetCurrent_mA(void);       /* 电流 mA, 充电为正 */
int16_t  BMS_Jbd_GetTemp_0p1C(uint8_t idx); /* 第 idx 个 NTC 温度 0.1℃ */
uint16_t BMS_Jbd_GetProdYear(void);         /* 生产日期-年 */
uint8_t  BMS_Jbd_GetProdMonth(void);        /* 生产日期-月 */
uint8_t  BMS_Jbd_GetProdDay(void);          /* 生产日期-日 */

#endif /* BMS_JBD_H */
