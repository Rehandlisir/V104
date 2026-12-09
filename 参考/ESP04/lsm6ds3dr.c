#include "./BSP/LSM6DS3TR/lsm6ds3dr.h"
#include "./SYSTEM/delay/delay.h"
#include "./BSP/IIC/myiic.h"
#include "math.h"
#include "stdio.h"


LSM6DS3DR_DATA gl_gyr_data;
/*********************************读函数**********************************************
 * 函数名：LSM6DS3TRC_ReadCommand
 * 描述  ：对LSM6DS3TRC读取数据
 * 输入  ：uint8_t reg_addr, uint8_t *rev_data, uint8_t length
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：
 *******************************************************************************/
void LSM6DS3TRC_ReadCommand(uint8_t reg_addr, uint8_t *rev_data, uint8_t length)
{
	uint8_t i;

	/* 连续读取：一次START+寄存器地址+重复START后连续读出N字节，
	 * 避免逐字节拆成多次总线事务（速度快，且配合BDU保证读到同一采样点的数据） */
	IIC_Start();//发送起始信号
	IIC_Send_Byte((LSM6DS3TRC_I2CADDR << 1) | 0x00);//从设备地址（写）
	if (IIC_Wait_Ack())
	{
		IIC_Stop();
		return;
	}
	IIC_Send_Byte(reg_addr);//寄存器地址
	if (IIC_Wait_Ack())
	{
		IIC_Stop();
		return;
	}
	IIC_Start();//发送重复起始信号，准备读取数据
	IIC_Send_Byte((LSM6DS3TRC_I2CADDR << 1) | 0x01);//从设备地址（读）
	if (IIC_Wait_Ack())
	{
		IIC_Stop();
		return;
	}
	for (i = 0; i < length; i++)
	{
		/* 前N-1个字节主机回ACK，最后一个字节回NACK */
		rev_data[i] = IIC_Read_Byte((i < (length - 1)) ? 1 : 0);
	}
	IIC_Stop();//发送停止信号
}

/**********************************读函数*********************************************
 * 函数名：LSM6DS3TRC_ReadOneByte
 * 描述  ：从LSM6DS3TRC指定地址处开始读取一个字节数据
 * 输入  ：reg_addr地址
 * 输出  ：读取的数据dat
 * 调用  ：
 * 备注  ：
 *******************************************************************************/
uint8_t LSM6DS3TRC_ReadOneByte(uint8_t reg_addr)
{
	uint8_t dat = 0;	
    IIC_Start();//发送起始信号
    IIC_Send_Byte((LSM6DS3TRC_I2CADDR<<1) | 0x00);//从设备地址    
    delay_ms(1);	
  	IIC_Wait_Ack();	/* 检测设备的ACK应答 */
    IIC_Send_Byte(reg_addr);//寄存器地址
    delay_ms(1);			
  	IIC_Wait_Ack();	/* 检测设备的ACK应答 */
    IIC_Start();//发送重复起始信号，准备读取数据
	  IIC_Send_Byte((LSM6DS3TRC_I2CADDR<<1) | 0x01);//从设备地址（读取模式）
    delay_ms(1);		
  	IIC_Wait_Ack();/* 检测设备的ACK应答 */
    dat = IIC_Read_Byte(0);
	  IIC_Stop();//发送停止信号	
    return dat;		
}
/*********************************写函数**********************************************
 * 函数名：LSM6DS3TRC_WriteCommand
 * 描述  ：往LSM6DS3TRC写入命令
 * 输入  ：uint8_t reg_addr, uint8_t *send_data, uint16_t length
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：
 *******************************************************************************/
void LSM6DS3TRC_WriteCommand(uint8_t reg_addr, uint8_t *send_data, uint16_t length)
{
	IIC_Start();	
	delay_ms(10);	
	IIC_Send_Byte((LSM6DS3TRC_I2CADDR<<1) | 0x00);//发送设备地址	
	IIC_Wait_Ack();	/* 检测设备的ACK应答 */
	delay_ms(10);			
	IIC_Send_Byte(reg_addr);//发送寄存器地址	
	delay_ms(10);	
	IIC_Wait_Ack();	/* 检测设备的ACK应答 */
	delay_ms(10);				
	IIC_Send_Byte(*send_data);//发送数据		
	delay_ms(10);	
	IIC_Wait_Ack();	/* 检测设备的ACK应答 */
	delay_ms(10);	
	IIC_Stop();//产生一个停止条件	
}




