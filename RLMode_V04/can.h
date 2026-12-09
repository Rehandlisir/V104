/**
 * @file    can.h
 * @brief   STM32G474 双路 FDCAN 驱动 + 任务集成
 *
 * CAN1 = 系统 FDCAN (CAN FD, 仲裁 500K / 数据 2M, 单帧最多 64 字节)
 *        PA12=TX, PA11=RX, PA9=EN, PA8=ERR, PA10=STB
 *        ISR 按 ID 查节点表分发 memcpy 到各节点联合体实例, 业务直接读字段。
 *        MFCM 上行节点(ID=0x02)提供已清偏移的 joystic_x / joystic_y,
 *        供机械臂摇杆控制使用。
 * CAN2 = Agilex(松灵)机械臂专用接口 (经典 CAN2.0B 标准帧, 1Mbps, DLC=8)
 *        PB6=TX, PB5=RX, PD6=EN, PD5=ERR, PD7=STB
 *        ISR 收到反馈帧后直接调用 AgilexArm_RxParse() 更新机械臂状态缓存;
 *        下行指令由 agilex_arm.c 通过 ARM_CAN2_SendStd() 发出。
 *
 * 接收与解析全部在中断中完成, 主循环只保留周期发送/巡检任务。
 * 模块分层:
 *   can.c             双路底层驱动(时钟/GPIO/NVIC 在 MspInit 回调) + 发送任务
 *   agilex_arm.c      机械臂协议层(由 can.c 的 ISR 回调解析上行反馈)
 *   arm_joystick_movel.c 摇杆控臂业务(摇杆取自 CAN1 MFCM 上行数据)
 *
 * 主函数调用示例 (无参任务, 由外部时间片轮询调度, 推荐周期):
 *   CAN_Init();                // 上电调用一次
 *   while (1) {                // 时间片调度器
 *       // ---- 100ms 片 ----
 *       CAN1_TxTask();         // CAN1 发送 g_can1_tx
 *       CAN1_NodeMonitor_Task(); // CAN1 节点掉线巡检: 掉线清零该节点数据
 *       // 接收数据: CAN1 先 CAN1_NodeOnline(idx) 再读 g_xxx_rx_data.fields;
 *       //           CAN2 机械臂状态直接读 AgilexArm_GetStatus()
 *   }
 *
 * 前提与注意:
 *  1. 时钟已在工程其他位置初始化: SYSCLK=168MHz 且 FDCAN 内核时钟 =
 *     PCLK1=168MHz (RCC_PERIPHCLK_FDCAN 选 PCLK1), 位时序按该时钟写死;
 *  2. EN/STB 引脚在 MspInit 中配置并拉高一次, 运行期不再操作;
 *  3. HAL_FDCAN_MspInit / HAL_FDCAN_RxFifo0Callback 在 can.c 中实现,
 *     CubeMX 生成的 stm32g4xx_hal_msp.c 中如有 FDCAN_MspInit 须删除;
 *  4. stm32g4xx_it.c 中: FDCAN1_IT0_IRQHandler / FDCAN2_IT0_IRQHandler
 *     分别调用 SYS_CAN1_IRQHandler / ARM_CAN2_IRQHandler。
 */
#ifndef CAN_H
#define CAN_H

#include "./SYSTEM/sys/sys.h"
#include <stdint.h>
#include <stdbool.h>

#define ARM_CAN2_MAX_DLC     8U    /* CAN2 经典 CAN 单帧长度, 机械臂协议固定8字节 */
#define CAN1_MAX_DLC         64U   /* CAN1 CAN FD 单帧最大数据长度 */

