# -*- coding: utf-8 -*-
"""单路调角器通道面板：状态指示 / 遥测 / 点动 / 零点标定"""
from __future__ import annotations

from PySide6.QtCore import Signal, Qt
from PySide6.QtWidgets import (
    QGridLayout, QGroupBox, QHBoxLayout, QLabel, QPushButton, QSizePolicy, QVBoxLayout,
)

import protocol as P

STATE_COLOR = {
    P.RUN_IDLE: "#5a6470",     # 灰：停止
    P.RUN_FWD: "#2ecc71",      # 绿：正转
    P.RUN_REV: "#27ae60",      # 绿：反转
    P.RUN_BRAKE: "#f1c40f",    # 黄：刹车
    P.RUN_CAL: "#3498db",      # 蓝：标定中
    P.RUN_FAULT: "#e74c3c",    # 红：故障
}


class ChannelCard(QGroupBox):
    jogStart = Signal(int, int)      # ch, action
    jogStop = Signal(int)
    zeroCal = Signal(int)
    clearFault = Signal(int)

    def __init__(self, ch: int, parent=None):
        super().__init__(f"通道 {ch + 1}", parent)
        self.ch = ch
        self._jogging = False
        self._build_ui()

    # ------------------------------ UI ------------------------------
    def _build_ui(self):
        self.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Fixed)

        self.led = QLabel()
        self.led.setFixedSize(18, 18)
        self.led.setToolTip("运行状态指示")
        self.lbl_state = QLabel("停止")
        self.lbl_state.setStyleSheet("font-weight:600;")
        self.lbl_fault = QLabel("正常")
        self.lbl_fault.setStyleSheet("color:#2ecc71;")
        self.lbl_fault.setToolTip("故障指示")

        head = QHBoxLayout()
        head.addWidget(self.led)
        head.addWidget(self.lbl_state)
        head.addStretch(1)
        head.addWidget(QLabel("故障:"))
        head.addWidget(self.lbl_fault)

        grid = QGridLayout()
        self.lbl_volt = QLabel("--")
        self.lbl_curr = QLabel("--")
        self.lbl_speed = QLabel("--")
        self.lbl_temp = QLabel("--")
        self.lbl_enc = QLabel("--")
        self.lbl_angle = QLabel("--")
        items = [("电压", self.lbl_volt), ("电流", self.lbl_curr), ("转速", self.lbl_speed),
                 ("温度", self.lbl_temp), ("编码器", self.lbl_enc), ("角度", self.lbl_angle)]
        for i, (name, lbl) in enumerate(items):
            cap = QLabel(name)
            cap.setStyleSheet("color:#8895a5;")
            grid.addWidget(cap, i // 3, (i % 3) * 2)
            lbl.setStyleSheet("font-family:Consolas,Menlo,monospace;font-size:13px;")
            grid.addWidget(lbl, i // 3, (i % 3) * 2 + 1)
        grid.setColumnStretch(1, 1)
        grid.setColumnStretch(3, 1)
        grid.setColumnStretch(5, 1)

        self.btn_fwd = QPushButton("正转 ◀ 按住")
        self.btn_rev = QPushButton("反转 按住 ▶")
        self.btn_stop = QPushButton("停止")
        self.btn_zero = QPushButton("零点标定")
        self.btn_clear = QPushButton("清除故障")
        for b in (self.btn_fwd, self.btn_rev):
            b.setMinimumHeight(34)
            b.setStyleSheet("QPushButton{background:#2b7a4b;color:#fff;border:none;border-radius:4px;}"
                            "QPushButton:pressed{background:#1e5c38;}"
                            "QPushButton:disabled{background:#3a4150;color:#8b95a5;}")
        self.btn_fwd.pressed.connect(lambda: self._on_press(P.ACT_JOG_FWD))
        self.btn_rev.pressed.connect(lambda: self._on_press(P.ACT_JOG_REV))
        for b in (self.btn_fwd, self.btn_rev):
            b.released.connect(self._on_release)
        self.btn_stop.clicked.connect(lambda: self.jogStop.emit(self.ch))
        self.btn_zero.clicked.connect(lambda: self.zeroCal.emit(self.ch))
        self.btn_clear.clicked.connect(lambda: self.clearFault.emit(self.ch))
        self.btn_zero.setStyleSheet("QPushButton{background:#1f6feb;color:#fff;border:none;border-radius:4px;}"
                                    "QPushButton:disabled{background:#3a4150;color:#8b95a5;}")

        btns = QGridLayout()
        btns.addWidget(self.btn_fwd, 0, 0)
        btns.addWidget(self.btn_rev, 0, 1)
        btns.addWidget(self.btn_stop, 1, 0)
        btns.addWidget(self.btn_zero, 1, 1)
        btns.addWidget(self.btn_clear, 2, 0, 1, 2)

        layout = QVBoxLayout(self)
        layout.addLayout(head)
        layout.addLayout(grid)
        layout.addLayout(btns)
        self._set_led("#5a6470")

    # ------------------------------ 交互 ------------------------------
    def _on_press(self, action: int):
        self._jogging = True
        self.jogStop.emit(self.ch)          # 先停，避免方向冲突
        self.jogStart.emit(self.ch, action)

    def _on_release(self):
        if self._jogging:
            self._jogging = False
            self.jogStop.emit(self.ch)

    def release_jog(self):
        """外部（急停/断线）强制松开点动"""
        self._jogging = False
        for b in (self.btn_fwd, self.btn_rev):
            if b.isDown():
                b.setDown(False)

    def _set_led(self, color: str):
        self.led.setStyleSheet(
            f"background:{color};border-radius:9px;border:1px solid #10151c;")

    # ------------------------------ 数据刷新 ------------------------------
    def update_status(self, d: dict, counts_per_rev: int, gear_ratio: float):
        state = d.get("run_state", 0)
        fault = d.get("fault", 0)
        color = "#e74c3c" if fault else STATE_COLOR.get(state, "#5a6470")
        self._set_led(color)
        self.lbl_state.setText(P.RUN_NAME.get(state, f"?{state}"))
        if fault:
            self.lbl_fault.setText(P.fault_text(fault))
            self.lbl_fault.setStyleSheet("color:#e74c3c;font-weight:600;")
            self.lbl_fault.setToolTip(P.fault_text(fault))
        else:
            self.lbl_fault.setText("正常")
            self.lbl_fault.setStyleSheet("color:#2ecc71;")

        self.lbl_volt.setText(f"{d.get('voltage_v', 0):.2f} V")
        self.lbl_curr.setText(f"{d.get('current_a', 0):.3f} A")
        self.lbl_speed.setText(f"{d.get('speed_rpm', 0)} rpm")
        self.lbl_temp.setText(f"{d.get('temp_c', 0):.1f} ℃")
        enc = d.get("encoder", 0)
        self.lbl_enc.setText(f"{enc}")
        cpr = max(1, counts_per_rev)
        ratio = gear_ratio if gear_ratio > 0 else 1.0
        self.lbl_angle.setText(f"{enc / cpr * 360.0 / ratio:.2f} °")

    def reset_display(self):
        self._set_led("#5a6470")
        self.lbl_state.setText("离线")
        self.lbl_fault.setText("--")
        self.lbl_fault.setStyleSheet("color:#8895a5;")
        for lbl in (self.lbl_volt, self.lbl_curr, self.lbl_speed, self.lbl_temp,
                    self.lbl_enc, self.lbl_angle):
            lbl.setText("--")

    def set_estop(self, active: bool):
        self.btn_fwd.setEnabled(not active)
        self.btn_rev.setEnabled(not active)
        self.btn_zero.setEnabled(not active)
        if active:
            self.release_jog()