/*******************************************************************************
 * 函数名：IIC_CheckDevice
 * 描述  ：检测I2C总线设备，CPU向发送设备地址，然后读取设备应答来判断该设备是否存在
 * 输入  ：_Address：设备的I2C总线地址
 * 输出  ：返回值 0 表示正确， 返回1表示未探测到
 * 调用  ：
 * 备注  ：
 *******************************************************************************/
uint8_t IIC_CheckDevice(uint8_t _Address)
{
	uint8_t ucAck;
 
	if(IIC_GYR1_READ_SDA && IIC_GYR1_READ_SCL)
	{
		IIC_Start();		/* 发送启动信号 */
 
		IIC_Send_Byte(_Address );
		ucAck = IIC_Wait_Ack();	/* 检测设备的ACK应答 */
 
		IIC_Stop();			/* 发送停止信号 */
 
		return ucAck;
	}
	return 1;	/* I2C总线异常 */
}

/*******************************************************************************
 * 函数名：LSM6DS3TRC_CheckOk
 * 描述  ：判断LSM6DS3TRC是否正常
 * 输入  ：void
 * 输出  ： 1 表示正常， 0 表示不正常
 * 调用  ：
 * 备注  ：
 *******************************************************************************/
uint8_t LSM6DS3TRC_CheckOk(void)
{
	if(IIC_CheckDevice((LSM6DS3TRC_I2CADDR <<1)|0x00) == 0)
	{
	    printf("Device exist\r\n");
		return 1;
	}
	else
	{
		/* 失败后，切记发送I2C总线停止信号 */
	    printf("Device not exist\r\n");		
		IIC_Stop();
		return 0;
	}
}


// 初始化 STEP2  读取LSM6DS3TRC器件ID
//Who I am ID


/*******************************************************************************
 * 函数名：LSM6DS3TRC_GetChipID
 * 描述  ：读取LSM6DS3TRC器件ID
 * 输入  ：void
 * 输出  ：返回值1表示0x6a，返回0表示不是0x6a
 * 调用  ：内部调用
 * 备注  ：
 *******************************************************************************/
uint8_t LSM6DS3TRC_GetChipID(void)
{
	uint8_t buf = 0;

	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_WHO_AM_I, &buf, 1);//Who I am ID
	printf("buf 0x%02X\r\n",buf);		
	if (buf == 0x6a)
	{
	    printf("ID ok\r\n");	
		return 1;
	}
	else
	{
	    printf("ID error\r\n");	
		return 0;
	}
}

// 初始化 STEP3 器件IDLSM6DS3TRC重启，重置寄存器
/*******************************************************************************
 * 函数名：LSM6DS3TRC_Reset
 * 描述  ：LSM6DS3TRC重启和重置寄存器
 * 输入  ：void
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：初始化复位
 *******************************************************************************/
void LSM6DS3TRC_Reset(void)
{
	uint8_t buf[1] = {0};
	//reboot modules
	buf[0] = 0x80; //重新启动内存内容
	LSM6DS3TRC_WriteCommand(LSM6DS3TRC_CTRL3_C, buf, 1);//BOOT->1
    delay_ms(15);
	//reset register
	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_CTRL3_C, buf, 1);//回读寄存器CTRL3_C (12h) 理论上就是 0x80
	buf[0] |= 0x01; 
	LSM6DS3TRC_WriteCommand(LSM6DS3TRC_CTRL3_C, buf, 1);//将CTRL3_C寄存器的SW_RESET位设为1 理论上就是 0x81
	while (buf[0] & 0x01) //等待This bit is automatically cleared.
	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_CTRL3_C, buf, 1);//等到CTRL3_C寄存器的SW_RESET位返回0
}