/* ==================== CAN1 多节点联合体收发 ====================
 * 接收方无需知道发送方联合体内部定义: 线上只有 ID + DLC + 原始字节,
 * 接收方只需保证节点联合体 buffer 帧长与发送方实际发出的档位帧长一致。
 * 合理设计: 每个节点定义自己的联合体 (fields 按该节点协议,
 * buffer 大小 = 该节点档位帧长, 精确省 RAM); fields 与 buffer 共用内存,
 * ISR 按上行节点 ID 显式分发 memcpy 到实例 buffer 即更新 fields 字段视图。
 *
 * 业务读取示例:
 *   if (CAN1_NodeOnline(CAN1_NODE_MFCM)) {
 *       int16_t x = g_mfcm_rx_data.fields.joystic_x;
 *   }
 *
 * 新增一个节点四处改动 (can.h / can.c 须同步):
 *   1. 本文件: 定义该节点联合体类型 + extern 实例, ID 宏,
 *      并在 Can1_NodeIdx_t 枚举中加一项 (CAN1_NODE_NBR 自动加 1);
 *   2. can.c: 定义实例;
 *   3. can.c: s_can1_filter_ids[] 加该节点 ID (顺序与枚举一致);
 *   4. can.c: Can1_RxFifo0ToNodes() 的 switch 加一个 case (CAN1_DISPATCH)。
 *   (G4 每实例最多 28 个标准过滤器元素) */

/* 编译期工具: 有效载荷字节数 -> FD 档位帧长 (1~8 原值, 其余向上取整) */


/* FDCAN1节点ID宏 */
#define PM_Node_ID            0x01
#define MFCM_CAN1_Node_ID     0x02
#define ESP_Node_ID           0x03
#define RK3588_Node_ID        0x04
#define PLM_node_ID           0x05 
#define RLM_node_ID           0x06//本机节点
#define AMOLED_Node_ID        0x07


#define CAN1_DLC_SIZE(p)   \
    ((uint8_t)((p) <= 8U  ? (p) : \
               (p) <= 12U ? 12U : \
               (p) <= 16U ? 16U : \
               (p) <= 20U ? 20U : \
               (p) <= 24U ? 24U : \
               (p) <= 32U ? 32U : \
               (p) <= 48U ? 48U : 64U))


 /* RLM_node_Data节点 FDCAN1 下行控制数据联合体 () */
typedef union {
    struct __attribute__((packed)) {
        uint16_t A;         
        int16_t  c;              
        uint16_t r;        
        uint16_t f;             
        uint16_t M;                
        uint16_t g;                      
        uint8_t  b;                
    
        uint8_t  Liftr;
        uint8_t  Leatr;
        uint8_t  Legrestr;
        uint8_t  supportr;
        int16_t  seat;
        uint16_t h;
        
    } fields;
    uint8_t buffer[CAN1_DLC_SIZE(21)];
} RLM_node_Data;

/*FDCAN1 上行PM数据*/
typedef union {
    struct __attribute__((packed)) {
    uint8_t PM_Battery_Level;
	uint16_t PM_carVelocity;
	uint8_t PM_car_ChargeState;
	uint8_t PM_M1brake_state;
	uint8_t PM_M2brake_state;
	uint8_t PM_ErrorID;
	uint8_t PM_LocalOpState;
	uint16_t PM_total_mileage;
    uint16_t PM_Trip_Mileage;
    uint16_t PM_Module_Temperature;
    } fields;                                        /* 按字段访问 */
    uint8_t buffer[CAN1_DLC_SIZE(14)];               /* 按字节访问, FD 档位 */
} PM_node_Data;

/*FDCAN1 上行MFCM数据*/
typedef union {
    struct __attribute__((packed)) {
        uint8_t  OnOff_Sta;
        int16_t  joystic_x;
        int16_t  joystic_y;
        uint8_t  pos_key;
        uint8_t  doufly_keySta;
        int16_t  accel_x;
        int16_t  accel_y;
        uint8_t  main_light_keySta;
        uint8_t  hor_keySta;
        uint8_t  accel_z;
        uint8_t  speed_incressKeySta;
        uint8_t  speed_decressKeySta;
        int16_t  gyro_x;
        int16_t  gyro_y;
        int16_t  barometric_pressure;
        int16_t  altitude;
        int16_t  gyro_z;
        uint8_t  media_volume;
        uint8_t  Cus_funcKey_Sta;
        int16_t  mag_x;
        int16_t  mag_y;
        int16_t  mag_z;
        uint8_t  JSM_ERROR_CODE;
    } fields;                                        /* 按字段访问 */
    uint8_t buffer[CAN1_DLC_SIZE(35)];               /* 按字节访问, FD 档位 */
} MFCM_CAN1_node_Data;




