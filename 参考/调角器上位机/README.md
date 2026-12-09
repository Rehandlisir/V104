# 调角器串口助手 V1.0

六路调角器 Windows 上位机 + 下位机（STM32）通信协议与示例代码。

## 一、目录结构

```
调角器上位机/
├─ dist 相关
│   └─ pc/dist/调角器串口助手.exe      ← 直接双击运行的上位机（单文件，无需安装 Python）
├─ pc/                                上位机源码
│   ├─ app.py                         主程序（界面 / 串口 / 控制 / 监视）
│   ├─ protocol.py                    协议实现（与下位机一一对应）
│   ├─ build.bat                      重新打包 exe 的脚本
│   └─ _smoke_test.py                 无硬件自检脚本
├─ mcu/                               下位机代码（拷贝到你的 STM32 工程）
│   ├─ usart.h / usart.c              改造后的串口驱动（环形缓冲接收 + printf）
│   ├─ recliner.h / recliner.c        调角器协议层（组帧 / 解析 / CRC16 / 上报）
│   └─ main_demo.c                    main 示例（回调怎么写）
└─ docs/通信协议.md                    完整协议文档
```

## 二、上位机使用步骤

1. 双击 `pc/dist/调角器串口助手.exe`（首次启动约 1~2 秒）。
2. 插上 USB-TTL，点「搜索串口」，选中你的 COM 口；波特率默认 `115200`（与下位机 `usart_init(115200)` 一致）。
3. 点「打开串口」，状态灯变绿即连接成功；软件会自动下发一次"上报周期=100ms"。
4. 六个通道卡片实时显示：电压(V)、电流(A)、编码器计数、运行状态、故障、零点是否标定。
5. 点动：按住「正转 ▲」/「反转 ▼」电机运转，松开立即停，按钮高亮只指示当前方向；
   勾选"松手保持运转"后松开不停（按钮保持高亮），再次点击同方向按钮即停止。速度在顶部「点动速度%」设置。
6. 零点标定：点一次「零点标定」发一次指令，下位机 `rc_on_zero()` 里执行你自己的标定逻辑。
7. 急停：点红色「急停」按钮或按 `Ctrl+E`（再点一次解除，需确认）。急停时六路点动按钮自动禁用。
8. 「原始数据监视」窗口实时显示收发原始帧（十六进制）+ 按结构体字段解析后的内容；
   可勾选"解析字段"、"隐藏状态帧"（10Hz 上报太密时可只看控制帧）、"暂停刷新"，可"保存日志"或"弹出独立窗口"。
9. 无硬件自检：勾选右上角「模拟模式」，上位机会自己生成 6 路虚拟状态帧，可验证界面与解析是否正常。

## 三、下位机接入（3 步）

1. 用 `mcu/usart.h`、`mcu/usart.c` 替换原工程的 `SYSTEM/usart/` 下同名文件
   （变化：接收改为 256 字节环形缓冲 + `usart_rx_get()`，新增 `usart_send()`）。
2. 把 `mcu/recliner.h`、`mcu/recliner.c` 加入工程（例如放到 `USER/recliner/`）。
3. `main.c` 里：

```c
usart_init(115200);        /* 波特率与上位机一致 */
rc_init();

while (1)
{
    rc_poll();             /* 收：解析上位机命令 */
    rc_task();             /* 发：按周期自动上报 6 路状态 */

    /* 你的采样：把真实值填进全局数组 */
    g_rc_ch[0].volt_mv = 24000;
    g_rc_ch[0].curr_ma = 1500;
    g_rc_ch[0].enc     = Encoder_Read(0);
    delay_ms(1);
}
```

然后在 `main.c` 里重写这几个回调（默认有 `__weak` 空实现，不重写也能编译）：

```c
void rc_on_jog (uint8_t ch, uint8_t dir, uint8_t speed);   /* 点动：dir 0停 1正 2反 */
void rc_on_zero(uint8_t ch);                               /* 零点标定：点一次进一次 */
void rc_on_estop(uint8_t en);                              /* 总急停：1急停 0解除 */
void rc_on_clr_err(uint8_t ch);                            /* 清除故障 */
void rc_on_set_period(uint16_t period_ms);                 /* 上报周期 */
void rc_on_set_enc(uint8_t ch, int32_t cnt);               /* 设置编码器值 */
```

## 四、协议速查

帧：`AA 55 | CMD | LEN | PAYLOAD | CRC16_L | CRC16_H`（CRC 为 Modbus CRC16，从 CMD 算起，低字节在前）

| CMD | 方向 | 含义 | PAYLOAD |
| --- | --- | --- | --- |
| 0x01 | PC→MCU | 点动 | `ch dir speed` |
| 0x02 | PC→MCU | 零点标定 | `ch` |
| 0x03 | PC→MCU | 总急停 | `en` |
| 0x04 | PC→MCU | 查询状态 | 无 |
| 0x05 | PC→MCU | 上报周期 | `period_ms(uint16)` |
| 0x06 | PC→MCU | 清除故障 | `ch`(0xFF=全部) |
| 0x07 | PC→MCU | 设置编码器 | `ch cnt(int32)` |
| 0x81 | MCU→PC | 状态上报 | 6×12 字节 |
| 0x82 | MCU→PC | 命令应答 | `src_cmd ch result` |
| 0x83 | MCU→PC | 文本日志 | 字符串 |

单通道状态结构体（12 字节，小端）：`ch(1) state(1) err(2) volt_mv(2) curr_ma(2) enc(4)`

详见 `docs/通信协议.md`。

## 五、重新打包 exe

双击 `pc/build.bat`，或在 `pc` 目录执行：

```
pyinstaller --onefile --windowed --name 调角器串口助手 app.py
```

## 六、常见问题

* **搜不到串口**：检查 USB-TTL 驱动（CH340/CP210x/FT232）是否装好。
* **连上但没数据**：确认波特率一致；点「手动查询」看是否有 0x81 回来；状态栏会提示"已连接(无响应)"。
* **CRC 错误计数增加**：波特率不匹配或线太长/干扰，降低波特率或缩短接线。
* **上位机显示乱码**：下位机日志请用 GBK/ASCII 发送（软件按 GBK 解码）。