// 初始化 STEP4 LSM6DS3TRC设置块数据更新
/*******************************************************************************
 * 函数名：LSM6DS3TRC_Set_BDU
 * 描述  ：LSM6DS3TRC设置块数据更新
 * 输入  ：uint8_t flag
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：在初始化中配置 寄存器本方案使用启用BDU为1
 *******************************************************************************/
void LSM6DS3TRC_Set_BDU(uint8_t flag)
{
	uint8_t buf[1] = {0};
	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_CTRL3_C, buf, 1);

	if (flag == 1)
	{
		buf[0] |= 0x40;//启用BDU
		LSM6DS3TRC_WriteCommand(LSM6DS3TRC_CTRL3_C, buf, 1);
	}
	else
	{
		buf[0] &= 0xbf;//禁用BDU
		LSM6DS3TRC_WriteCommand(LSM6DS3TRC_CTRL3_C, buf, 1);
	}

	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_CTRL3_C, buf, 1);
}

// 初始化 STEP5 LSM6DS3TRC设置加速度计的数据采样率
/*******************************************************************************
 * 函数名：LSM6DS3TRC_Set_Accelerometer_Rate
 * 描述  ：LSM6DS3TRC设置加速度计的数据采样率
 * 输入  ：uint8_t rate
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：推荐 208Hz  ±2g
 *******************************************************************************/
void LSM6DS3TRC_Set_Accelerometer_Rate(uint8_t rate)
{
	uint8_t buf[1] = {0};
	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_CTRL1_XL, buf, 1);
	buf[0] |= rate;//设置加速度计的数据采样率
	LSM6DS3TRC_WriteCommand(LSM6DS3TRC_CTRL1_XL, buf, 1);
}

// 初始化 STE6 LSM6DS3TRC设置陀螺仪的数据采样率
/*******************************************************************************
 * 函数名：LSM6DS3TRC_Set_Gyroscope_Rate
 * 描述  ：LSM6DS3TRC设置陀螺仪数据速率
 * 输入  ：uint8_t rate
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：208Hz ， ±245dps
 *******************************************************************************/
void LSM6DS3TRC_Set_Gyroscope_Rate(uint8_t rate)
{
	uint8_t buf[1] = {0};
	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_CTRL2_G, buf, 1);
	buf[0] |= rate;//设置陀螺仪数据速率
	LSM6DS3TRC_WriteCommand(LSM6DS3TRC_CTRL2_G, buf, 1);
}
 //初始化 STE7 LSM6DS3TRC加速度计满量程选择
/**
*****************************************************************************
 * 函数名：LSM6DS3TRC_Set_Accelerometer_Fullscale
 * 描述  ：LSM6DS3TRC加速度计满量程选择
 * 输入  ：uint8_t value
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：LSM6DS3TRC_ACC_FSXL_2G
 *******************************************************************************/
void LSM6DS3TRC_Set_Accelerometer_Fullscale(uint8_t value)
{
	uint8_t buf[1] = {0};
	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_CTRL1_XL, buf, 1);
	buf[0] |= value;//设置加速度计的满量程
	LSM6DS3TRC_WriteCommand(LSM6DS3TRC_CTRL1_XL, buf, 1);
}

 //初始化 STE8  LSM6DS3TRC陀螺仪全量程选择
/*******************************************************************************
 * 函数名：LSM6DS3TRC_Set_Gyroscope_Fullscale
 * 描述  ：LSM6DS3TRC陀螺仪满量程选择
 * 输入  ：uint8_t value
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：LSM6DS3TRC_GYR_FSG_245
 *******************************************************************************/
void LSM6DS3TRC_Set_Gyroscope_Fullscale(uint8_t value)
{
	uint8_t buf[1] = {0};
	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_CTRL2_G, buf, 1);
	buf[0] |= value;//设置陀螺仪的满量程
	LSM6DS3TRC_WriteCommand(LSM6DS3TRC_CTRL2_G, buf, 1);
}
 //初始化 STE9  LSM6DS3TRC设置加速度计模拟链带宽

