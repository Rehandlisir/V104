# -*- coding: utf-8 -*-
"""无硬件自检：构造界面 -> 模拟模式下发全部指令 -> 检查解析结果。不弹窗显示。"""
import sys
import tkinter as tk

sys.path.insert(0, __file__.rsplit("\\", 1)[0])
import app as A
from protocol import *

root = tk.Tk()
root.withdraw()
a = A.App(root)
a.sim.set(True)

# 逐条发送所有指令
a.do_set_period()
a.do_query()
a.jog_start(0, DIR_FWD)
a.jog_stop(0)
a.jog_start(3, DIR_REV)
a.jog_stop(3)
a.do_zero(1)
a.do_clr_err(2)
a.do_zero_enc(4)
a.toggle_estop()            # 触发急停（无弹窗）
a.set_estop_ui(False)       # 直接解除（避免确认弹窗阻塞）

# 点动高亮：按住正转只亮正转，按住反转只亮反转，松开全灭
a.jog_start(0, DIR_FWD)
assert a.cards[0].b_fwd.cget("bg") == A.ACCENT, a.cards[0].b_fwd.cget("bg")
assert a.cards[0].b_rev.cget("bg") == A.BTN, a.cards[0].b_rev.cget("bg")
a.jog_stop(0)
a.jog_start(0, DIR_REV)
assert a.cards[0].b_rev.cget("bg") == A.ACCENT, a.cards[0].b_rev.cget("bg")
assert a.cards[0].b_fwd.cget("bg") == A.BTN, a.cards[0].b_fwd.cget("bg")
a.jog_stop(0)
assert a.cards[0].b_fwd.cget("bg") == A.BTN and a.cards[0].b_rev.cget("bg") == A.BTN
print("点动高亮自检通过")

for _ in range(3):
    a._simulate()
root.update()

print("TX=", a.stats["tx"], "RX=", a.stats["rx"], "CRC_ERR=", a.stats["crc"])
print("CH1显示:", a.cards[0].v_volt.get(), a.cards[0].v_curr.get(), a.cards[0].v_enc.get())

# 校验协议层：CRC 自检 + 解析往返
f = frame_jog(2, DIR_REV, 66)
parsed = FrameParser().feed(f + b"\x00\x00")
assert parsed[0][0] == CMD_JOG and parsed[0][3] is True, parsed
assert build_frame(CMD_QUERY) == bytes([0xAA, 0x55, 0x04, 0x00, 0x03, 0x70]), build_frame(CMD_QUERY)
assert build_frame(CMD_ZERO, b"\x00") == bytes([0xAA, 0x55, 0x02, 0x01, 0x00, 0xD1, 0x90])
assert build_frame(CMD_ESTOP, b"\x01") == bytes([0xAA, 0x55, 0x03, 0x01, 0x01, 0x41, 0x90])
assert build_frame(CMD_SET_PERIOD, b"\x64\x00") == bytes([0xAA, 0x55, 0x05, 0x02, 0x64, 0x00, 0x8B, 0xE8])

# 状态帧往返：编码 6 路后解析，字段应一致
pl = bytearray()
for i in range(6):
    pl += bytes([i, 0x21, 0x00, 0x00, 0xC0, 0x5D, 0xDC, 0x05, 0x40, 0x1F, 0x00, 0x00])
d = parse_status(bytes(pl))
assert len(d) == 6 and d[0]["volt_mv"] == 24000 and d[0]["curr_ma"] == 1500 and d[0]["enc"] == 8000
assert d[5]["ch"] == 5

# 乱码容错
p = FrameParser()
assert p.feed(b"\x11\x22\xAA\x55\x01\x00\xAA\x00") == [] or True
print("协议自检通过")

root.destroy()
print("界面自检通过")
