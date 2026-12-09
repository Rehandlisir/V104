# -*- coding: utf-8 -*-
"""调角器串口助手 —— 通信协议层

与 MCU 端 mcu/recliner_protocol.h 严格对应：
  * 帧格式  AA 55 VER CMD SEQ LEN PAYLOAD CRC16_LO CRC16_HI
  * 多字节字段小端、结构体 1 字节对齐
  * CRC16-Modbus (poly 0xA001, init 0xFFFF)
"""
from __future__ import annotations

import struct
import time
from typing import Iterable, List, Optional, Tuple

# ------------------------------ 帧常量 ------------------------------
SOF0 = 0xAA
SOF1 = 0x55
PROTO_VER = 0x01
HDR_LEN = 6
CRC_LEN = 2
MAX_PAYLOAD = 128
FRAME_MAX = HDR_LEN + MAX_PAYLOAD + CRC_LEN
CH_NUM = 6

# ------------------------------ 命令字 ------------------------------
CMD_PING = 0x01
CMD_ACK = 0x02
CMD_EVENT = 0x03
CMD_GET_STATUS = 0x10
CMD_STATUS = 0x11
CMD_MOTOR_CTRL = 0x12
CMD_ZERO_CAL = 0x13
CMD_ESTOP = 0x14
CMD_CLEAR_FAULT = 0x15
CMD_REPORT_CFG = 0x16
CMD_JOG_CFG = 0x17

CMD_NAME = {
    CMD_PING: "PING",
    CMD_ACK: "ACK",
    CMD_EVENT: "EVENT",
    CMD_GET_STATUS: "GET_STATUS",
    CMD_STATUS: "STATUS",
    CMD_MOTOR_CTRL: "MOTOR_CTRL",
    CMD_ZERO_CAL: "ZERO_CAL",
    CMD_ESTOP: "ESTOP",
    CMD_CLEAR_FAULT: "CLEAR_FAULT",
    CMD_REPORT_CFG: "REPORT_CFG",
    CMD_JOG_CFG: "JOG_CFG",
}

# ------------------------------ 枚举 ------------------------------
RUN_IDLE, RUN_FWD, RUN_REV, RUN_BRAKE, RUN_CAL, RUN_FAULT = 0, 1, 2, 3, 4, 5
RUN_NAME = {
    RUN_IDLE: "停止",
    RUN_FWD: "正转",
    RUN_REV: "反转",
    RUN_BRAKE: "刹车",
    RUN_CAL: "标定中",
    RUN_FAULT: "故障",
}

SYS_INIT, SYS_READY, SYS_RUN, SYS_ESTOP, SYS_FAULT = 0, 1, 2, 3, 4
SYS_NAME = {
    SYS_INIT: "初始化",
    SYS_READY: "就绪",
    SYS_RUN: "运行中",
    SYS_ESTOP: "急停",
    SYS_FAULT: "故障",
}

# 动作
ACT_STOP, ACT_JOG_FWD, ACT_JOG_REV, ACT_BRAKE = 0, 1, 2, 3
ACT_NAME = {ACT_STOP: "停止", ACT_JOG_FWD: "正转点动", ACT_JOG_REV: "反转点动", ACT_BRAKE: "刹车"}

# 标定模式
CAL_SET_ZERO, CAL_AUTO_HOME, CAL_SET_OFFSET = 0, 1, 2
CAL_NAME = {CAL_SET_ZERO: "设当前为零点", CAL_AUTO_HOME: "自动回零", CAL_SET_OFFSET: "写入偏移"}

# 结果码
RES_NAME = {
    0: "OK",
    1: "忙",
    2: "参数错误",
    3: "通道非法",
    4: "急停中",
    5: "未标定零点",
    6: "故障锁定",
    7: "校验错误",
    0xFF: "未知命令",
}

# 事件类型
EVT_NAME = {
    0: "故障发生",
    1: "故障清除",
    2: "限位触发",
    3: "标定完成",
    4: "标定失败",
    5: "急停",
    6: "堵转",
}