/*******************************************************************************
 * 函数名：LSM6DS3TRC_Set_Accelerometer_Bandwidth
 * 描述  ：LSM6DS3TRC设置加速度计模拟链带宽
 * 输入  ：uint8_t BW0XL, uint8_t ODR
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：BW0XL模拟链带宽LSM6DS3TRC_ACC_BW0XL_400HZ,  ODR/9 也就是LSM6DS3TRC_ACC_HIGH_PASS_ODR_9
 *******************************************************************************/
void LSM6DS3TRC_Set_Accelerometer_Bandwidth(uint8_t BW0XL, uint8_t ODR)
{
	uint8_t buf[1] = {0};
	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_CTRL1_XL, buf, 1);
	buf[0] |= BW0XL;
	LSM6DS3TRC_WriteCommand(LSM6DS3TRC_CTRL1_XL, buf, 1);

	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_CTRL8_XL, buf, 1);
	buf[0] |= ODR;
	LSM6DS3TRC_WriteCommand(LSM6DS3TRC_CTRL8_XL, buf, 1);
}

/*******************************************************************************
 * 函数名：LSM6DS3TRC_init
 * 描述  ：LSM6DS3TRC配置初始化
 * 输入  ：void
 * 输出  ：void
 * 调用  ：初始化调用
 * 备注  ：
 *******************************************************************************/
void LSM6DS3TRC_init(void)
{
	//复位设备
	LSM6DS3TRC_Reset();
	//设置数据更新模式
	LSM6DS3TRC_Set_BDU(1);
	//设置加速计采样率
	LSM6DS3TRC_Set_Accelerometer_Rate(LSM6DS3TRC_ACC_RATE_208HZ);
	//设置陀螺仪采样率
	LSM6DS3TRC_Set_Gyroscope_Rate(LSM6DS3TRC_GYR_RATE_208HZ);
	//设置加速计满量程
	LSM6DS3TRC_Set_Accelerometer_Fullscale(LSM6DS3TRC_ACC_FSXL_2G);
	//设置陀螺仪满量程
	LSM6DS3TRC_Set_Gyroscope_Fullscale(LSM6DS3TRC_GYR_FSG_245);
	//设置加速计模拟链带宽
	LSM6DS3TRC_Set_Accelerometer_Bandwidth(LSM6DS3TRC_ACC_BW0XL_400HZ, LSM6DS3TRC_ACC_LOW_PASS_ODR_9);
  
}
//读取总数据
/*******************************************************************************
 * 函数名：LSM6DS3TRC_Get_Status
 * 描述  ：从LSM6DS3TRC状态寄存器获取数据状态
 * 输入  ：void
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：
 *******************************************************************************/
uint8_t LSM6DS3TRC_Get_Status(void)
{
	uint8_t buf[1] = {0};
	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_STATUS_REG, buf, 1);
	return buf[0];
}

/*******************************************************************************
 * 函数名：LSM6DS3TRC_SCAN
 * 描述  ：LSM6DS3TRC扫描
 * 输入  ：void
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：
 *******************************************************************************/
void LSM6DS3TRC_SCAN(LSM6DS3DR_DATA *gyrdata)
{
	uint8_t status;

    status = LSM6DS3TRC_Get_Status();
	
    if (status & LSM6DS3TRC_STATUS_ACCELEROMETER)
    {
      LSM6DS3TRC_Get_Acceleration(LSM6DS3TRC_ACC_FSXL_2G,gyrdata);					
	}

    if (status & LSM6DS3TRC_STATUS_GYROSCOPE)
    {
        LSM6DS3TRC_Get_Gyroscope(LSM6DS3TRC_GYR_FSG_245,gyrdata);	
		//采样后进行清除偏移量
		gyrdata->gyr[0]-= gyrdata->gyr_offset[0];
		gyrdata->gyr[1]-= gyrdata->gyr_offset[1];
		gyrdata->gyr[2]-= gyrdata->gyr_offset[2];

		/* 静止自适应零偏跟踪：gyr已减去零偏，剩余值即零偏残差。
		 * 连续静止足够时间后，用残差缓慢修正零偏，跟踪温漂，
		 * 残余零偏不再被积分成yaw漂移 */
		{
			static uint16_t still_cnt = 0;
			float wm = sqrtf(gyrdata->gyr[0]*gyrdata->gyr[0] + gyrdata->gyr[1]*gyrdata->gyr[1] + gyrdata->gyr[2]*gyrdata->gyr[2]);
			if (wm < 0.5f)              // 合成角速度<0.5dps，认为静止
			{
				if (still_cnt < 65535) still_cnt++;
				if (still_cnt > 200)    // 连续静止数百个采样后才开始跟踪
				{
					gyrdata->gyr_offset[0] += gyrdata->gyr[0] * 0.002f;
					gyrdata->gyr_offset[1] += gyrdata->gyr[1] * 0.002f;
					gyrdata->gyr_offset[2] += gyrdata->gyr[2] * 0.002f;
				}
			}
			else
			{
				still_cnt = 0;      // 一旦检测到运动就复位计数
			}
		}
		
    			
			
	}
}
//读取加速度计数据
/*******************************************************************************
 * 函数名：LSM6DS3TRC_Get_Acceleration
 * 描述  ：从LSM6DS3TRC读取加速度计数据
 * 输入  ：uint8_t fsxl, float *gyr_data->acc
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：转换为浮点数的加速度值
 *******************************************************************************/
