#ifndef __LSM6DS3TR_H_
#define __LSM6DS3TR_H_

#include "./SYSTEM/sys/sys.h"


#define LSM6DS3TRC_I2CADDR      0x6B  //SA0接VCC时地址为0x6B，接GND时为0x6A
#define LSM6DS3TRC_WHO_AM_I		0x0F
#define LSM6DS3TRC_CTRL3_C		0x12 //器件IDLSM6DS3TRC重启，重置寄存器

#define LSM6DS3TRC_CTRL1_XL		0x10 //LSM6DS3TRC设置加速度计的数据采样率
//线性加速输出数据速率
#define LSM6DS3TRC_ACC_RATE_0	    0x00
#define LSM6DS3TRC_ACC_RATE_1HZ6	0xB0
#define LSM6DS3TRC_ACC_RATE_12HZ5	0x10
#define LSM6DS3TRC_ACC_RATE_26HZ	0x20
#define LSM6DS3TRC_ACC_RATE_52HZ	0x30
#define LSM6DS3TRC_ACC_RATE_104HZ	0x40
#define LSM6DS3TRC_ACC_RATE_208HZ	0x50
#define LSM6DS3TRC_ACC_RATE_416HZ	0x60
#define LSM6DS3TRC_ACC_RATE_833HZ	0x70
#define LSM6DS3TRC_ACC_RATE_1660HZ	0x80
#define LSM6DS3TRC_ACC_RATE_3330HZ	0x90
#define LSM6DS3TRC_ACC_RATE_6660HZ	0xA0

//陀螺仪控制寄存器
#define LSM6DS3TRC_CTRL2_G		0x11

//线性陀螺仪输出数据速率
#define LSM6DS3TRC_GYR_RATE_0	    0x00
#define LSM6DS3TRC_GYR_RATE_1HZ6	0xB0
#define LSM6DS3TRC_GYR_RATE_12HZ5	0x10
#define LSM6DS3TRC_GYR_RATE_26HZ	0x20
#define LSM6DS3TRC_GYR_RATE_52HZ	0x30
#define LSM6DS3TRC_GYR_RATE_104HZ	0x40
#define LSM6DS3TRC_GYR_RATE_208HZ	0x50
#define LSM6DS3TRC_GYR_RATE_416HZ	0x60
#define LSM6DS3TRC_GYR_RATE_833HZ	0x70
#define LSM6DS3TRC_GYR_RATE_1660HZ	0x80
#define LSM6DS3TRC_GYR_RATE_3330HZ	0x90
#define LSM6DS3TRC_GYR_RATE_6660HZ	0xA0

//陀螺仪全量程
#define LSM6DS3TRC_GYR_FSG_245	0x00
#define LSM6DS3TRC_GYR_FSG_500	0x04
#define LSM6DS3TRC_GYR_FSG_1000	0x08
#define LSM6DS3TRC_GYR_FSG_2000	0x0C

//加速度计全量程
#define LSM6DS3TRC_ACC_FSXL_2G	0x00
#define LSM6DS3TRC_ACC_FSXL_16G	0x04
#define LSM6DS3TRC_ACC_FSXL_4G	0x08
#define LSM6DS3TRC_ACC_FSXL_8G	0x0C
//LSM6DS3TRC设置加速度计模拟链带宽
#define LSM6DS3TRC_CTRL1_XL		0x10
//加速度计的模拟链带宽
#define LSM6DS3TRC_ACC_BW0XL_1500HZ	0x00
#define LSM6DS3TRC_ACC_BW0XL_400HZ	0x01
#define LSM6DS3TRC_CTRL8_XL		0x17
//加速度计带宽选择
//低通滤波器
#define LSM6DS3TRC_ACC_LOW_PASS_ODR_50	    0x88
#define LSM6DS3TRC_ACC_LOW_PASS_ODR_100  	0xA8
#define LSM6DS3TRC_ACC_LOW_PASS_ODR_9	    0xC8
#define LSM6DS3TRC_ACC_LOW_PASS_ODR_400	    0xE8
//高通滤波器
#define LSM6DS3TRC_ACC_HIGH_PASS_ODR_50  	0x04
#define LSM6DS3TRC_ACC_HIGH_PASS_ODR_100	0x24
#define LSM6DS3TRC_ACC_HIGH_PASS_ODR_9 	    0x44
#define LSM6DS3TRC_ACC_HIGH_PASS_ODR_400	0x64

