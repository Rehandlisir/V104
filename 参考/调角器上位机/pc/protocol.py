# -*- coding: utf-8 -*-
"""调角器串口助手 —— 通信协议实现（与下位机 recliner.h / recliner.c 一一对应）

帧格式: AA 55 | CMD | LEN | PAYLOAD[LEN] | CRC16_L | CRC16_H
"""

SOF1 = 0xAA
SOF2 = 0x55
PAYLOAD_MAX = 128

# ---------------- 命令字：上位机 -> 下位机 ----------------
CMD_JOG = 0x01
CMD_ZERO = 0x02
CMD_ESTOP = 0x03
CMD_QUERY = 0x04
CMD_SET_PERIOD = 0x05
CMD_CLR_ERR = 0x06
CMD_SET_ENC = 0x07

# ---------------- 命令字：下位机 -> 上位机 ----------------
RPT_STATUS = 0x81
RPT_ACK = 0x82
RPT_LOG = 0x83

CMD_NAMES = {
    CMD_JOG: "点动控制",
    CMD_ZERO: "零点标定",
    CMD_ESTOP: "总急停",
    CMD_QUERY: "查询状态",
    CMD_SET_PERIOD: "设置上报周期",
    CMD_CLR_ERR: "清除故障",
    CMD_SET_ENC: "设置编码器",
    RPT_STATUS: "状态上报",
    RPT_ACK: "命令应答",
    RPT_LOG: "文本日志",
}

# ---------------- 应答结果 ----------------
RES_OK = 0
RES_PARAM = 1
RES_CH = 2
RES_ESTOP = 3
RES_BUSY = 4
RES_CMD = 5

RES_NAMES = {
    RES_OK: "成功",
    RES_PARAM: "参数/CRC错误",
    RES_CH: "通道无效",
    RES_ESTOP: "急停中拒绝",
    RES_BUSY: "忙",
    RES_CMD: "不支持的命令",
}

# ---------------- 方向 ----------------
DIR_STOP = 0
DIR_FWD = 1
DIR_REV = 2

DIR_NAMES = {DIR_STOP: "停止", DIR_FWD: "正转", DIR_REV: "反转"}

# ---------------- 运行状态位 ----------------
ST_FWD = 0x01
ST_REV = 0x02
ST_ZEROING = 0x04
ST_ESTOP = 0x08
ST_ZEROED = 0x10
ST_ENABLE = 0x20

# ---------------- 故障位 ----------------
ERR_BITS = [
    (0x0001, "过流"),
    (0x0002, "过压"),
    (0x0004, "欠压"),
    (0x0008, "堵转"),
    (0x0010, "编码器异常"),
    (0x0020, "通讯超时"),
    (0x0040, "未标定零点"),
    (0x0080, "过温"),
    (0x0100, "驱动故障"),
    (0x0200, "限位触发"),
]

CH_NUM = 6          # 通道数量
CH_SIZE = 12        # 单通道状态结构体长度


def crc16_modbus(data: bytes) -> int:
    """Modbus CRC16，多项式 0xA001，初值 0xFFFF"""
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
    return crc & 0xFFFF


def build_frame(cmd: int, payload: bytes = b"") -> bytes:
    """组帧：AA 55 CMD LEN PAYLOAD CRC_L CRC_H"""
    payload = bytes(payload)
    if len(payload) > PAYLOAD_MAX:
        raise ValueError("payload 超长")
    body = bytes([cmd, len(payload)]) + payload
    crc = crc16_modbus(body)
    return bytes([SOF1, SOF2]) + body + bytes([crc & 0xFF, crc >> 8])


class FrameParser:
    """增量式帧解析：feed(字节流) -> [(cmd, payload, raw_frame, crc_ok), ...]"""

    def __init__(self, payload_max: int = PAYLOAD_MAX):
        self.buf = bytearray()
        self.payload_max = payload_max

    def reset(self):
        self.buf.clear()

    def feed(self, data: bytes):
        out = []
        buf = self.buf
        buf.extend(data)

        while True:
            # 同步帧头
            while len(buf) >= 1 and buf[0] != SOF1:
                del buf[0]
            if len(buf) < 2:
                break
            if buf[1] != SOF2:
                del buf[0]
                continue
            if len(buf) < 4:
                break

            cmd = buf[2]
            length = buf[3]
            if length > self.payload_max:      # 长度非法，丢弃该帧头重新同步
                del buf[0]
                continue

            total = 4 + length + 2
            if len(buf) < total:
                break

            frame = bytes(buf[:total])
            payload = frame[4:4 + length]
            crc_recv = frame[total - 2] | (frame[total - 1] << 8)
            crc_calc = crc16_modbus(frame[2:4 + length])
            out.append((cmd, payload, frame, crc_recv == crc_calc))
            del buf[:total]

        if len(buf) > 4096:                    # 异常保护
            buf.clear()
        return out


# ---------------- 业务帧构造 ----------------

def frame_jog(ch: int, dir_: int, speed: int) -> bytes:
    return build_frame(CMD_JOG, bytes([ch, dir_, speed]))


def frame_zero(ch: int) -> bytes:
    return build_frame(CMD_ZERO, bytes([ch]))


def frame_estop(en: int) -> bytes:
    return build_frame(CMD_ESTOP, bytes([1 if en else 0]))


def frame_query() -> bytes:
    return build_frame(CMD_QUERY)


def frame_set_period(ms: int) -> bytes:
    ms = max(0, min(65535, int(ms)))
    return build_frame(CMD_SET_PERIOD, bytes([ms & 0xFF, (ms >> 8) & 0xFF]))


def frame_clr_err(ch: int) -> bytes:
    return build_frame(CMD_CLR_ERR, bytes([ch & 0xFF]))


def frame_set_enc(ch: int, cnt: int) -> bytes:
    v = int(cnt) & 0xFFFFFFFF
    return build_frame(CMD_SET_ENC, bytes([ch, v & 0xFF, (v >> 8) & 0xFF,
                                           (v >> 16) & 0xFF, (v >> 24) & 0xFF]))


# ---------------- 状态帧解析 ----------------

def parse_status(payload: bytes):
    """解析 0x81 状态帧 -> list[dict]"""
    chs = []
    n = len(payload) // CH_SIZE
    for i in range(n):
        b = payload[i * CH_SIZE:(i + 1) * CH_SIZE]
        ch = b[0]
        state = b[1]
        err = b[2] | (b[3] << 8)
        volt_mv = b[4] | (b[5] << 8)
        curr_ma = b[6] | (b[7] << 8)
        enc_raw = b[8] | (b[9] << 8) | (b[10] << 16) | (b[11] << 24)
        enc = enc_raw - (1 << 32) if enc_raw & 0x80000000 else enc_raw
        chs.append({
            "ch": ch,
            "state": state,
            "err": err,
            "volt_mv": volt_mv,
            "curr_ma": curr_ma,
            "enc": enc,
        })
    return chs


def state_text(state: int) -> str:
    if state & ST_ZEROING:
        return "标定中"
    if state & ST_FWD:
        return "正转运行"
    if state & ST_REV:
        return "反转运行"
    if state & ST_ESTOP:
        return "急停"
    if state & ST_ENABLE:
        return "就绪"
    return "未使能"


def err_text(err: int) -> str:
    if err == 0:
        return "无"
    return ",".join(name for mask, name in ERR_BITS if err & mask)


def hexstr(data: bytes, limit: int = 64) -> str:
    s = " ".join(f"{b:02X}" for b in data[:limit])
    if len(data) > limit:
        s += f" ...(+{len(data) - limit})"
    return s