void LSM6DS3TRC_Get_Acceleration(uint8_t fsxl, LSM6DS3DR_DATA *gyr_data)
{
	uint8_t buf[6];
	int16_t acc[3];
	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_OUTX_L_XL, buf, 6);//获取加速度计原始数据
	acc[0] = buf[1] << 8 | buf[0];
	acc[1] = buf[3] << 8 | buf[2];
	acc[2] = buf[5] << 8 | buf[4];
//printf("\r\nbuf1= %d buf2= %d\r", buf[1],buf[0]);	
//printf("\r\nacc:X:%d,\tY:%d,\tZ:%d\r", acc[0], acc[1], acc[2]);
	switch (fsxl)//根据不同量程来选择输出的数据的转换系数
	{
	case LSM6DS3TRC_ACC_FSXL_2G:
		gyr_data->acc[0] = ((float)acc[0] * 0.061f*0.001f*9.81f);
		gyr_data->acc[1] = ((float)acc[1] * 0.061f*0.001f*9.81f);
		gyr_data->acc[2] = ((float)acc[2] * 0.061f*0.001f*9.81f);		
		break;

	case LSM6DS3TRC_ACC_FSXL_16G:
		gyr_data->acc[0] = ((float)acc[0] * 0.488f * 0.001f * 9.81f);
		gyr_data->acc[1] = ((float)acc[1] * 0.488f * 0.001f * 9.81f);
		gyr_data->acc[2] = ((float)acc[2] * 0.488f * 0.001f * 9.81f);
		break;

	case LSM6DS3TRC_ACC_FSXL_4G:
		gyr_data->acc[0] = ((float)acc[0] * 0.122f * 0.001f * 9.81f);
		gyr_data->acc[1] = ((float)acc[1] * 0.122f * 0.001f * 9.81f);
		gyr_data->acc[2] = ((float)acc[2] * 0.122f * 0.001f * 9.81f);
		break;

	case LSM6DS3TRC_ACC_FSXL_8G:
		gyr_data->acc[0] = ((float)acc[0] * 0.244f * 0.001f * 9.81f);
		gyr_data->acc[1] = ((float)acc[1] * 0.244f * 0.001f * 9.81f);
		gyr_data->acc[2] = ((float)acc[2] * 0.244f * 0.001f * 9.81f);
		break;
	}
}
//3.2 读取陀螺仪数据
/*******************************************************************************
 * 函数名：LSM6DS3TRC_Get_Gyroscope
 * 描述  ：从LSM6DS3TRC读取陀螺仪数据
 * 输入  ：uint8_t fsg, float *gyr_data->gyr
 * 输出  ：void
 * 调用  ：内部调用
 * 备注  ：转换为浮点数的角速度值
 *******************************************************************************/