//用户界面的状态数据寄存器
#define LSM6DS3TRC_STATUS_REG	0x1E // TDA GDA XLDA 
#define LSM6DS3TRC_STATUS_GYROSCOPE		0x02
#define LSM6DS3TRC_STATUS_ACCELEROMETER	0x01

//陀螺仪输出接口XYZ
#define LSM6DS3TRC_OUTX_L_G		0x22
#define LSM6DS3TRC_OUTX_H_G		0x23
#define LSM6DS3TRC_OUTY_L_G		0x24
#define LSM6DS3TRC_OUTY_H_G		0x25
#define LSM6DS3TRC_OUTZ_L_G		0x26
#define LSM6DS3TRC_OUTZ_H_G		0x27

//加速度计输出接口XYZ
#define LSM6DS3TRC_OUTX_L_XL		0x28
#define LSM6DS3TRC_OUTX_H_XL		0x29
#define LSM6DS3TRC_OUTY_L_XL		0x2A
#define LSM6DS3TRC_OUTY_H_XL		0x2B
#define LSM6DS3TRC_OUTZ_L_XL		0x2C
#define LSM6DS3TRC_OUTZ_H_XL		0x2D

// ================== 传感器参数宏定义 ==================
#define GYRO_FULL_SCALE      245.0f   // 满量程 ±245°/s
#define SENSOR_SENSITIVITY   8.75e-3f // 灵敏度 (LSB转°/s系数)
// ------------------------ 角速度转换为整形传输关键参数 --------------------
#define CAN_ENC_SCALE        134.0f   // 根据推导得到的缩放因子
#define MAX_ENCODABLE_VAL    (GYRO_FULL_SCALE * CAN_ENC_SCALE) // 245*134=32830
//// ------------------------ 轴向加速度转换为整形传输关键参数 --------------------
#define ACCEL_TO_CAN_SCALE       1000.0f    // 缩放因子:1000单位/m/s2
#define MAX_ACCEL_ENCODABLE_VAL  (2.0f * 9.80665f * ACCEL_TO_CAN_SCALE) // 2g对应的最大值

//// ------------------------ ：四元数姿态融合算法 PI参数 --------------------
#define Kp 100.0f
#define Ki 0.002f
//采样周期改为由main循环用HAL_GetTick实测，不再使用固定halfT宏



typedef struct
{
	
	float q0;
	float q1;
	float q2;
	float q3;
	
}quaternion_data;


typedef struct
{
  float acc[3]; 
  float gyr[3];
  float gyr_offset[3];
  float pitch;
  float roll;
  float yaw;
  float temperature;

}LSM6DS3DR_DATA;

extern LSM6DS3DR_DATA gl_gyr_data;


void LSM6DS3TRC_ReadCommand(uint8_t reg_addr, uint8_t *rev_data, uint8_t length);

uint8_t LSM6DS3TRC_ReadOneByte(uint8_t reg_addr);

void LSM6DS3TRC_WriteCommand(uint8_t reg_addr, uint8_t *send_data, uint16_t length);

uint8_t IIC_CheckDevice(uint8_t _Address);

uint8_t LSM6DS3TRC_CheckOk(void);

uint8_t LSM6DS3TRC_GetChipID(void);

void LSM6DS3TRC_Reset(void);

void LSM6DS3TRC_Set_BDU(uint8_t flag);

void LSM6DS3TRC_Set_Accelerometer_Rate(uint8_t rate);

void LSM6DS3TRC_Set_Gyroscope_Rate(uint8_t rate);

void LSM6DS3TRC_Set_Accelerometer_Fullscale(uint8_t value);

void LSM6DS3TRC_Set_Gyroscope_Fullscale(uint8_t value);

void LSM6DS3TRC_Set_Accelerometer_Bandwidth(uint8_t BW0XL, uint8_t ODR);

uint8_t LSM6DS3TRC_Get_Status(void);

void LSM6DS3TRC_SCAN(LSM6DS3DR_DATA *gyrdata);

void LSM6DS3TRC_Get_Acceleration(uint8_t fsxl, LSM6DS3DR_DATA *gyr_data);

void LSM6DS3TRC_Get_Gyroscope(uint8_t fsg, LSM6DS3DR_DATA *gyr_data);

void LSM6DS3TRC_init(void);

uint8_t LSM6DS3TRC_GyroCalibration(uint16_t samples, LSM6DS3DR_DATA *gyr_data);

int16_t gyro_degps_to_can(float degps);

int16_t accel_to_can_2g(float acc_mps2);
int16_t float_to_fixed(float angle) ;
void IMUupdate(quaternion_data *attitude,float g[3],float a[3],float dt,float *pitch,float *roll,float *yaw);
#endif