/*FDCAN1 上行ESP节点数据*/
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
    uint8_t buffer[CAN1_DLC_SIZE(18)];               /* 按字节访问,  FD 档位 */
} ESP_node_Data;

/*FDCAN1 上行RK3576节点数据*/
typedef union {
    struct __attribute__((packed)) {
	uint8_t Rk_powerState;
	uint8_t Rk_Bluetooth_State;
	int16_t RK_RemoteJoystic_X;
	int16_t RK_RemoteJoystic_Y;
	uint8_t RK_RemoteJoystic_zeroState;
	uint8_t RK_Profile_Cmd;
	uint8_t RK_Mode_Cmd;
	uint8_t RK_VelocityLevel_Cmd;
	uint8_t RK_Antipinch_Safety_State;
	uint8_t RK_SOS_state;
	uint8_t RK_Position_light_Cmd;
	uint8_t SYS_ERROR_ID;
	uint8_t Posture_CategoryCMD;
	uint8_t Posture_DirectionCMD;
	uint8_t RK_Main_HeadlightCmd;
	uint8_t RK_Left_turnSinal_Cmd;
	uint8_t RK_Right_turnSinal_Cmd;
	uint8_t RK_Hazard_Warning_LightCmd;
	uint8_t RK_HornCmd;
    uint8_t RK_voiceObject;
    uint8_t RK_voiceOpration;
    uint8_t RK_customkey;
    } fields;                                        /* 按字段访问 */
    uint8_t buffer[CAN1_DLC_SIZE(24)];               /* 按字节访问, FD 档位 */
} RK3576_node_Data;

/*FDCAN1 上行PLM节点数据*/
typedef union {
    struct __attribute__((packed)) {
        //电池信息
        uint16_t pack_voltage_10mV;          /* 总电压, 单位 10mV */
        int16_t  current_10mA;               /* 电流, 单位 10mA, 充电为正, 放电为负 */
        uint16_t remaining_cap_10mAh;        /* 剩余容量, 单位 10mAh */
        uint16_t full_cap_10mAh;             /* 充满容量, 单位 10mAh */
        uint16_t cycle_count;                /* 放电循环次数 */
        uint16_t rsoc;                       /* 剩余容量百分比 % */
        uint8_t  bmsFaultCode;                /*bms 错误码*/
        //推杆及座椅数据信息
        uint8_t  Lift_driver_error;
        uint8_t  Leat_driver_error;
        uint8_t  Legrest_driver_error;
        uint8_t  support_driver_error;
        int16_t  seat_angle;/*座板角度*/
        uint16_t lifting_height;/*举升高度*/
        
    } fields;
    uint8_t buffer[CAN1_DLC_SIZE(21)];
} PLM_node_Data;


/*FDCAN1 上行AMOLED 节点数据*/
typedef union {
    struct __attribute__((packed)) {
    uint8_t  media_volume;
    uint8_t  touch_state;
    } fields;
    uint8_t buffer[CAN1_DLC_SIZE(2)];
} AMOLED_node_Data;



extern RLM_node_Data g_can1_tx;            /* 待周期发送的控制帧,ID=0x06 */

