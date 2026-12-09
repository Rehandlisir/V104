# -*- coding: utf-8 -*-
"""串口收发线程：读线程负责解析帧并通过信号投递给 UI，发送带互斥保护。"""
from __future__ import annotations

from typing import Optional

from PySide6.QtCore import QMutex, QMutexLocker, QThread, Signal

from protocol import FrameParser, build_frame


class SerialWorker(QThread):
    """帧接收/发送线程，link 可以是 pyserial Serial 或模拟设备 SimLink"""

    frameRx = Signal(int, int, bytes)          # cmd, seq, payload
    frameTx = Signal(int, int, bytes, bytes)   # cmd, seq, payload, frame
    rawBytes = Signal(bytes)                   # 原始接收字节流
    error = Signal(str)
    disconnected = Signal(str)

    def __init__(self, parent=None):
        super().__init__(parent)
        self.link = None
        self.parser = FrameParser()
        self._lock = QMutex()
        self._seq = 0
        self._stop = False

    # ------------------------------ 生命周期 ------------------------------
    def attach(self, link) -> None:
        self.link = link
        self.parser.reset()
        self._stop = False
        self.start()

    def stop(self) -> None:
        self._stop = True
        self.wait(2000)
        link = self.link
        self.link = None
        if link is not None:
            try:
                link.close()
            except Exception:
                pass

    # ------------------------------ 发送 ------------------------------
    def send(self, cmd: int, payload: bytes = b"", note: str = "") -> int:
        """发送一帧，成功返回帧序号 SEQ，失败返回 -1"""
        link = self.link
        if link is None or not getattr(link, "is_open", False):
            return -1
        with QMutexLocker(self._lock):
            self._seq = (self._seq + 1) & 0xFF
            seq = self._seq
            frame = build_frame(cmd, seq, payload)
            try:
                link.write(frame)
            except Exception as exc:
                self.error.emit(f"发送失败: {exc}")
                return -1
        self.frameTx.emit(cmd, seq, payload, frame)
        return seq

    # ------------------------------ 接收循环 ------------------------------
    def run(self) -> None:
        link = self.link
        if link is None:
            return
        while not self._stop:
            try:
                n = link.in_waiting
                data = link.read(n if n else 1)
            except Exception as exc:
                self.error.emit(f"串口异常: {exc}")
                break
            if not data:
                continue
            self.rawBytes.emit(bytes(data))
            try:
                frames = self.parser.feed(bytes(data))
            except Exception as exc:
                self.error.emit(f"解析异常: {exc}")
                continue
            for cmd, seq, payload in frames:
                self.frameRx.emit(cmd, seq, payload)

        reason = "已断开" if self._stop else "串口中断"
        try:
            if link is not None:
                link.close()
        except Exception:
            pass
        if not self._stop:
            self.disconnected.emit(reason)

    # ------------------------------ 统计 ------------------------------
    def counters(self) -> tuple:
        return self.parser.ok_count, self.parser.err_count
