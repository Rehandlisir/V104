# -*- coding: utf-8 -*-
"""模拟下位机（接口兼容 pyserial），用于无硬件时的软件联调/演示。

行为与真实固件保持一致：PING 应答、周期上报状态、点动看门狗、急停、零点标定、
限位保护等。上位机选择端口 "SIM" 时启用。
"""
from __future__ import annotations

import random
import struct
import threading
import time

from protocol import (
    ACT_JOG_FWD, ACT_JOG_REV, CAL_AUTO_HOME, CAL_SET_OFFSET, CAL_SET_ZERO,
    CH_NUM, CMD_ACK, CMD_CLEAR_FAULT, CMD_ESTOP, CMD_EVENT, CMD_GET_STATUS, CMD_JOG_CFG,
    CMD_MOTOR_CTRL, CMD_PING, CMD_REPORT_CFG, CMD_STATUS, CMD_ZERO_CAL,
    FMT_CH, FMT_STATUS, FMT_PING, FrameParser, build_frame,
)


class SimChannel:
    def __init__(self, idx: int):
        self.idx = idx
        self.run_state = 0
        self.fault = 0
        self.voltage_mv = 24000
        self.current_ma = 0
        self.speed_rpm = 0
        self.temp_x10 = 320
        self.encoder = (idx + 1) * 100
        self.duty = 0
        self.last_cmd_ms = 0.0

    def clear_fault(self):
        self.fault = 0
        if self.run_state == 5:
            self.run_state = 0


