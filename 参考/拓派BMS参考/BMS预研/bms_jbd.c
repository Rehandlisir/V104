/**
 * @file    bms_jbd.c
 * @brief   JBD BMS CAN 协议字段读取与解析实现
 *
 * 解析规则均来自《CAN通讯协议定义--JBD.pdf》:
 *  - 所有应答帧: 前 N 字节为数据, 末尾 2 字节为 CRC-16 校验,
 *    CRC 覆盖前面全部数据字节 (多项式 0xA001, 初值 0xFFFF, 与 Modbus 相同)
 *  - 多字节字段高字节在前 (大端)
 *  - CRC 在帧内的字节序文档未明确, 且文档两种算法结果互为字节镜像
 *    (官方注释称"完全一致"有误, 已实测 5000 组数据验证), 校验时同时
 *    兼容两种排列
 */
#include "./BSP/SYS_BMS/bms_jbd.h"
#include "./BSP/Can_Driver/can.h"

/* ============================ 可配置参数 ============================ */

/* 查询任务无内部节拍, 由外部时间片调度器按周期调用 (推荐 100ms/次) */
#define BMS_ONLINE_TIMEOUT_MS   2000U   /* 超过该时间无应答则判离线 */
#define BMS_FRAME_TIMEOUT_MS    2000U   /* 单帧数据有效期 */
#define BMS_QUERY_DATA          0x5AU   /* 查询指令推荐携带数据 */
#define BMS_QUERY_COUNT         9U      /* 轮询帧数, 见 s_query_table */

/* ============================ CRC-16 ============================ */

#define CRC16_POLY 0xA001U

/**
 * @brief  CRC-16 (X^16+X^15+X^2+1, 即 0xA001 反射多项式, 初值 0xFFFF)
 *         与文档逐位版 Check_CRC16 完全一致; 文档查表版 crc16() 的返回值
 *         是本函数结果的字节交换 (实测验证), 见 BMS_FrameCrcOk
 */
