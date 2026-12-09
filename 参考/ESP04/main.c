#include "./BSP/API/API_Schedule.h"
#include "./BSP/TASK/task.h"



int main(void)
{
	
	PeachOSRun();     // 启动时间片轮询调度器 (自带死循环)
}