class SimLink:
    """模拟串口：write() 接收上位机帧，read() 返回下位机帧"""

    ENCODER_LIMIT = 60000      # 行程限位（计数）

    def __init__(self, name: str = "SIM"):
        self.name = name
        self.port = name
        self.baudrate = 115200
        self.timeout = 0.2
        self.is_open = True

        self._buf = bytearray()
        self._cv = threading.Condition()
        self._parser = FrameParser()
        self._stop = threading.Event()

        self.channels = [SimChannel(i) for i in range(CH_NUM)]
        self.estop = 0
        self.sys_state = 1
        self.uptime_ms = 0
        self.period_ms = 50
        self.auto_report = True
        self.jog_duty = 60
        self.watchdog_ms = 500
        self._seq = 0
        self._last_report = 0.0

        self._thread = threading.Thread(target=self._task, daemon=True)
        self._thread.start()

    # ------------------------------ pyserial 兼容接口 ------------------------------
    @property
    def in_waiting(self) -> int:
        with self._cv:
            return len(self._buf)

    def read(self, size: int = 1) -> bytes:
        with self._cv:
            if not self._buf:
                self._cv.wait(self.timeout or 0.2)
            if not self._buf:
                return b""
            n = min(size, len(self._buf))
            data = bytes(self._buf[:n])
            del self._buf[:n]
            return data

    def write(self, data: bytes) -> int:
        for cmd, _seq, payload in self._parser.feed(bytes(data)):
            self._handle(cmd, _seq, payload)
        return len(data)

    def reset_input_buffer(self):
        with self._cv:
            self._buf.clear()

    def reset_output_buffer(self):
        pass

    def close(self):
        self._stop.set()
        with self._cv:
            self._cv.notify_all()
        self.is_open = False

    # ------------------------------ 内部逻辑 ------------------------------
    def _push(self, cmd: int, payload: bytes):
        self._seq = (self._seq + 1) & 0xFF
        frame = build_frame(cmd, self._seq, payload)
        with self._cv:
            self._buf.extend(frame)
            self._cv.notify_all()

    def _next_seq(self) -> int:
        self._seq = (self._seq + 1) & 0xFF
        return self._seq

    def _ack(self, ack_cmd: int, result: int, seq: int, value: int = 0):
        self._push(CMD_ACK, struct.pack("<BBBBi", ack_cmd, result, seq, 0, value))

    def _event(self, ch: int, etype: int, code: int, value: int = 0):
        self._push(CMD_EVENT, struct.pack("<BBHi", ch, etype, code, value))

    def _status_payload(self) -> bytes:
        mask = 0
        for c in self.channels:
            mask |= (1 << c.idx)
        payload = FMT_STATUS.pack(int(self.uptime_ms), self.sys_state, self.estop, mask, 0)
        for c in self.channels:
            payload += FMT_CH.pack(c.idx, c.run_state, c.fault, c.voltage_mv,
                                   c.current_ma, c.speed_rpm, c.temp_x10, c.encoder)
        return payload

    def _send_status(self):
        self._push(CMD_STATUS, self._status_payload())

    def _targets(self, ch_field: int):
        if ch_field == 0xFF:
            return list(range(CH_NUM))
        if 0 <= ch_field < CH_NUM:
            return [ch_field]
        return []

    def _handle(self, cmd: int, seq: int, payload: bytes):
        if cmd == CMD_PING:
            tick = FMT_PING.unpack(payload[:4])[0] if len(payload) >= 4 else 0
            self._push(CMD_PING, FMT_PING.pack(tick))
            return

        if cmd == CMD_GET_STATUS:
            self._send_status()
            return

        if cmd == CMD_REPORT_CFG:
            if len(payload) >= 3:
                self.period_ms = struct.unpack_from("<H", payload, 0)[0]
                self.auto_report = bool(payload[2])
            self._ack(cmd, 0, seq, self.period_ms)
            return

        if cmd == CMD_JOG_CFG:
            if len(payload) >= 4:
                self.jog_duty = payload[1]
                self.watchdog_ms = struct.unpack_from("<H", payload, 2)[0]
            self._ack(cmd, 0, seq, self.watchdog_ms)
            return

        if cmd == CMD_ESTOP:
            estop = payload[0] if payload else 1
            mask = payload[1] if len(payload) > 1 else 0xFF
            self.estop = 1 if estop else 0
            for i in self._targets(mask):
                c = self.channels[i]
                c.run_state = 0
                c.speed_rpm = 0
                c.current_ma = 0
                c.duty = 0
                if self.estop:
                    c.fault |= 0x0800
                else:
                    c.fault &= ~0x0800
            self.sys_state = 3 if self.estop else 1
            self._ack(cmd, 0, seq, self.estop)
            self._event(0xFF, 5, 0x0800, self.estop)
            return

        if cmd == CMD_CLEAR_FAULT:
            mask = payload[0] if payload else 0xFF
            for i in self._targets(mask):
                self.channels[i].clear_fault()
            self.sys_state = 3 if self.estop else 1
            self._ack(cmd, 0, seq, 0)
            return

        if cmd == CMD_MOTOR_CTRL:
            ch_field = payload[0] if payload else 0xFF
            action = payload[1] if len(payload) > 1 else 0
            duty = payload[2] if len(payload) > 2 else self.jog_duty
            idxs = self._targets(ch_field)
            if not idxs:
                self._ack(cmd, 3, seq, ch_field)
                return
            if self.estop and action in (ACT_JOG_FWD, ACT_JOG_REV):
                self._ack(cmd, 4, seq, 0)
                return
            for i in idxs:
                c = self.channels[i]
                if action in (ACT_JOG_FWD, ACT_JOG_REV):
                    if c.fault & 0x0100:            # 未标定零点
                        self._ack(cmd, 5, seq, i)
                        continue
                    if c.fault & ~0x0100 & 0x7FF:   # 其它故障锁定
                        self._ack(cmd, 6, seq, i)
                        continue
                    c.run_state = 1 if action == ACT_JOG_FWD else 2
                    c.duty = duty or self.jog_duty
                    c.speed_rpm = (c.duty * 2) if action == ACT_JOG_FWD else -(c.duty * 2)
                    c.last_cmd_ms = time.monotonic() * 1000
                else:
                    c.run_state = 0
                    c.speed_rpm = 0
                    c.duty = 0
                    c.current_ma = 0
            self.sys_state = 2 if any(c.run_state in (1, 2) for c in self.channels) else (
                3 if self.estop else 1)
            self._ack(cmd, 0, seq, action)
            return

        if cmd == CMD_ZERO_CAL:
            ch_field = payload[0] if payload else 0xFF
            mode = payload[1] if len(payload) > 1 else 0
            offset = struct.unpack_from("<i", payload, 4)[0] if len(payload) >= 8 else 0
            idxs = self._targets(ch_field)
            if not idxs:
                self._ack(cmd, 3, seq, ch_field)
                return
            for i in idxs:
                c = self.channels[i]
                if mode == CAL_SET_ZERO:
                    c.encoder = 0
                    c.fault &= ~0x0100
                elif mode == CAL_AUTO_HOME:          # 简化：反转到 -limit 后归零
                    c.run_state = 2
                    c.speed_rpm = -120
                    c.encoder = -self.ENCODER_LIMIT
                    c.run_state = 0
                    c.speed_rpm = 0
                    c.encoder = 0
                    c.fault &= ~0x0100
                elif mode == CAL_SET_OFFSET:
                    c.encoder += offset
                    c.fault &= ~0x0100
                self._event(i, 3, 0, c.encoder)
            self._ack(cmd, 0, seq, 0)
            return

        self._ack(cmd, 0xFF, seq, 0)

    def _task(self):
        last = time.monotonic()
        while not self._stop.is_set():
            now = time.monotonic()
            dt = min(0.05, now - last)
            last = now
            self.uptime_ms += dt * 1000
            now_ms = now * 1000

            for c in self.channels:
                if c.run_state in (1, 2):
                    # 点动看门狗：超时未刷新自动停机
                    if now_ms - c.last_cmd_ms > self.watchdog_ms:
                        c.run_state = 0
                        c.speed_rpm = 0
                        c.duty = 0
                    else:
                        c.encoder += int(c.speed_rpm / 60.0 * 1000 * dt)
                        c.current_ma = int(abs(c.duty) * 32 + random.uniform(-40, 40))
                        if c.encoder >= self.ENCODER_LIMIT:
                            c.encoder = self.ENCODER_LIMIT
                            c.run_state = 0
                            c.speed_rpm = 0
                            c.fault |= 0x0040
                            self._event(c.idx, 2, 0x0040, c.encoder)
                        elif c.encoder <= -self.ENCODER_LIMIT:
                            c.encoder = -self.ENCODER_LIMIT
                            c.run_state = 0
                            c.speed_rpm = 0
                            c.fault |= 0x0080
                            self._event(c.idx, 2, 0x0080, c.encoder)
                else:
                    c.current_ma = int(random.uniform(-15, 15))
                    c.speed_rpm = 0
                c.voltage_mv = int(24000 - abs(c.current_ma) * 0.15 + random.uniform(-30, 30))
                c.temp_x10 = min(750, c.temp_x10 + (2 if abs(c.current_ma) > 500 else -1))
                if c.temp_x10 > 700:
                    c.fault |= 0x0010
                if c.fault and c.run_state not in (1, 2) and c.fault & 0x001F:
                    c.run_state = 5

            if self.sys_state not in (3,):
                self.sys_state = 2 if any(c.run_state in (1, 2) for c in self.channels) else 1

            if self.auto_report and (now_ms - self._last_report) >= self.period_ms:
                self._last_report = now_ms
                self._send_status()

            self._stop.wait(0.02)
