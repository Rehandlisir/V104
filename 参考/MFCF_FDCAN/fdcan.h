#ifndef __CAN_H
#define __CAN_H

#include "./SYSTEM/sys/sys.h"

/******************************************************************************************/
/* FDCAN2 引脚 定义 【完全保留不动】*/
#define CAN2_RX_GPIO_PORT                GPIOB
#define CAN2_RX_GPIO_PIN                 GPIO_PIN_12
#define CAN2_RX_GPIO_CLK_ENABLE()        do{ __HAL_RCC_GPIOB_CLK_ENABLE(); }while(0)

#define CAN2_TX_GPIO_PORT                GPIOB
#define CAN2_TX_GPIO_PIN                 GPIO_PIN_13
#define CAN2_TX_GPIO_CLK_ENABLE()        do{ __HAL_RCC_GPIOB_CLK_ENABLE(); }while(0)

/*FDCAN1 引脚定义 【完全保留原有IO宏】*/
#define CAN1_RX_GPIO_PORT                GPIOA
#define CAN1_RX_GPIO_PIN                 GPIO_PIN_11
#define CAN1_RX_GPIO_CLK_ENABLE()        do{ __HAL_RCC_GPIOA_CLK_ENABLE(); }while(0)

#define CAN1_TX_GPIO_PORT                GPIOA
#define CAN1_TX_GPIO_PIN                 GPIO_PIN_12
#define CAN1_TX_GPIO_CLK_ENABLE()        do{ __HAL_RCC_GPIOA_CLK_ENABLE(); }while(0)

#define CAN1_EN_GPIO_PORT                GPIOB
#define CAN1_EN_GPIO_PIN                 GPIO_PIN_15
#define CAN1_EN_GPIO_CLK_ENABLE()        do{ __HAL_RCC_GPIOB_CLK_ENABLE(); }while(0)

#define CAN1_STB_GPIO_PORT               GPIOB
#define CAN1_STB_GPIO_PIN                GPIO_PIN_14
#define CAN1_STB_GPIO_CLK_ENABLE()       do{ __HAL_RCC_GPIOB_CLK_ENABLE(); }while(0)

#define CAN1_ERR_GPIO_PORT               GPIOG
#define CAN1_ERR_GPIO_PIN                GPIO_PIN_7
#define CAN1_ERR_GPIO_CLK_ENABLE()       do{ __HAL_RCC_GPIOG_CLK_ENABLE(); }while(0)

#define  CAN1_ERR_STATE       HAL_GPIO_ReadPin(CAN1_ERR_GPIO_PORT, CAN1_ERR_GPIO_PIN)

/* 临界区保护宏: 保存并恢复PRIMASK, 在已关中断的上下文中调用也不会误开中断
 * 上行联合体由接收中断更新, 主循环读取多个相关字段时必须成对使用:
 *   FDCAN_IRQ_ENTER();
 *   ... 读取 g_xxx_rx_data.fields ...
 *   FDCAN_IRQ_EXIT();
 */
#define FDCAN_IRQ_ENTER()  uint32_t __fdcan_primask = __get_PRIMASK(); __disable_irq()
#define FDCAN_IRQ_EXIT()   __set_PRIMASK(__fdcan_primask)

/* FDCAN1收发器控制宏 */
#define CAN1_ENABLE()    do{HAL_GPIO_WritePin(CAN1_EN_GPIO_PORT,CAN1_EN_GPIO_PIN,GPIO_PIN_SET);}while(0)
#define CAN1_DISENABLE() do{HAL_GPIO_WritePin(CAN1_EN_GPIO_PORT,CAN1_EN_GPIO_PIN,GPIO_PIN_RESET);}while(0)
#define CAN1_STB_EN()    do{HAL_GPIO_WritePin(CAN1_STB_GPIO_PORT,CAN1_STB_GPIO_PIN,GPIO_PIN_RESET);}while(0)
#define CAN1_STB_DIS()   do{HAL_GPIO_WritePin(CAN1_STB_GPIO_PORT,CAN1_STB_GPIO_PIN,GPIO_PIN_SET);}while(0)

