/**
 ****************************************************************************************************
 * @file        recliner.h
 * @brief       调角器(6路)上位机通信协议 —— 下位机端头文件
 *
 *  帧格式:  AA 55 | CMD | LEN | PAYLOAD[LEN] | CRC16_L | CRC16_H
 *           CRC16 = Modbus CRC16, 计算范围 = CMD + LEN + PAYLOAD, 低字节在前
 *
 *  上位机 -> 下位机:
 *      0x01 点动控制    PAYLOAD: ch(1) dir(1) speed(1)   dir: 0=停止 1=正转 2=反转
 *      0x02 零点标定    PAYLOAD: ch(1)                   点一次发一次
 *      0x03 总急停      PAYLOAD: en(1)                   1=急停 0=解除
 *      0x04 查询状态    PAYLOAD: 无                      请求下位机立即上报一帧
 *      0x05 设置上报周期 PAYLOAD: period_ms(uint16,小端)  0=关闭自动上报
 *      0x06 清除故障    PAYLOAD: ch(1)                   0xFF=全部通道
 *      0x07 设置编码器值 PAYLOAD: ch(1) cnt(int32,小端)
 *
 *  下位机 -> 上位机:
 *      0x81 状态上报    PAYLOAD: N * 12 字节通道状态结构体(见 rc_ch_t 的序列化顺序)
 *      0x82 命令应答    PAYLOAD: src_cmd(1) ch(1) result(1)
 *      0x83 文本日志    PAYLOAD: 字符串
 ****************************************************************************************************
 */

#ifndef __RECLINER_H
#define __RECLINER_H

#include "./SYSTEM/sys/sys.h"

#define RC_CH_NUM           6               /* 通道数量(6路调角器) */

#define RC_SOF1             0xAA            /* 帧头1 */
#define RC_SOF2             0x55            /* 帧头2 */
#define RC_PAYLOAD_MAX      128             /* 负载最大长度 */
#define RC_FRAME_MAX        (4 + RC_PAYLOAD_MAX + 2)

/* ---------------- 命令字 ---------------- */
#define CMD_JOG             0x01            /* 点动控制 */
#define CMD_ZERO            0x02            /* 零点标定 */
#define CMD_ESTOP           0x03            /* 总急停 */
#define CMD_QUERY           0x04            /* 查询状态 */
#define CMD_SET_PERIOD      0x05            /* 设置自动上报周期 */
#define CMD_CLR_ERR         0x06            /* 清除故障 */
#define CMD_SET_ENC         0x07            /* 设置编码器计数值 */

#define RPT_STATUS          0x81            /* 状态上报 */
#define RPT_ACK             0x82            /* 命令应答 */
#define RPT_LOG             0x83            /* 文本日志 */

/* ---------------- 应答结果 ---------------- */
#define RC_RES_OK           0               /* 执行成功 */
#define RC_RES_PARAM        1               /* 参数错误 */
#define RC_RES_CH           2               /* 通道号无效 */
#define RC_RES_ESTOP        3               /* 急停中, 拒绝执行 */
#define RC_RES_BUSY         4               /* 忙(正在标定等) */
#define RC_RES_CMD          5               /* 不支持的命令 */

/* ---------------- 方向 ---------------- */
#define RC_DIR_STOP         0
#define RC_DIR_FWD          1               /* 正转 */
#define RC_DIR_REV          2               /* 反转 */

/* ---------------- 运行状态 state 位定义 ---------------- */
#define RC_ST_FWD           0x01            /* bit0: 正在正转 */
#define RC_ST_REV           0x02            /* bit1: 正在反转 */
#define RC_ST_ZEROING       0x04            /* bit2: 零点标定执行中 */
#define RC_ST_ESTOP         0x08            /* bit3: 急停生效中 */
#define RC_ST_ZEROED        0x10            /* bit4: 已完成零点标定 */
#define RC_ST_ENABLE        0x20            /* bit5: 驱动器使能 */

/* ---------------- 故障 err 位定义 ---------------- */
#define RC_ERR_OC           0x0001          /* bit0: 过流 */
#define RC_ERR_OV           0x0002          /* bit1: 过压 */
#define RC_ERR_UV           0x0004          /* bit2: 欠压 */
#define RC_ERR_STALL        0x0008          /* bit3: 堵转/过载 */
#define RC_ERR_ENC          0x0010          /* bit4: 编码器异常 */
#define RC_ERR_COMM         0x0020          /* bit5: 驱动通讯超时 */
#define RC_ERR_NOZERO       0x0040          /* bit6: 未标定零点 */
#define RC_ERR_OT           0x0080          /* bit7: 过温 */
#define RC_ERR_DRV          0x0100          /* bit8: 驱动硬件故障 */
#define RC_ERR_LIMIT        0x0200          /* bit9: 限位触发 */


/**
 * @brief  单个通道的实时数据(下位机自己更新, 协议层只负责打包发送)
 * @note   序列化顺序固定为: ch, state, err, volt_mv, curr_ma, enc (共12字节, 小端)
 */
typedef struct
{
    uint8_t  ch;                            /* 通道号 0~5 */
    uint8_t  state;                         /* 运行状态, 见 RC_ST_xxx */
    uint16_t err;                           /* 故障标志, 见 RC_ERR_xxx */
    uint16_t volt_mv;                       /* 电压, 单位 mV   (例如 24000 = 24.000V) */
    uint16_t curr_ma;                       /* 电流, 单位 mA   (例如 1500  = 1.500A)  */
    int32_t  enc;                           /* 编码器计数(有符号, 可正可负) */
} rc_ch_t;

extern rc_ch_t g_rc_ch[RC_CH_NUM];          /* 6路通道实时数据(用户的驱动代码直接改这里) */


/* ---------------- 用户需要实现的回调函数(默认 __weak 空实现, 可在 main.c 里重写) ---------------- */
void rc_on_jog(uint8_t ch, uint8_t dir, uint8_t speed);     /* 点动: dir=0停止 1正转 2反转, speed=0~100 */
void rc_on_zero(uint8_t ch);                                /* 零点标定: 只通知一次, 具体逻辑用户自己写 */
void rc_on_estop(uint8_t en);                               /* 总急停: 1=急停 0=解除 */
void rc_on_clr_err(uint8_t ch);                             /* 清除故障: 0xFF=全部 */
void rc_on_set_period(uint16_t period_ms);                  /* 设置自动上报周期: 0=关闭 */
void rc_on_set_enc(uint8_t ch, int32_t cnt);                /* 设置编码器当前值 */


/* ---------------- 协议层 API ---------------- */
void     rc_init(void);                                     /* 协议初始化(usart_init 之后调用) */
void     rc_poll(void);                                     /* 主循环里循环调用: 解析串口收到的数据 */
void     rc_task(void);                                     /* 主循环里循环调用: 周期性自动上报 */
void     rc_report_status(void);                            /* 立即上报一次全部通道状态 */
void     rc_send_ack(uint8_t src_cmd, uint8_t ch, uint8_t res);
void     rc_send_log(const char *str);                      /* 发送文本日志到上位机 */
void     rc_send_frame(uint8_t cmd, uint8_t *payload, uint8_t len);
uint16_t rc_crc16(uint8_t *buf, uint16_t len);              /* Modbus CRC16 */

#endif