void LSM6DS3TRC_Get_Gyroscope(uint8_t fsg,  LSM6DS3DR_DATA *gyr_data)
{
	uint8_t buf[6];
	int16_t gry[3];
	
	LSM6DS3TRC_ReadCommand(LSM6DS3TRC_OUTX_L_G, buf, 6);//获取陀螺仪原始数据

	gry[0] = buf[1] << 8 | buf[0];
	gry[1] = buf[3] << 8 | buf[2];
	gry[2] = buf[5] << 8 | buf[4];		
//	printf("\rgyr:X:%d,\tY:%d,\tZ:%d\r", gry[0], gry[1], gry[2]);
	switch (fsg)//根据不同量程来选择输出的数据的转换系数
	{
	case LSM6DS3TRC_GYR_FSG_245:
		gyr_data->gyr[0] = ((float)gry[0] * 8.750f * 0.001); // 单位 °/s
		gyr_data->gyr[1] = ((float)gry[1] * 8.750f* 0.001);
		gyr_data->gyr[2] = ((float)gry[2] * 8.750f* 0.001);
		break;
	case LSM6DS3TRC_GYR_FSG_500:
		gyr_data->gyr[0] = ((float)gry[0] * 17.50f * 0.001f);
		gyr_data->gyr[1] = ((float)gry[1] * 17.50f * 0.001f);
		gyr_data->gyr[2] = ((float)gry[2] * 17.50f * 0.001f);
		break;
	case LSM6DS3TRC_GYR_FSG_1000:
		gyr_data->gyr[0] = ((float)gry[0] * 35.00f * 0.001f);
		gyr_data->gyr[1] = ((float)gry[1] * 35.00f * 0.001f);
		gyr_data->gyr[2] = ((float)gry[2] * 35.00f * 0.001f);
		break;
	case LSM6DS3TRC_GYR_FSG_2000:
		gyr_data->gyr[0] = ((float)gry[0] * 70.00f * 0.001f);
		gyr_data->gyr[1] = ((float)gry[1] * 70.00f * 0.001f);
		gyr_data->gyr[2] = ((float)gry[2] * 70.00f * 0.001f);
		break;
	}
}




/*******************************************************************************
 * IMUupdate()
 * 描述  ：四元数姿态融合算法
* 输入  ：
quaternion_data *attitude:四元数
,float g[3]：角速度（单位rad/s）
,float a[3]:加速度 单位（//加速度单位g，陀螺仪rad/s）
,float *pitch,float *roll,float *yaw 解算角度
 * 输出  ：void  
 * 调用  ：内部调用
 * 备注  ：
 *******************************************************************************/