/******************************************************************************************/
/* CAN1节点ID宏 */
#define PM_Node_ID            0x01
#define MFCM_CAN1_Node_ID     0x02
#define ESP_Node_ID           0x03
#define RK3588_Node_ID        0x04
#define PLM_node_ID           0x05
#define RLM_node_ID           0x06
#define AMOLED_Node_ID        0x07
/* CAN2节点ID宏 */
#define JSM_Node_ID            0x01
#define MFCM_CAN2_Node_ID      0x02


#define FDCAN_DLC_SIZE(p)   \
    ((uint8_t)((p) <= 8U  ? (p) : \
               (p) <= 12U ? 12U : \
               (p) <= 16U ? 16U : \
               (p) <= 20U ? 20U : \
               (p) <= 24U ? 24U : \
               (p) <= 32U ? 32U : \
               (p) <= 48U ? 48U : 64U))

/************************************************************** FDCAN1 节点上下行 数据***********************************************/
/*MFCM FDCAN1 下行数据*/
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
    uint8_t buffer[FDCAN_DLC_SIZE(35)];               /* 按字节访问, FD 档位 */
} MFCM_CAN1_node_Data;


/*MFCM FDCAN1 上行ESP节点数据*/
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
    uint8_t buffer[FDCAN_DLC_SIZE(18)];               /* 按字节访问,  FD 档位 */
} ESP_node_Data;


/*MFCM FDCAN1 上行RK3576节点数据*/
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
    uint8_t buffer[FDCAN_DLC_SIZE(24)];               /* 按字节访问, FD 档位 */
} RK3576_node_Data;



/*MFCM FDCAN1 上行PM节点数据*/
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
    uint8_t buffer[FDCAN_DLC_SIZE(14)];               /* 按字节访问, FD 档位 */
} PM_node_Data;

/*MFCM FDCAN1 上行PLM节点数据*/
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
    uint8_t buffer[FDCAN_DLC_SIZE(21)];
} PLM_node_Data;


/*MFCM FDCAN1 上行RLM节点数据*/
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
    uint8_t buffer[FDCAN_DLC_SIZE(21)];
} RLM_node_Data;


/*MFCM FDCAN1 上行AMOLED 节点数据*/
typedef union {
    struct __attribute__((packed)) {
    uint8_t  media_volume;
    uint8_t  touch_state;
    } fields;
    uint8_t buffer[FDCAN_DLC_SIZE(2)];
} AMOLED_node_Data;


/************************************************************** FDCAN2 节点上下行 数据***********************************************/
/*MFCM FDCAN2(注意这里是FDCAN2）下行数据*/
typedef union {
    struct  __attribute__((packed)) { // 内部结构体最好也packed
        uint8_t  OneKey_cmd;
        uint8_t  Custom_Button_coloreCmd;
        uint8_t  Custom_Button_bright_Cmd;
        uint8_t  Horn_Button_colore_Cmd;
        uint8_t  Horn_Buttonbright_cmd;  
        uint8_t  SpeedUp_Keycolore_cmd;
        uint8_t  SpeedUp_Keybright_cmd;   
        uint8_t  SpeedDown_Keycolore_cmd; 
        uint8_t  SpeedDown_Keybright_cmd;
        uint8_t  ambien_lightcolore;
        uint8_t  ambien_lightbright;
        uint8_t  ambien_lightmode;   
    } fields; // 字段视图
    uint8_t  buffer[FDCAN_DLC_SIZE(12)];// 字节流视图
} MFCM_CAN2_node_Data;;


