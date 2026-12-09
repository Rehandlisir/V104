/**
 ****************************************************************************************************
 * @file        espcan.h
 * @author      R9(V1.1)
 * @version     V1.1
 * @date        2023-06-06
 * @brief       CAN 驱动代码
 * @license    R9
 ****************************************************************************************************
 * @attention

 * 1, 优化can_send_msg函数, 新增发送超时处理机制
 ****************************************************************************************************
 */

#ifndef __CAN_H
#define __CAN_H

#include "./SYSTEM/sys/sys.h"
#include "./BSP/LSM6DS3TR/lsm6ds3dr.h"

 
#ifdef __cplusplus
extern "C" {
#endif

#define CAN1_DLC_SIZE(p)   \
    ((uint8_t)((p) <= 8U  ? (p) : \
               (p) <= 12U ? 12U : \
               (p) <= 16U ? 16U : \
               (p) <= 20U ? 20U : \
               (p) <= 24U ? 24U : \
               (p) <= 32U ? 32U : \
               (p) <= 48U ? 48U : 64U))
/*
 * CAN1 发送联合体 (字节布局, 小端):
 *  byte 0~5   : acc_x/acc_y/acc_z   加速度 ×100  (int16, 0.01 m/s²/LSB)
 *  byte 6~11  : gyr_x/gyr_y/gyr_z   角速度 ×100  (int16, 0.01 dps/LSB)
 *  byte 12~17 : pitch/roll/yaw      角度   ×100  (int16, 0.01°/LSB)
 *  byte 18~19 : 填充 0 (18字节 -> FD 20字节档位)
 */
typedef union {
    struct __attribute__((packed)) {
        //陀螺仪转换信息
        int16_t acc_x;
        int16_t acc_y;
        int16_t acc_z;
        int16_t gyr_x;
        int16_t gyr_y;
        int16_t gyr_z;
        int16_t pitch;
        int16_t roll;
        int16_t yaw;
    } fields;                                        /* 按字段访问 */
    uint8_t buffer[CAN1_DLC_SIZE(18)];               /* 按字节访问, 18字节 -> 20字节 FD 档位 */
} CAN1_TxData_t;

extern CAN1_TxData_t g_can1_tx;            /* 待周期发送的控制帧 */
extern FDCAN_HandleTypeDef hfdcan1;
uint8_t MX_FDCAN1_Init(void);
uint8_t FDCAN1_SendUnionData(uint32_t id);           /* 以联合体形式发送 g_can1_tx */
void FDCAN1_PackImuData(const LSM6DS3DR_DATA *data); /* IMU 数据 ×100 装入发送联合体 */
 
#ifdef __cplusplus
}
#endif
 
#endif 
 