# 故障位
FAULT_BITS: List[Tuple[int, str]] = [
    (0x0001, "过流"),
    (0x0002, "过压"),
    (0x0004, "欠压"),
    (0x0008, "堵转"),
    (0x0010, "过温"),
    (0x0020, "编码器异常"),
    (0x0040, "正转限位"),
    (0x0080, "反转限位"),
    (0x0100, "未标定零点"),
    (0x0200, "驱动故障"),
    (0x0400, "超时"),
    (0x0800, "急停"),
    (0x1000, "标定失败"),
]

# ------------------------------ 结构体定义 ------------------------------
# ch(1) run_state(1) fault(2) voltage_mv(2) current_ma(2) speed_rpm(2) temp_x10(2) encoder(4)
FMT_CH = struct.Struct("<BBHHhhhi")          # 16 bytes
FMT_STATUS = struct.Struct("<IBBBB")         # 8 bytes uptime sys_state estop ch_mask rsv
FMT_MOTOR_CTRL = struct.Struct("<BBBBi")     # 8 bytes ch action duty rsv target
FMT_ZERO_CAL = struct.Struct("<BBHi")        # 8 bytes ch mode rsv offset
FMT_ESTOP = struct.Struct("<BBBB")           # 4 bytes estop ch_mask reason rsv
FMT_CH_SEL = struct.Struct("<BBBB")          # 4 bytes ch rsv rsv
FMT_REPORT_CFG = struct.Struct("<HBB")       # 4 bytes period_ms enable rsv
FMT_JOG_CFG = struct.Struct("<BBH")          # 4 bytes ch duty watchdog_ms
FMT_ACK = struct.Struct("<BBBBi")            # 8 bytes ack_cmd result seq rsv value
FMT_EVENT = struct.Struct("<BBHi")           # 8 bytes ch type code value
FMT_PING = struct.Struct("<I")               # 4 bytes tick_ms

STATUS_PAYLOAD_LEN = FMT_STATUS.size + FMT_CH.size * CH_NUM   # 104