extern PM_node_Data            g_pm_rx_data;      /* CAN11上行, ID=0x01 */
extern MFCM_CAN1_node_Data     g_mfcm_rx_data;   /* CAN11上行, ID=0x02 */
extern ESP_node_Data           g_esp_rx_data;    /* CAN11上行, ID=0x03 */
extern RK3576_node_Data        g_rk_rx_data;     /* CAN11上行, ID=0x04 */
extern PLM_node_Data           g_plm_rx_data;    /* CAN1上行, ID=0x05 */
extern AMOLED_node_Data        g_amoled_rx_data; /* CAN11上行, ID=0x07 */

/* 节点接收下标枚举: 顺序须与 can.c 的 s_can1_filter_ids[] / ISR 分发一致;
 * CAN1_NODE_NBR 为节点总数 */
typedef enum {
    CAN1_NODE_PM = 0,       /* ID 0x01 */
    CAN1_NODE_MFCM,         /* ID 0x02 */
    CAN1_NODE_ESP,          /* ID 0x03 */
    CAN1_NODE_RK3576,       /* ID 0x04 */
    CAN1_NODE_PLM,          /* ID 0x05 */
    CAN1_NODE_AMOLED,       /* ID 0x07 */
    CAN1_NODE_NBR           /* 节点总数 */
} Can1_NodeIdx_t;

/** @brief 节点报文 ID 转接收下标, 无效 ID 返回 CAN1_NODE_NBR */
uint8_t CAN1_NodeIndexOf(uint16_t id);


#define CAN1_NODE_TIMEOUT_MS 1000U     /* 节点超过该时间无帧判离线 */



/* ==================== 无参任务 API (主函数调用) ==================== */

/** @brief 两路 FDCAN 初始化: 底层(位时序/过滤器/启动) + MspInit(时钟/GPIO/NVIC) */
HAL_StatusTypeDef CAN_Init(void);

/** @brief CAN1 发送任务: 发送 g_can1_tx 一帧, 推荐外部 100ms 调度 */
void CAN1_TxTask(void);

/**
 * @brief  CAN1 节点在线巡检任务: 超时判掉线, 置离线并清零该节点数据
 *         (仅掉线瞬间执行一次), 推荐外部 100ms 调度
 */
void CAN1_NodeMonitor_Task(void);

/* ==================== 查询与通用接口 ==================== */

/**
 * @brief  CAN1 节点 idx (Can1_NodeIdx_t) 是否在线
 * @note   读监控标志: ISR 收帧置位, CAN1_NodeMonitor_Task 超时清除;
 *         掉线后对应节点联合体已被清零, 勿直接绕过本接口读旧数据
 */
uint8_t CAN1_NodeOnline(uint8_t idx);

/** @brief CAN1 通用 FD 帧发送 (FD+BRS, 数据段 2M), len 0~64 */
HAL_StatusTypeDef CAN1_SendData(uint32_t id, const uint8_t *data, uint8_t len);

/**
 * @brief  CAN2 机械臂专用下行发送: 经典 CAN 标准帧, 等待 TX FIFO 空位, dlc 0~8
 * @note   agilex_arm.c 的 AgilexArm_CAN_Send() 使用它下发 1Mbps/DLC=8 指令帧
 */
HAL_StatusTypeDef ARM_CAN2_SendStd(uint16_t std_id, const uint8_t *data, uint8_t dlc);

/** @brief HAL DataLength 编码转真实字节数 (0~64), ISR 解析帧头用 */
uint8_t FDCAN_DlcToBytes(uint32_t hal_data_length);

/* ==================== 中断服务入口 ==================== */

/** @brief 在 stm32g4xx_it.c 的 FDCAN1_IT0_IRQHandler() 中调用 */
void SYS_CAN1_IRQHandler(void);

/** @brief 在 stm32g4xx_it.c 的 FDCAN2_IT0_IRQHandler() 中调用 */
void ARM_CAN2_IRQHandler(void);

/** @brief 读 PD5/PA8 (收发器 ERR 输入), true = 收发器报错 */
uint8_t ARM_CAN2_TransceiverHasError(void);
uint8_t SYS_CAN1_TransceiverHasError(void);

#endif /* CAN_H */