/*MFCM FDCAN2(注意这里是FDCAN2） 上行JSM 节点数据*/
typedef union
{
    struct __attribute__((packed)) { // 内部结构体最好也packed
        int16_t  joystic_x;
        int16_t  joystic_y;
        int16_t  joystic_xoffset;
        int16_t  joystic_yoffset;
        uint8_t  Custom_Button; 
        uint8_t  Horn_Button; 
        uint8_t  SpeedUp_Key; 
        uint8_t  SpeedDown_Key; 
        uint8_t joy_lock_flag;   
    } fields; // 字段视图
    uint8_t buffer[FDCAN_DLC_SIZE(13)];// 字节流视图
} JSM_node_Data;

/************************************************************** 对外接口声明 ***********************************************/
/* FDCAN句柄 */
extern FDCAN_HandleTypeDef hfdcan1;
extern FDCAN_HandleTypeDef hfdcan2;

/* 下行数据(MFCM填充发送) */
extern MFCM_CAN1_node_Data g_can1_tx_data;   /* FDCAN1下行, ID=0x02 */
extern MFCM_CAN2_node_Data g_can2_tx_data;   /* FDCAN2下行, ID=0x02 */

/* 上行数据(按节点ID筛选赋值, 本地直接从fields取用) */
extern JSM_node_Data       g_jsm_rx_data;    /* CAN2上行, ID=0x01 */
extern PM_node_Data        g_pm_rx_data;     /* CAN1上行, ID=0x01 */
extern ESP_node_Data       g_esp_rx_data;    /* CAN1上行, ID=0x03 */
extern RK3576_node_Data    g_rk_rx_data;     /* CAN1上行, ID=0x04 */
extern PLM_node_Data       g_plm_rx_data;    /* CAN1上行, ID=0x05 */
extern RLM_node_Data       g_rlm_rx_data;    /* CAN1上行, ID=0x06 */
extern AMOLED_node_Data    g_amoled_rx_data; /* CAN1上行, ID=0x07 */

/* 初始化: 双路FDCAN模式(FD+BRS), 仲裁段500K/数据段2M, 时钟源RCC_FDCANCLKSOURCE_PLL */
uint8_t MFCM_FDCAN_Init(void);
uint8_t MX_FDCAN1_Init(void);
uint8_t MX_FDCAN2_Init(void);

/* 基础发送 */
uint8_t FDCAN1_Send_Msg(uint32_t id, uint8_t *msg, uint8_t length);
uint8_t FDCAN2_Send_Msg(uint32_t id, uint8_t *msg, uint8_t length);
uint8_t CAN1_Send_Union(void);
uint8_t CAN2_Send_Union(void);

/* 时间片轮询任务函数(接收已由中断完成, 无需接收任务) */
void CAN1_Send_Task(void);       /* CAN1发送任务: 整合CAN2(JSM)数据后整包下发系统总线 */
void CAN2_Send_Task(void);       /* CAN2发送任务: 向JSM下发控制联合体 */

/* CAN2数据整合: JSM上行数据 -> FDCAN1下行联合体 */
void CAN2_Data_Integrate(void);
/* CAN1下行数据全部清零并立即下发一帧, 供关机状态调用(调用后停止调度CAN1_Send_Task) */
void CAN1_Downlink_Clear(void);


/* 节点在线监控: 只监测与其它节点通讯状态, 周期报文超时判掉线
 * (阈值见fdcan.c中CAN_NODE_OFFLINE_TIMEOUT_MS, 掉线自动清零该节点数据)
 * CAN_NodeMonitor_Task每100ms调用一次 */
uint8_t CAN1_Node_IsOnline(uint8_t node_id);   /* 查询CAN1节点在线状态, 1=在线 */
uint8_t CAN2_JSM_IsOnline(void);               /* 查询CAN2 JSM在线状态, 1=在线 */
void CAN_NodeMonitor_Task(void);               /* 在线巡检任务(主循环100ms周期) */


/* 浮点转int16: 四舍五入+限幅(X10版按0.1单位量化), 优于直接强转 */
int16_t Float_To_I16(float f);

int16_t Float_To_I16_X10(float f);
#endif