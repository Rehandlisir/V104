# -*- coding: utf-8 -*-
"""原始数据监视窗口：按结构体字段实时显示收发帧 + 原始 HEX"""
from __future__ import annotations

import csv
import datetime as dt
from typing import List, Tuple

from PySide6.QtCore import Qt, QTimer, Slot
from PySide6.QtGui import QColor
from PySide6.QtWidgets import (
    QAbstractItemView, QCheckBox, QDockWidget, QFileDialog, QHBoxLayout, QHeaderView,
    QLabel, QMessageBox, QPushButton, QTableWidget, QTableWidgetItem, QVBoxLayout, QWidget,
)

import protocol as P


class RawMonitor(QDockWidget):
    """可停靠/悬浮的小窗口，实时显示发送与接收的原始数据"""

    def __init__(self, parent=None):
        super().__init__("原始数据监视", parent)
        self.setObjectName("RawMonitorDock")
        self.setAllowedAreas(Qt.BottomDockWidgetArea | Qt.TopDockWidgetArea |
                             Qt.RightDockWidgetArea | Qt.LeftDockWidgetArea)

        self._pending: List[Tuple[str, int, int, bytes, bytes]] = []
        self._paused = False
        self._auto_scroll = True
        self._max_rows = 3000
        self._tx_count = 0
        self._rx_count = 0
        self._err_count = 0

        self._build_ui()
        self._flush_timer = QTimer(self)
        self._flush_timer.setInterval(100)
        self._flush_timer.timeout.connect(self._flush)
        self._flush_timer.start()

    # ------------------------------ UI ------------------------------
    def _build_ui(self):
        container = QWidget()
        layout = QVBoxLayout(container)
        layout.setContentsMargins(6, 6, 6, 6)
        layout.setSpacing(4)

        bar = QHBoxLayout()
        self.btn_pause = QPushButton("暂停")
        self.btn_pause.setCheckable(True)
        self.btn_pause.toggled.connect(self._on_pause)
        self.btn_clear = QPushButton("清空")
        self.btn_clear.clicked.connect(self.clear_rows)
        self.btn_export = QPushButton("导出 CSV")
        self.btn_export.clicked.connect(self.export_csv)
        self.chk_scroll = QCheckBox("自动滚动")
        self.chk_scroll.setChecked(True)
        self.chk_scroll.toggled.connect(self._on_scroll)
        self.lbl_stat = QLabel("TX 0 | RX 0 | 错误帧 0")
        self.lbl_stat.setStyleSheet("color:#8895a5;")
        for w in (self.btn_pause, self.btn_clear, self.btn_export, self.chk_scroll):
            bar.addWidget(w)
        bar.addStretch(1)
        bar.addWidget(self.lbl_stat)
        layout.addLayout(bar)

        self.table = QTableWidget(0, 6)
        self.table.setHorizontalHeaderLabels(["时间", "方向", "命令", "SEQ", "解析(结构体字段)", "原始 HEX"])
        self.table.verticalHeader().setVisible(False)
        self.table.setEditTriggers(QAbstractItemView.NoEditTriggers)
        self.table.setSelectionBehavior(QAbstractItemView.SelectRows)
        self.table.setAlternatingRowColors(True)
        hh = self.table.horizontalHeader()
        hh.setSectionResizeMode(0, QHeaderView.ResizeToContents)
        hh.setSectionResizeMode(1, QHeaderView.ResizeToContents)
        hh.setSectionResizeMode(2, QHeaderView.ResizeToContents)
        hh.setSectionResizeMode(3, QHeaderView.ResizeToContents)
        hh.setSectionResizeMode(4, QHeaderView.Stretch)
        hh.setSectionResizeMode(5, QHeaderView.ResizeToContents)
        layout.addWidget(self.table)
        self.setWidget(container)
        self.resize(1000, 240)

    # ------------------------------ 数据入口 ------------------------------
    def log(self, direction: str, cmd: int, seq: int, payload: bytes, frame: bytes):
        if self._paused:
            return
        self._pending.append((direction, cmd, seq, payload, frame))
        if len(self._pending) > 5000:
            del self._pending[:len(self._pending) - 2000]

    def set_error_count(self, n: int):
        self._err_count = n
        self._update_stat()

    def _update_stat(self):
        self.lbl_stat.setText(f"TX {self._tx_count} | RX {self._rx_count} | 错误帧 {self._err_count}")

    # ------------------------------ 内部 ------------------------------
    @Slot(bool)
    def _on_pause(self, checked: bool):
        self._paused = checked
        self.btn_pause.setText("继续" if checked else "暂停")

    @Slot(bool)
    def _on_scroll(self, checked: bool):
        self._auto_scroll = checked

    @Slot()
    def _flush(self):
        if not self._pending:
            return
        batch, self._pending = self._pending[:300], self._pending[300:]
        for direction, cmd, seq, payload, frame in batch:
            self._append_row(direction, cmd, seq, payload, frame)
        self._update_stat()
        if self._auto_scroll:
            self.table.scrollToBottom()

    def _append_row(self, direction: str, cmd: int, seq: int, payload: bytes, frame: bytes):
        row = self.table.rowCount()
        if row >= self._max_rows:
            self.table.removeRow(0)
            row -= 1
        self.table.insertRow(row)
        ts = dt.datetime.now().strftime("%H:%M:%S.%f")[:-3]
        values = [ts, direction,
                  f"{P.CMD_NAME.get(cmd, '0x%02X' % cmd)}(0x{cmd:02X})",
                  str(seq), P.describe(cmd, payload), P.hexstr(frame, 48)]
        for col, text in enumerate(values):
            item = QTableWidgetItem(text)
            item.setToolTip(text)
            if col == 1:
                item.setForeground(QColor("#61afef" if direction == "TX" else "#98c379"))
            self.table.setItem(row, col, item)
        if direction == "TX":
            self._tx_count += 1
        else:
            self._rx_count += 1

    @Slot()
    def clear_rows(self):
        self.table.setRowCount(0)
        self._tx_count = 0
        self._rx_count = 0
        self._update_stat()

    @Slot()
    def export_csv(self):
        path, _ = QFileDialog.getSaveFileName(self, "导出原始数据", "recliner_log.csv", "CSV 文件 (*.csv)")
        if not path:
            return
        try:
            with open(path, "w", newline="", encoding="utf-8-sig") as fp:
                writer = csv.writer(fp)
                writer.writerow(["时间", "方向", "命令", "SEQ", "解析", "原始HEX"])
                for r in range(self.table.rowCount()):
                    writer.writerow([self.table.item(r, c).text() if self.table.item(r, c) else ""
                                     for c in range(self.table.columnCount())])
            QMessageBox.information(self, "导出成功", f"已导出到：\n{path}")
        except Exception as exc:
            QMessageBox.warning(self, "导出失败", str(exc))