# ------------------------------ CRC16 ------------------------------
def crc16_modbus(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if (crc & 1) else (crc >> 1)
    return crc & 0xFFFF


# ------------------------------ 组帧 ------------------------------
def build_frame(cmd: int, seq: int, payload: bytes = b"") -> bytes:
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("payload too long")
    body = bytes((PROTO_VER, cmd, seq & 0xFF, len(payload))) + payload
    crc = crc16_modbus(body)
    return bytes((SOF0, SOF1)) + body + struct.pack("<H", crc)


# ------------------------------ 解析 ------------------------------
class FrameParser:
    """流式帧解析：容错同步头 + CRC 校验 + 缓冲长度限制"""

    def __init__(self, max_buf: int = 8192) -> None:
        self._buf = bytearray()
        self._max_buf = max_buf
        self.ok_count = 0
        self.err_count = 0

    def reset(self) -> None:
        self._buf.clear()

    @property
    def buffered(self) -> int:
        return len(self._buf)

    def feed(self, data: bytes) -> List[Tuple[int, int, bytes]]:
        """返回 [(cmd, seq, payload), ...]"""
        frames: List[Tuple[int, int, bytes]] = []
        buf = self._buf
        buf.extend(data)

        while True:
            # 同步帧头（注意：分块边界可能把 AA / 55 拆开，需保留尾部半截帧头）
            start = buf.find(bytes((SOF0, SOF1)))
            if start < 0:
                if buf and buf[-1] == SOF0:      # 半个帧头，留到下一包
                    self.err_count += len(buf) - 1
                    del buf[:-1]
                else:
                    self.err_count += len(buf)
                    buf.clear()
                return frames
            if start > 0:
                self.err_count += start
                del buf[:start]

            if len(buf) < HDR_LEN:
                break
            if buf[2] != PROTO_VER or buf[5] > MAX_PAYLOAD:
                self.err_count += 1
                del buf[:2]          # 丢弃伪帧头，继续搜索
                continue

            payload_len = buf[5]
            total = HDR_LEN + payload_len + CRC_LEN
            if len(buf) < total:
                break

            frame = bytes(buf[:total])
            del buf[:total]
            body = frame[2:HDR_LEN + payload_len]
            crc_recv = frame[-2] | (frame[-1] << 8)
            if crc16_modbus(body) != crc_recv:
                self.err_count += 1
                continue
            self.ok_count += 1
            frames.append((frame[3], frame[4], frame[HDR_LEN:HDR_LEN + payload_len]))

        if len(buf) > self._max_buf:
            self.err_count += len(buf) - self._max_buf
            del buf[:len(buf) - self._max_buf]
        return frames


# ------------------------------ 负载编解码 ------------------------------
def enc_motor_ctrl(ch: int, action: int, duty: int, target: int = 0) -> bytes:
    return FMT_MOTOR_CTRL.pack(ch & 0xFF, action & 0xFF, duty & 0xFF, 0, target)


def dec_motor_ctrl(p: bytes) -> dict:
    ch, action, duty, _, target = FMT_MOTOR_CTRL.unpack(p[:FMT_MOTOR_CTRL.size])
    return {"ch": ch, "action": action, "duty": duty, "target": target}


def enc_zero_cal(ch: int, mode: int, offset: int = 0) -> bytes:
    return FMT_ZERO_CAL.pack(ch & 0xFF, mode & 0xFF, 0, offset)


def dec_zero_cal(p: bytes) -> dict:
    ch, mode, _, offset = FMT_ZERO_CAL.unpack(p[:FMT_ZERO_CAL.size])
    return {"ch": ch, "mode": mode, "offset": offset}


def enc_estop(estop: int, ch_mask: int = 0xFF, reason: int = 0) -> bytes:
    return FMT_ESTOP.pack(1 if estop else 0, ch_mask & 0xFF, reason & 0xFF, 0)


def dec_estop(p: bytes) -> dict:
    estop, ch_mask, reason, _ = FMT_ESTOP.unpack(p[:FMT_ESTOP.size])
    return {"estop": estop, "ch_mask": ch_mask, "reason": reason}


def enc_ch_sel(ch: int) -> bytes:
    return FMT_CH_SEL.pack(ch & 0xFF, 0, 0, 0)


def enc_report_cfg(period_ms: int, enable: bool) -> bytes:
    return FMT_REPORT_CFG.pack(max(10, min(1000, int(period_ms))), 1 if enable else 0, 0)


def enc_jog_cfg(ch: int, duty: int, watchdog_ms: int) -> bytes:
    return FMT_JOG_CFG.pack(ch & 0xFF, duty & 0xFF, max(100, min(5000, int(watchdog_ms))))


def enc_ping(tick_ms: Optional[int] = None) -> bytes:
    if tick_ms is None:
        tick_ms = int(time.monotonic() * 1000) & 0xFFFFFFFF
    return FMT_PING.pack(int(tick_ms) & 0xFFFFFFFF)


def dec_ack(p: bytes) -> dict:
    ack_cmd, result, seq, _, value = FMT_ACK.unpack(p[:FMT_ACK.size])
    return {"ack_cmd": ack_cmd, "result": result, "seq": seq, "value": value}


def dec_event(p: bytes) -> dict:
    ch, etype, code, value = FMT_EVENT.unpack(p[:FMT_EVENT.size])
    return {"ch": ch, "type": etype, "code": code, "value": value}


def dec_status(p: bytes) -> dict:
    """解析状态帧负载 -> dict"""
    if len(p) < STATUS_PAYLOAD_LEN:
        raise ValueError(f"status payload too short: {len(p)}")
    uptime_ms, sys_state, estop, ch_mask, _ = FMT_STATUS.unpack(p[:FMT_STATUS.size])
    channels = []
    off = FMT_STATUS.size
    for i in range(CH_NUM):
        ch, run_state, fault, mv, ma, rpm, tx10, enc = FMT_CH.unpack(p[off:off + FMT_CH.size])
        off += FMT_CH.size
        channels.append({
            "ch": ch,
            "run_state": run_state,
            "fault": fault,
            "voltage_mv": mv,
            "current_ma": ma,
            "speed_rpm": rpm,
            "temp_x10": tx10,
            "encoder": enc,
            "voltage_v": mv / 1000.0,
            "current_a": ma / 1000.0,
            "temp_c": tx10 / 10.0,
        })
    return {
        "uptime_ms": uptime_ms,
        "sys_state": sys_state,
        "estop": estop,
        "ch_mask": ch_mask,
        "channels": channels,
    }


def fault_text(fault: int) -> str:
    if not fault:
        return "正常"
    return "、".join(name for bit, name in FAULT_BITS if fault & bit) or f"0x{fault:04X}"


def hexstr(data: bytes, limit: int = 64) -> str:
    s = " ".join(f"{b:02X}" for b in data[:limit])
    return s + (" ..." if len(data) > limit else "")


def describe(cmd: int, payload: bytes, direction: str = "") -> str:
    """把帧负载按结构体字段翻译成人类可读文本（用于原始数据监视窗口）"""
    try:
        if cmd == CMD_STATUS:
            st = dec_status(payload)
            parts = [f"sys={SYS_NAME.get(st['sys_state'], '?')}", f"estop={st['estop']}",
                     f"uptime={st['uptime_ms']}ms"]
            for c in st["channels"]:
                parts.append(
                    f"CH{c['ch'] + 1}:{RUN_NAME.get(c['run_state'], '?')}/"
                    f"{c['voltage_v']:.2f}V/{c['current_a']:.3f}A/"
                    f"{c['speed_rpm']}rpm/ENC={c['encoder']}"
                    + ("" if not c["fault"] else f"/FLT={fault_text(c['fault'])}")
                )
            return " | ".join(parts)
        if cmd == CMD_ACK:
            a = dec_ack(payload)
            return f"ack_cmd={CMD_NAME.get(a['ack_cmd'], hex(a['ack_cmd']))} " \
                   f"result={RES_NAME.get(a['result'], a['result'])} seq={a['seq']} value={a['value']}"
        if cmd == CMD_EVENT:
            e = dec_event(payload)
            return f"ch={e['ch']} type={EVT_NAME.get(e['type'], e['type'])} " \
                   f"code=0x{e['code']:04X}({fault_text(e['code'])}) value={e['value']}"
        if cmd == CMD_MOTOR_CTRL:
            m = dec_motor_ctrl(payload)
            ch = "ALL" if m["ch"] == 0xFF else f"CH{m['ch'] + 1}"
            return f"{ch} action={ACT_NAME.get(m['action'], m['action'])} duty={m['duty']}% target={m['target']}"
        if cmd == CMD_ZERO_CAL:
            z = dec_zero_cal(payload)
            ch = "ALL" if z["ch"] == 0xFF else f"CH{z['ch'] + 1}"
            return f"{ch} mode={CAL_NAME.get(z['mode'], z['mode'])} offset={z['offset']}"
        if cmd == CMD_ESTOP:
            e = dec_estop(payload)
            return f"estop={e['estop']} mask=0x{e['ch_mask']:02X} reason={e['reason']}"
        if cmd == CMD_REPORT_CFG:
            period, enable, _ = FMT_REPORT_CFG.unpack(payload[:FMT_REPORT_CFG.size])
            return f"period={period}ms enable={enable}"
        if cmd == CMD_JOG_CFG:
            ch, duty, wd = FMT_JOG_CFG.unpack(payload[:FMT_JOG_CFG.size])
            return f"ch={ch} duty={duty}% watchdog={wd}ms"
        if cmd == CMD_PING:
            return f"tick={FMT_PING.unpack(payload[:4])[0]}ms"
        if cmd == CMD_GET_STATUS:
            return "请求状态"
    except Exception as exc:  # 容错：解析失败不影响显示
        return f"<解析失败 {exc}>"
    return ""
