/**
 ****************************************************************************************************
 * @file        can.h
 * @author      R9(V1.1)
 * @version     V1.1
 * @date        2023-06-06
 * @brief       CAN1 驱动代码
 * @license    R9
 ****************************************************************************************************
 * @attention

 * 1, 优化can_send_msg函数, 新增发送超时处理机制
 ****************************************************************************************************
 */

#ifndef __CAN1_H
#define __CAN1_H

#include "./SYSTEM/sys/sys.h"


/******************************************************************************************/
/* CAN11 引脚 定义 */

#define CAN1_RX_GPIO_PORT                GPIOA
#define CAN1_RX_GPIO_PIN                 GPIO_PIN_11
#define CAN1_RX_GPIO_CLK_ENABLE()        do{ __HAL_RCC_GPIOA_CLK_ENABLE(); }while(0)     /* PB口时钟使能 */

#define CAN1_TX_GPIO_PORT                GPIOA
#define CAN1_TX_GPIO_PIN                 GPIO_PIN_12
#define CAN1_TX_GPIO_CLK_ENABLE()        do{ __HAL_RCC_GPIOA_CLK_ENABLE(); }while(0)     /* PB口时钟使能 */


#define CAN1_EN_PORT               			 GPIOD
#define CAN1_EN_GPIO_PIN                	 GPIO_PIN_4
#define CAN1_EN_GPIO_CLK_ENABLE()       	 do{ __HAL_RCC_GPIOD_CLK_ENABLE(); }while(0)     /* PB口时钟使能 */

#define CAN1_STB_PORT               			 GPIOD
#define CAN1_STB_GPIO_PIN                	 GPIO_PIN_3
#define CAN1_STB_GPIO_CLK_ENABLE()       	 do{ __HAL_RCC_GPIOD_CLK_ENABLE(); }while(0)     /* PB口时钟使能 */


#define CAN1_ERR_PORT               			 	 GPIOD
#define CAN1_ERR_GPIO_PIN                	 GPIO_PIN_2
#define CAN1_ERR_GPIO_CLK_ENABLE()       	 do{ __HAL_RCC_GPIOD_CLK_ENABLE(); }while(0)     /* PB口时钟使能 */


#define CAN1_ENABLE()                                                                                                                                \
    do                                                                                                                                         \
    {HAL_GPIO_WritePin(CAN1_EN_PORT, CAN1_EN_GPIO_PIN, GPIO_PIN_SET);} while (0) /*使能CAN1 */
		
#define CAN1_DISENABLE()                                                                                                                                \
    do                                                                                                                                         \
    {HAL_GPIO_WritePin(CAN1_EN_PORT, CAN1_EN_GPIO_PIN, GPIO_PIN_RESET);} while (0) /*断使能CAN1 */
		
#define CAN1_STB()                                                                                                                                \
    do                                                                                                                                         \
    {HAL_GPIO_WritePin(CAN1_STB_PORT, CAN1_STB_GPIO_PIN, GPIO_PIN_RESET);} while (0) /*待机使能 */

#define CAN1_NONESTB()                                                                                                                                \
    do                                                                                                                                         \
    {HAL_GPIO_WritePin(CAN1_STB_PORT, CAN1_STB_GPIO_PIN, GPIO_PIN_SET);} while (0) /*待机断使能 */

/* 临界区保护宏: 保存并恢复PRIMASK, 在已关中断的上下文中调用也不会误开中断
 * 上行联合体由接收中断更新, 主循环读取多个相关字段时必须成对使用:
 *   FDCAN1_IRQ_ENTER();
 *   ... 读取 g_xxx_rx_data.fields ...
 *   FDCAN1_IRQ_EXIT();
 */
#define FDCAN_IRQ_ENTER()  uint32_t __fdcan_primask = __get_PRIMASK(); __disable_irq()
#define FDCAN_IRQ_EXIT()   __set_PRIMASK(__fdcan_primask)



/******************************************************************************************/
/* CAN11节点ID宏 */
#define PM_Node_ID            0x01
#define MFCM_CAN1_Node_ID     0x02
#define ESP_Node_ID           0x03
#define RK3588_Node_ID        0x04
#define PLM_node_ID           0x05
#define RLM_node_ID           0x06
#define AMOLED_Node_ID        0x07