static uint16_t BMS_Crc16(const uint8_t *msg, uint16_t len)
{
    uint16_t crc = 0xFFFFU;
    uint8_t  i;

    while (len--) {
        crc ^= (uint16_t)(*msg++);
        for (i = 0; i < 8U; i++) {
            if (crc & 0x0001U) {
                crc = (crc >> 1) ^ CRC16_POLY;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

/**
 * @brief  校验应答帧: 末尾 2 字节为 CRC, 覆盖前面全部数据字节
 * @note   0x104 帧文档描述"BATE2~3 为 BYTE1~BYTE2 的校验"应为笔误,
 *         实际按"前 DLC-2 字节计算 CRC"统一处理。
 *         文档"计算方法1"(位运算)返回 wCRC, "计算方法2"(查表)返回
 *         clc = (hi<<8)|lo, 两者互为字节镜像; 再叠加帧内高/低字节在前的
 *         差异, 不同 BMS 固件可能采用不同排列。这里同时接受 calc 与字节
 *         交换后的 calc, 避免固件差异导致全部应答被判 CRC 错误而丢弃。
 *         若已用实测帧确认字节序, 可删去 calc_sw 分支收紧校验。
 */
static uint8_t BMS_FrameCrcOk(const uint8_t *data, uint8_t dlc)
{
    uint16_t calc, calc_sw, recv;

    if (dlc < 4U) {          /* 至少 2 字节数据 + 2 字节 CRC */
        return 0;
    }
    calc    = BMS_Crc16(data, (uint16_t)(dlc - 2U));
    calc_sw = (uint16_t)((uint16_t)(calc << 8) | (uint16_t)(calc >> 8));
    recv    = (uint16_t)((uint16_t)data[dlc - 2U] << 8) | data[dlc - 1U];
    return (calc == recv) || (calc_sw == recv);
}

/* ============================ 内部状态 ============================ */

static BMS_JbdData_t s_bms;
static uint8_t s_query_index = 0;       /* 当前轮询到的查询帧序号 */
static uint8_t s_rx_ever = 0;           /* 是否收到过任意有效应答 (防止上电误判在线) */

/* 查询 ID 表: 本电池 8 串 / 3 个 NTC 探头 (厂家确认),
 * 0x106 (NTC4~6) 与 0x10A~0x110 (Cell10 以上) 无数据, 不轮询 */
static const uint16_t s_query_table[BMS_QUERY_COUNT] = {
    0x100U, 0x101U, 0x102U, 0x103U, 0x104U, 0x105U,
    0x107U, 0x108U, 0x109U
};

/* ============================ 帧解析 ============================ */

/* 小工具: 大端取 16 位 */
static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

/**
 * @brief  解析一帧 BMS 应答 (已通过 CRC 校验)
 */
static void BMS_ParseFrame(uint16_t id, const uint8_t *d, uint8_t dlc)
{
    uint32_t now = HAL_GetTick();
    uint8_t i;

    /* 有效应答: 标记已通信过并刷新在线时间戳 */
    s_rx_ever = 1;
    s_bms.last_rx_tick = now;
    if ((id >= BMS_ID_BASIC_INFO) && (id <= BMS_ID_CELL_LAST)) {
        s_bms.frame_tick[id - BMS_ID_BASIC_INFO] = now;
    }

    switch (id) {

    /* BYTE0~1 总电压 10mV; BYTE2~3 电流 10mA(有符号, 充正放负);
       BYTE4~5 剩余容量 10mAh */
    case BMS_ID_BASIC_INFO:
        if (dlc >= 8U) {
            s_bms.pack_voltage_10mV   = be16(&d[0]);
            g_can1_tx.fields.pack_voltage_10mV =BMS_Jbd_GetPackVoltage_mV();
            s_bms.current_10mA        = (int16_t)be16(&d[2]);
            g_can1_tx.fields.current_10mA = BMS_Jbd_GetCurrent_mA();
            s_bms.remaining_cap_10mAh = be16(&d[4]);
            g_can1_tx.fields.remaining_cap_10mAh =s_bms.remaining_cap_10mAh*10;
        }
        break;

    /* BYTE0~1 充满容量 10mAh; BYTE2~3 循环次数; BYTE4~5 RSOC(%) */
    case BMS_ID_CAPACITY_INFO:
        if (dlc >= 8U) {
            s_bms.full_cap_10mAh = be16(&d[0]);
            g_can1_tx.fields.full_cap_10mAh = (uint16_t)(s_bms.full_cap_10mAh*10);
            s_bms.cycle_count    = be16(&d[2]);
            g_can1_tx.fields.cycle_count =s_bms.cycle_count;
            s_bms.rsoc           = be16(&d[4]);
            g_can1_tx.fields.rsoc = s_bms.rsoc;
        }
        break;

    /* BYTE0~1 cell1~16 均衡标志; BYTE2~3 cell17~32 均衡标志;
       BYTE4~5 保护标志 (注 1) */
    case BMS_ID_BALANCE_PROTECT:
        if (dlc >= 8U) {
            s_bms.balance_status    = be16(&d[0]);   /* cell1~16 */
            s_bms.balance_status_h  = be16(&d[2]);   /* cell17~32 */
            s_bms.protection_status = be16(&d[4]);
        }
        break;

    /* BYTE0~1 MOS 状态 (注 2); BYTE2~3 生产日期 (注 3); BYTE4~5 软件版本 */
    case BMS_ID_MOS_DATE_VER:
        if (dlc >= 8U) {
            s_bms.mos_status     = be16(&d[0]);
            s_bms.prod_date_raw  = be16(&d[2]);
            s_bms.fw_version     = be16(&d[4]);
        }
        break;

    /* BYTE0 电池串数; BYTE1 NTC 探头数 (本帧 DLC=4) */
    case BMS_ID_CELL_NTC_COUNT:
        if (dlc >= 4U) {
            s_bms.cell_count = d[0];
            s_bms.ntc_count  = d[1];
        }
        break;

    /* BYTE0~1/2~3/4~5 NTC1~3 温度, 0.1K, 值 = 2731 + T*10 (注 4)
       本电池仅 3 探头, 0x106 不轮询, 此处越界下标防御性跳过 */
    case BMS_ID_NTC_1_3:
    case BMS_ID_NTC_4_6:
        if (dlc >= 8U) {
            uint8_t base = (id == BMS_ID_NTC_1_3) ? 0U : 3U;
            for (i = 0; i < 3U; i++) {
                if ((uint8_t)(base + i) < BMS_NTC_MAX) {
                    s_bms.ntc_temp_0p1C[base + i] = (int16_t)be16(&d[i * 2U]) - 2731;
                }
            }
        }
        break;

    default:
        /* 0x107~0x109: Cell1~9 电压, 每帧 3 串, 单位 mV;
           本电池 8 串, 0x109 第 3 串 (下标 8) 越界跳过 */
        if ((id >= BMS_ID_CELL_FIRST) && (id <= BMS_ID_CELL_LAST) && (dlc >= 8U)) {
            uint8_t base = (uint8_t)(id - BMS_ID_CELL_FIRST) * 3U;
            for (i = 0; i < 3U; i++) {
                if ((uint8_t)(base + i) < BMS_CELL_MAX) {
                    s_bms.cell_voltage_mV[base + i] = be16(&d[i * 2U]);
                }
            }
        }
        break;
    }
}

/**
 * @brief  解析一帧 BMS 应答 (由 can.c 的 FDCAN2 RX FIFO0 中断回调逐帧调用)
 * @note   流程: 按 ID 筛选 (0x100~0x109) -> CRC 校验 -> 字段解析;
 *         经典 CAN 最多 8 字节, CRC 最多算 6 字节, ISR 负担极小
 */
void BMS_Jbd_ParseRxFrame(uint16_t std_id, const uint8_t *data, uint8_t dlc)
{
    if ((std_id < BMS_ID_BASIC_INFO) || (std_id > BMS_ID_CELL_LAST)) {
        return;                          /* 只处理 0x100~0x109 应答 */
    }
    if (!BMS_FrameCrcOk(data, dlc)) {
        return;                          /* CRC 错误, 丢弃 */
    }
    BMS_ParseFrame(std_id, data, dlc);
}

/* ============================ 对外接口 ============================ */

/**
 * @brief  清零 BMS 解析状态 (CAN 底层由 can.c 的 CAN_Init() 统一初始化)
 */
void BMS_Jbd_Init(void)
{
    uint8_t i;

    for (i = 0; i < BMS_NTC_MAX; i++) {
        s_bms.ntc_temp_0p1C[i] = INT16_MIN;   /* 标记无效 */
    }
    for (i = 0; i < BMS_FRAME_COUNT; i++) {
        s_bms.frame_tick[i] = 0U;             /* 0 = 从未收到该帧 */
    }
    s_rx_ever           = 0;
    s_bms.last_rx_tick  = 0U;
    s_query_index       = 0;
}

/**
 * @brief  BMS 查询发送任务 (无参, 每次调用发送一帧查询指令并轮询到下一个 ID)
 *         查询机制: BMS 收到指令才应答, 轮询 s_query_table (9 帧);
 *         无内部节拍, 由外部时间片调度器按周期调用 (推荐 100ms/次)
 */
void BMS_Jbd_QueryTask(void)
{
    static const uint8_t query_data = BMS_QUERY_DATA;  /* 避免 C99 复合字面量的编译器兼容问题 */

    (void)BMS_CAN2_SendStd(s_query_table[s_query_index], &query_data, 1U);

    s_query_index++;
    if (s_query_index >= BMS_QUERY_COUNT) {
        s_query_index = 0;
    }
}

const BMS_JbdData_t *BMS_Jbd_GetData(void)
{
    return &s_bms;
}

uint8_t BMS_Jbd_IsOnline(void)
{
    /* last_rx_tick 初值为 0, 若不加 s_rx_ever, 上电后 2s 内会误判为在线 */
    return s_rx_ever &&
           ((HAL_GetTick() - s_bms.last_rx_tick) < BMS_ONLINE_TIMEOUT_MS);
}

uint8_t BMS_Jbd_FrameValid(uint16_t frame_id)
{
    uint32_t tick;

    if ((frame_id < BMS_ID_BASIC_INFO) || (frame_id > BMS_ID_CELL_LAST)) {
        return 0;
    }
    tick = s_bms.frame_tick[frame_id - BMS_ID_BASIC_INFO];
    /* tick == 0 表示该帧从未收到过, 原来直接用 (now-0)<2000 会误判有效 */
    return (tick != 0U) && ((HAL_GetTick() - tick) < BMS_FRAME_TIMEOUT_MS);
}

/* ============================ 故障码整理 ============================ */
/*
 * 0x102 保护标志照常由 BMS_ParseFrame 读取到 protection_status,
 * 此处仅做内部整理: 把位组合映射为故障码 (BMS_FaultCode_t),
 * 每个故障码对应一种故障状态, 供上层查询/上报, 不额外发送 CAN 帧。
 */

/* 故障码映射表: 下标 i 对应故障码 (i+1), 掩码对应 BMS_ProtFlag_t 中 bit i */
typedef struct {
    uint16_t    mask;    /* 保护标志位掩码 */
    const char *desc;    /* 描述文本 */
} BMS_FaultMap_t;

static const BMS_FaultMap_t s_fault_map[BMS_PROT_NUM] = {
    { BMS_PROT_CELL_OV,       "CELL_OV"       },  /* 码 1: 单体过压保护 */
    { BMS_PROT_CELL_UV,       "CELL_UV"       },  /* 码 2: 单体欠压保护 */
    { BMS_PROT_PACK_OV,       "PACK_OV"       },  /* 码 3: 整组过压保护 */
    { BMS_PROT_PACK_UV,       "PACK_UV"       },  /* 码 4: 整组欠压保护 */
    { BMS_PROT_CHG_OT,        "CHG_OT"        },  /* 码 5: 充电过温保护 */
    { BMS_PROT_CHG_UT,        "CHG_UT"        },  /* 码 6: 充电低温保护 */
    { BMS_PROT_DSG_OT,        "DSG_OT"        },  /* 码 7: 放电过温保护 */
    { BMS_PROT_DSG_UT,        "DSG_UT"        },  /* 码 8: 放电低温保护 */
    { BMS_PROT_CHG_OC,        "CHG_OC"        },  /* 码 9: 充电过流保护 */
    { BMS_PROT_DSG_OC,        "DSG_OC"        },  /* 码10: 放电过流保护 */
    { BMS_PROT_SHORT_CIRCUIT, "SHORT_CIRCUIT" },  /* 码11: 短路保护 */
    { BMS_PROT_AFE_ERROR,     "AFE_ERROR"     },  /* 码12: 前端检测 IC 错误 */
    { BMS_PROT_MOS_LOCK,      "MOS_LOCK"      },  /* 码13: 软件锁定 MOS */
};

BMS_FaultCode_t BMS_Jbd_GetFaultCode(void)
{
    uint8_t i;

    /* 按位序号从小到大扫描, 返回优先级最高的激活故障码 */
    for (i = 0; i < BMS_PROT_NUM; i++) {
        if (s_bms.protection_status & s_fault_map[i].mask) {
            return (BMS_FaultCode_t)(i + 1U);
        }
    }
    return BMS_FAULT_NONE;
}

int8_t BMS_Jbd_GetFaultList(uint8_t *codes, uint8_t max_cnt)
{
    uint8_t i;
    int8_t  cnt = 0;

    if (codes == NULL) {
        return -1;
    }

    for (i = 0; (i < BMS_PROT_NUM) && (cnt < (int8_t)max_cnt); i++) {
        if (s_bms.protection_status & s_fault_map[i].mask) {
            codes[cnt++] = (uint8_t)(i + 1U);    /* 故障码 = 位序号 + 1 */
        }
    }
    return cnt;
}

uint8_t BMS_Jbd_IsFault(void)
{
    return s_bms.protection_status != 0U;
}

const char *BMS_Jbd_GetFaultDesc(uint8_t code)
{
    if (code == BMS_FAULT_NONE) {
        return "NONE";
    }
    if ((code > BMS_PROT_NUM) || (s_fault_map[code - 1U].mask == 0U)) {
        return "UNKNOWN";
    }
    return s_fault_map[code - 1U].desc;
}

/* ============================ 换算辅助 ============================ */

uint32_t BMS_Jbd_GetPackVoltage_mV(void)
{
    return (uint32_t)s_bms.pack_voltage_10mV * 10U;
}

int32_t BMS_Jbd_GetCurrent_mA(void)
{
    return (int32_t)s_bms.current_10mA * 10;
}

int16_t BMS_Jbd_GetTemp_0p1C(uint8_t idx)
{
    if (idx >= BMS_NTC_MAX) {
        return INT16_MIN;
    }
    return s_bms.ntc_temp_0p1C[idx];
}

/* 生产日期解析 (注 3): 高 7 位年(相对 2000), 中 4 位月, 低 5 位日 */
uint16_t BMS_Jbd_GetProdYear(void)
{
    return (uint16_t)(2000U + (s_bms.prod_date_raw >> 9));
}

uint8_t BMS_Jbd_GetProdMonth(void)
{
    return (uint8_t)((s_bms.prod_date_raw >> 5) & 0x0FU);
}

uint8_t BMS_Jbd_GetProdDay(void)
{
    return (uint8_t)(s_bms.prod_date_raw & 0x1FU);
}