//加速度单位m/s²，陀螺仪rad/s，dt为本次与上次解算的实际时间间隔(秒)
void IMUupdate(quaternion_data *attitude,float g[3],float a[3],float dt,float *pitch,float *roll,float *yaw)
{
        static  float exInt = 0, eyInt = 0, ezInt = 0;

        float halfT;
        float norm;
        float vx, vy, vz;
        float ex, ey, ez;
        float sinp;

        if (dt <= 0.0f) return;     // 非法周期直接丢弃
        halfT = dt * 0.5f;          // 实际采样周期的一半，不再使用固定宏

        // 测量正常化,把加计的三维向量转成单位向量。
        norm = sqrt(a[0]*a[0] + a[1]*a[1] + a[2]*a[2]);
        if (norm < 1e-6f) return;  // 防止除零      
        a[0] = a[0] / norm;                   //单位化
        a[1] = a[1] / norm;
        a[2] = a[2] / norm;      

        // 仅当加速度模长接近1g(静止/匀速)时才用加速度修正姿态；明显加减速时只信陀螺积分
        if (norm < 0.9f * 9.81f || norm > 1.1f * 9.81f)
        {
                exInt = 0; eyInt = 0; ezInt = 0;    // 清除积分，防止残留错误修正
        }
        else
        {
        // 估计方向的重力,世界坐标系重力分向量是通过方向旋转矩阵的最后一列的三个元素乘上加速度就可以算出机体坐标系中的重力向量。
        vx = 2*(attitude->q1*attitude->q3 - attitude->q0*attitude->q2);//由下向上方向的加速度在加速度计X分量 
        vy = 2*(attitude->q0*attitude->q1 + attitude->q2*attitude->q3);//由下向上方向的加速度在加速度计X分量 
        vz = attitude->q0*attitude->q0 - attitude->q1*attitude->q1 - attitude->q2*attitude->q2 + attitude->q3*attitude->q3;//由下向上方向的加速度在加速度计Z分量


        //这个叉积向量仍旧是位于机体坐标系上的，而陀螺积分误差也是在机体坐标系，而且叉积的大小与陀螺积分误差成正比，正好拿来纠正陀螺。
        //（你可以自己拿东西想象一下）由于陀螺是对机体直接积分，所以对陀螺的纠正量会直接体现在对机体坐标系的纠正。

        ex = (a[1]*vz - a[2]*vy);
        ey = (a[2]*vx - a[0]*vz);
        ez = (a[0]*vy - a[1]*vx);

        // 积分误差比例积分增益,计算陀螺仪测量的重力向量与估计方向的重力向量之间的误差。

        exInt = exInt + ex*Ki*dt;
        eyInt = eyInt + ey*Ki*dt;
        ezInt = ezInt + ez*Ki*dt;                

        // 调整后的陀螺仪测量,使用叉积误差来进行比例-积分（PI）修正陀螺仪的零偏。将修正量乘以比例增益Kp，并加上之前计算的积分误差exInt、eyInt和ezInt。
        g[0] = g[0] + Kp*ex + exInt;
        g[1] = g[1] + Kp*ey + eyInt;
        g[2] = g[2] + Kp*ez + ezInt;
        } 

        // yaw零速死区：静止时忽略Z轴残余角速度(约±0.5dps)，防止噪声和零偏残差积分成漂移
        if (g[2] > -0.00873f && g[2] < 0.00873f)
        {
                g[2] = 0.0f;
        }

        // 整合四元数率和正常化,根据陀螺仪的测量值和比例-积分修正值，对四元数进行更新。根据微分方程的离散化形式，将四元数的每个分量加上相应的微分项乘以采样周期的一半（halfT）。
        attitude->q0 = attitude->q0 + (-attitude->q1*g[0] - attitude->q2*g[1] - attitude->q3*g[2])*halfT;
        attitude->q1 = attitude->q1 + (attitude->q0*g[0] + attitude->q2*g[2] - attitude->q3*g[1])*halfT;
        attitude->q2 = attitude->q2 + (attitude->q0*g[1] - attitude->q1*g[2] + attitude->q3*g[0])*halfT;
        attitude->q3 = attitude->q3 + (attitude->q0*g[2] + attitude->q1*g[1] - attitude->q2*g[0])*halfT;  

        // 正常化四元数
        norm = sqrt(attitude->q0*attitude->q0 + attitude->q1*attitude->q1 + attitude->q2*attitude->q2 + attitude->q3*attitude->q3);
        attitude->q0 = attitude->q0 / norm;
        attitude->q1 = attitude->q1 / norm;
        attitude->q2 = attitude->q2 / norm;
        attitude->q3 = attitude->q3 / norm;

        sinp = 2.0f * (attitude->q2 * attitude->q3 + attitude->q0 * attitude->q1);
        if (sinp > 1.0f) sinp = 1.0f;
        if (sinp < -1.0f) sinp = -1.0f;
        *pitch = asinf(sinp) * 57.29578f; // pitch（绕X轴，正=抬头）

        *roll = atan2f(2.0f * (attitude->q0 * attitude->q2 - attitude->q1 * attitude->q3),
                       attitude->q0*attitude->q0 - attitude->q1*attitude->q1 - attitude->q2*attitude->q2 + attitude->q3*attitude->q3) * 57.29578f; // roll（绕Y轴，正=右倾）

        // 安装方向Z轴向上：绕+Z正转（俯视逆时针）时yaw为正
        *yaw = atan2f(2.0f * (attitude->q0 * attitude->q3 + attitude->q1 * attitude->q2),
                      attitude->q0*attitude->q0 - attitude->q1*attitude->q1 + attitude->q2*attitude->q2 - attitude->q3*attitude->q3) * 57.29578f;

}

/*******************************************************************************
 * 函数名：LSM6DS3TRC_GyroCalibration
 * 描述  ：陀螺仪零偏校准（需在静止状态下执行）
 * 输入  ：uint16_t samples - 采样次数
 * 输出  ：0-成功，1-失败（设备未静止）
 * 备注  ：校准期间需保持设备完全静止
 *******************************************************************************/