#define FDCAN_DLC_SIZE(p)   \
    ((uint8_t)((p) <= 8U  ? (p) : \
               (p) <= 12U ? 12U : \
               (p) <= 16U ? 16U : \
               (p) <= 20U ? 20U : \
               (p) <= 24U ? 24U : \
               (p) <= 32U ? 32U : \
               (p) <= 48U ? 48U : 64U))

/************************************************************** FDCAN11 节点上下行 数据***********************************************/

/*PM FDCAN11 下行数据*/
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



/*PM FDCAN11 上行MFCM数据*/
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


/*PM FDCAN11 上行ESP节点数据*/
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


/*接收ESP解析数据结构体*/
typedef struct 
{
    float omega_z;//实际角速度
    float z_g;
    float roll_angle;
    float pitch_angle;
    float yaw_angle;
    
    float omega_pid_output;//PID 角速度输出
    float omega_pid_output_last;
    float closeloop_correction_kmph;//PID_角速度输出转换
    float openloop_omega_kmph;
    float forward_backRPM;
    float feed_backRPM;
} ESP_Trans_Data;
extern ESP_Trans_Data esp_data;

/*PM FDCAN11 上行RK3576节点数据*/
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





/*PM FDCAN11 上行PLM节点数据*/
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


/*PM FDCAN11 上行RLM节点数据*/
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


/*PM FDCAN11 上行AMOLED 节点数据*/
typedef union {
    struct __attribute__((packed)) {
    uint8_t  media_volume;
    uint8_t  touch_state;
    } fields;
    uint8_t buffer[FDCAN_DLC_SIZE(2)];
} AMOLED_node_Data;




/************************************************************** 对外接口声明 ***********************************************/
/* FDCAN1句柄 */
extern FDCAN_HandleTypeDef hfdcan1;


/* 下行数据(MFCM填充发送) */
extern PM_node_Data g_can1_tx_data;   /* FDCAN11下行, ID=0x01 */


/* 上行数据(按节点ID筛选赋值, 本地直接从fields取用) */

extern MFCM_CAN1_node_Data     g_mfcf_rx_data;     /* CAN11上行, ID=0x02 */
extern ESP_node_Data           g_esp_rx_data;    /* CAN11上行, ID=0x03 */
extern RK3576_node_Data        g_rk_rx_data;     /* CAN11上行, ID=0x04 */
extern PLM_node_Data           g_plm_rx_data;    /* CAN11上行, ID=0x05 */
extern RLM_node_Data           g_rlm_rx_data;    /* CAN11上行, ID=0x06 */
extern AMOLED_node_Data        g_amoled_rx_data; /* CAN11上行, ID=0x07 */

/* 初始化: 双路FDCAN1模式(FD+BRS), 仲裁段500K/数据段2M, 时钟源RCC_FDCAN1CLKSOURCE_PLL */

uint8_t MX_FDCAN1_Init(void);


/* 基础发送 */
uint8_t FDCAN1_Send_Msg(uint32_t id, uint8_t *msg, uint8_t length);

uint8_t CAN1_Send_Union(void);


/* 时间片轮询任务函数(接收已由中断完成, 无需接收任务) */
void CAN1_Send_Task(void);       /* CAN11发送任务: 整合CAN12(JSM)数据后整包下发系统总线 */



/* CAN11下行数据全部清零并立即下发一帧, 供关机状态调用(调用后停止调度CAN11_Send_Task) */
void CAN1_Downlink_Clear(void);


/* 节点在线监控: 只监测与其它节点通讯状态, 周期报文超时判掉线
 * (阈值见fdcan.c中CAN1_NODE_OFFLINE_TIMEOUT_MS, 掉线自动清零该节点数据)
 * CAN1_NodeMonitor_Task每100ms调用一次 */
uint8_t CAN1_Node_IsOnline(uint8_t node_id);   /* 查询CAN11节点在线状态, 1=在线 */

void CAN1_NodeMonitor_Task(void);               /* 在线巡检任务(主循环100ms周期) */

void esp_data_trans(void);
/* 浮点转int16: 四舍五入+限幅(X10版按0.1单位量化), 优于直接强转 */
int16_t Float_To_I16(float f);

int16_t Float_To_I16_X10(float f);
#endif


