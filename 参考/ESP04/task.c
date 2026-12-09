#include "./BSP/TASK/task.h"

#define M_PI 3.1415926
/**
 * @description: 板级初始化 (上电执行一次, 再启动调度器)
 * @return {*}
 */
void Hard_devInit(void)
{
	HAL_Init();                                 // 初始化HAl库
	sys_stm32_clock_init();                     // 初始化时钟, 168Mhz 主时钟
	delay_init(168);                            // 初始化延时时钟
	usart_init(115200);                         // 串口波特率 115200
	btim_timx_int_init(1000 - 1, 168 - 1);      // 定时器中断, 1ms 节拍 (驱动调度器)
	if (MX_FDCAN1_Init() != 0)                  // CAN1: FD帧, 仲裁500K / 数据段2M(BRS)
	{
		printf("fdcan1 init failed!\r\n");
	}
	iic_init();
	LSM6DS3TRC_init();                          // LSM6DS3TRC 初始化
	delay_ms(100);                              // 等待传感器输出稳定后再校准
	if (LSM6DS3TRC_GyroCalibration(100, &gl_gyr_data) != 0)
	{
		printf("gyro calib failed! please keep still and reset\r\n");
	}
}
/**
 * @description: 采集 + 姿态解算任务 (2ms 周期)
 * @return {*}
 */
void Task_GetLSM6DS3TR(void)
{
	static quaternion_data attitude = {1.0f, 0.0f, 0.0f, 0.0f}; // 初始四元数（对应上电姿态，输出角度默认为0）
	static uint32_t last_tick = 0;
	uint32_t now;
	float dt;
	float g[3];
	float a[3];

	LSM6DS3TRC_SCAN(&gl_gyr_data);

	/* 用系统毫秒节拍计算真实解算周期(秒)，供四元数积分和PI积分使用 */
	now = HAL_GetTick();
	dt = (now - last_tick) * 0.001f;
	last_tick = now;
	if (dt <= 0.0f || dt > 0.5f) dt = 0.01f;    /* 首次调用或计时时钟回绕的兜底值 */

	g[0] = gl_gyr_data.gyr[0] * (M_PI / 180.0f);  // dps -> rad/s
	g[1] = gl_gyr_data.gyr[1] * (M_PI / 180.0f);
	g[2] = gl_gyr_data.gyr[2] * (M_PI / 180.0f);
	a[0] = gl_gyr_data.acc[0];  // m/s²
	a[1] = gl_gyr_data.acc[1];
	a[2] = gl_gyr_data.acc[2];

	IMUupdate(&attitude, g, a, dt, &gl_gyr_data.pitch, &gl_gyr_data.roll, &gl_gyr_data.yaw);
}

/**
 * @description: 底盘数据发送任务 (5ms 周期, ~200Hz, 与传感器 ODR 匹配)
 *               打包 IMU 数据并以 CAN 联合体形式整包发送
 * @return {*}
 */
void Task_CanLSM6DS3TRun(void)
{
	FDCAN1_PackImuData(&gl_gyr_data);
	if (FDCAN1_SendUnionData(0x03) != 0)    /* FD 帧, 数据段 BRS 切 2M */
	{
		printf("can send failed\r\n");
	}
}

/**
 * @description: 调试打印任务 (20ms 周期)
 * @return {*}
 */
void Task_R9DataScope(void)
{
	printf("%.1f,%.1f,%.1f\r\n", gl_gyr_data.pitch, gl_gyr_data.roll, gl_gyr_data.yaw);
}