uint8_t LSM6DS3TRC_GyroCalibration(uint16_t samples, LSM6DS3DR_DATA *gyr_data)
{
    uint16_t i;
    // float gyr_data->gyr[3];
    float sum[3] = {0.0f, 0.0f, 0.0f};
    float variance[3] = {0.0f, 0.0f, 0.0f};
    const float variance_threshold = 0.5f; // 方差阈值，判断是否静止

    // 采集数据计算平均值
    for (i = 0; i < samples; i++) {
        // 读取原始陀螺仪数据
        LSM6DS3TRC_Get_Gyroscope(LSM6DS3TRC_GYR_FSG_245, gyr_data);
        
        // 累加
        sum[0] += gyr_data->gyr[0];
        sum[1] += gyr_data->gyr[1];
        sum[2] += gyr_data->gyr[2];
        
        // 计算方差（用于判断是否静止）
        variance[0] += gyr_data->gyr[0] * gyr_data->gyr[0];
        variance[1] += gyr_data->gyr[1] * gyr_data->gyr[1];
        variance[2] += gyr_data->gyr[2] * gyr_data->gyr[2];
        
        delay_ms(1); // 采样间隔
    }
	// 计算平均值
	sum[0] /= samples;
	sum[1] /= samples;
	sum[2] /= samples;
    // 计算最终方差，判断是否处于静止状态
    variance[0] = (variance[0] / samples) - (sum[0] * sum[0]);
    variance[1] = (variance[1] / samples) - (sum[1] * sum[1]);
    variance[2] = (variance[2] / samples) - (sum[2] * sum[2]);

    // 检查方差是否小于阈值（判断是否静止）
    if (variance[0] > variance_threshold || 
        variance[1] > variance_threshold || 
        variance[2] > variance_threshold) 
	{
       
        gyr_data->gyr_offset[0] = 0.0f; // 校准失败，不使用零偏
        gyr_data->gyr_offset[1] = 0.0f;
        gyr_data->gyr_offset[2] = 0.0f;
        return 1; // 设备未静止,校准失败
    }
	else
	{

		gyr_data->gyr_offset[0] = sum[0];
		gyr_data->gyr_offset[1] = sum[1];
		gyr_data->gyr_offset[2] = sum[2];
		return 0; // 设备静止，校准成功
	}
	return 0;
}

// ================ 浮点转CAN整形编码函数 ================
int16_t gyro_degps_to_can(float degps) {
  // 步骤1: 应用缩放因子扩大量程
  float scaled = degps * CAN_ENC_SCALE;
  
  // 步骤2: 饱和处理 (防止超越int16范围)
  if (scaled > 32767.0f) {
    return 32767; // 正向饱和
  } else if (scaled < -32768.0f) {
    return -32768; // 负向饱和
  }
  
  // 步骤3: 四舍五入到最近的整数
  return (int16_t)roundf(scaled);
}

/**
 * @brief 将加速度值(±2g范围)编码为CAN的int16格式 
 * @param acc_mps2 - 加速度值，单位m/s2(必须在±19.6133m/s2范围内)
 * @return int16_t - 编码后的CAN数据
 */
int16_t accel_to_can_2g(float acc_mps2) 
{
    // 步骤1: 应用缩放因子
    float scaled = acc_mps2 * ACCEL_TO_CAN_SCALE;
    
    // 步骤2: 确保物理值不超过±2g
    if (scaled > MAX_ACCEL_ENCODABLE_VAL) {
        scaled = MAX_ACCEL_ENCODABLE_VAL;
    } else if (scaled < -MAX_ACCEL_ENCODABLE_VAL) {
        scaled = -MAX_ACCEL_ENCODABLE_VAL;
    }
    
    // 步骤3: 四舍五入到最近的整数
    return (int16_t)roundf(scaled);
}

// 浮点角度转定点整型（保留2位小数）
int16_t float_to_fixed(float angle) {
    return (int16_t)(angle * 100.0f); // 例如：12.34° → 1234
}
