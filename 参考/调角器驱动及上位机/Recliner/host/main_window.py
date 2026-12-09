# -*- coding: utf-8 -*-
"""调角器串口助手 —— 主窗口"""
from __future__ import annotations

import csv
import datetime as dt
import time
from typing import Dict, Optional, Tuple

from PySide6.QtCore import Qt, QSettings, QTimer, Slot
from PySide6.QtGui import QAction, QFont
from PySide6.QtWidgets import (
    QCheckBox, QComboBox, QDoubleSpinBox, QFormLayout, QGridLayout, QGroupBox,
    QHBoxLayout, QLabel, QMainWindow, QMessageBox, QPushButton, QScrollArea, QSpinBox,
    QStatusBar, QVBoxLayout, QWidget,
)

import protocol as P
from channel_widget import ChannelCard
from raw_monitor import RawMonitor
from serial_worker import SerialWorker
from sim_device import SimLink

try:
    import serial
    from serial.tools import list_ports
    HAS_SERIAL = True
except Exception:                                    # pragma: no cover
    HAS_SERIAL = False

SIM_PORT = "SIM"
BAUDS = ["9600", "19200", "38400", "57600", "115200", "230400", "460800", "921600"]


class MainWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("调角器串口助手  V1.0  ——  六路调角器调试工具")
        self.resize(1180, 820)

        self.settings = QSettings("Recliner", "SerialAssistant")
        self.connected = False
        self.estop_locked = False
        self.device_estop = 0
        self.confirm_actions = True        # 自检模式下关闭弹窗
        self.worker: Optional[SerialWorker] = None
        self.link = None
        self.pending: Dict[int, Tuple[int, float, str]] = {}
        self._last_rx = 0.0
        self._rtt_ms = 0
        self._rx_frames = 0
        self._tx_frames = 0
        self.csv_fp = None
        self.csv_writer = None
        self._last_csv_flush = 0.0

        # 参数（可持久化）
        self.report_period = int(self.settings.value("report_period", 50))
        self.jog_duty = int(self.settings.value("jog_duty", 60))
        self.jog_watchdog = int(self.settings.value("jog_watchdog", 500))
        self.jog_max_ms = int(self.settings.value("jog_max_ms", 10000))
        self.counts_per_rev = int(self.settings.value("counts_per_rev", 1000))
        self.gear_ratio = float(self.settings.value("gear_ratio", 1.0))

        self.cards: list[ChannelCard] = []
        self._build_ui()
        self._build_menu()
        self._build_timers()
        self.refresh_ports()

    # ================================================================== UI
    def _build_ui(self):
        central = QWidget()
        root = QVBoxLayout(central)
        root.setContentsMargins(10, 10, 10, 10)
        root.setSpacing(8)

        # ---------- 串口设置 ----------
        conn = QGroupBox("串口设置")
        hb = QHBoxLayout(conn)
        self.combo_port = QComboBox()
        self.combo_port.setMinimumWidth(240)
        self.btn_refresh = QPushButton("搜索串口")
        self.btn_refresh.clicked.connect(self.refresh_ports)
        self.combo_baud = QComboBox()
        self.combo_baud.addItems(BAUDS)
        saved_baud = str(self.settings.value("baud", "115200"))
        self.combo_baud.setCurrentText(saved_baud if saved_baud in BAUDS else "115200")
        self.combo_databits = QComboBox()
        self.combo_databits.addItems(["8", "7"])
        self.combo_parity = QComboBox()
        self.combo_parity.addItems(["无 N", "奇 O", "偶 E"])
        self.combo_stop = QComboBox()
        self.combo_stop.addItems(["1", "2"])
        self.btn_open = QPushButton("打开串口")
        self.btn_open.setMinimumWidth(110)
        self.btn_open.clicked.connect(self.toggle_connection)
        self.lbl_conn = QLabel("● 未连接")
        self.lbl_conn.setStyleSheet("color:#e74c3c;font-weight:600;")

        for text, widget in (("端口", self.combo_port), ("波特率", self.combo_baud),
                             ("数据位", self.combo_databits), ("校验", self.combo_parity),
                             ("停止位", self.combo_stop)):
            lbl = QLabel(text)
            lbl.setStyleSheet("color:#8895a5;")
            hb.addWidget(lbl)
            hb.addWidget(widget)
        hb.addWidget(self.btn_refresh)
        hb.addWidget(self.btn_open)
        hb.addWidget(self.lbl_conn)
        hb.addStretch(1)
        root.addWidget(conn)

        # ---------- 六路通道 ----------
        ch_box = QGroupBox("六路调角器")
        grid = QGridLayout(ch_box)
        for i in range(P.CH_NUM):
            card = ChannelCard(i)
            card.jogStart.connect(self.on_jog_start)
            card.jogStop.connect(self.on_jog_stop)
            card.zeroCal.connect(self.on_zero_cal)
            card.clearFault.connect(self.on_clear_fault)
            self.cards.append(card)
            grid.addWidget(card, i // 3, i % 3)
        root.addWidget(ch_box, 1)

        # ---------- 全局控制 ----------
        gb = QGroupBox("全局控制")
        gl = QGridLayout(gb)

        self.btn_estop = QPushButton("急  停\nE-STOP")
        self.btn_estop.setMinimumSize(150, 78)
        self.btn_estop.setStyleSheet(
            "QPushButton{background:#c0392b;color:#fff;font-size:18px;font-weight:700;"
            "border-radius:8px;border:2px solid #7f2419;}"
            "QPushButton:pressed{background:#96281b;}"
            "QPushButton:disabled{background:#5a6470;color:#cbd3dd;}")
        self.btn_estop.clicked.connect(self.on_estop)
        self.btn_release = QPushButton("解除急停")
        self.btn_release.clicked.connect(self.on_release_estop)
        self.btn_stop_all = QPushButton("全部停止")
        self.btn_stop_all.clicked.connect(lambda: self.send_cmd(P.CMD_MOTOR_CTRL,
                                                                 P.enc_motor_ctrl(0xFF, P.ACT_STOP, 0),
                                                                 "全部停止"))
        self.btn_clear_all = QPushButton("清除全部故障")
        self.btn_clear_all.clicked.connect(lambda: self.on_clear_fault(0xFF))

        gl.addWidget(self.btn_estop, 0, 0, 3, 1)
        gl.addWidget(self.btn_release, 0, 1)
        gl.addWidget(self.btn_stop_all, 1, 1)
        gl.addWidget(self.btn_clear_all, 2, 1)

        info = QGridLayout()
        self.lbl_sys = QLabel("--")
        self.lbl_estop = QLabel("--")
        self.lbl_comm = QLabel("--")
        self.lbl_online = QLabel("--")
        self.lbl_frames = QLabel("RX 0 / TX 0")
        for i, (name, lbl) in enumerate([("系统状态", self.lbl_sys), ("急停状态", self.lbl_estop),
                                         ("通讯", self.lbl_comm), ("在线通道", self.lbl_online),
                                         ("帧统计", self.lbl_frames)]):
            cap = QLabel(name)
            cap.setStyleSheet("color:#8895a5;")
            info.addWidget(cap, i, 0)
            lbl.setStyleSheet("font-family:Consolas,monospace;")
            info.addWidget(lbl, i, 1)
        gl.addLayout(info, 0, 2, 3, 1)

        # 参数设置
        self.spin_period = QSpinBox()
        self.spin_period.setRange(10, 1000)
        self.spin_period.setSuffix(" ms")
        self.spin_period.setValue(self.report_period)
        self.spin_duty = QSpinBox()
        self.spin_duty.setRange(1, 100)
        self.spin_duty.setSuffix(" %")
        self.spin_duty.setValue(self.jog_duty)
        self.spin_watchdog = QSpinBox()
        self.spin_watchdog.setRange(100, 5000)
        self.spin_watchdog.setSuffix(" ms")
        self.spin_watchdog.setValue(self.jog_watchdog)
        self.spin_cpr = QSpinBox()
        self.spin_cpr.setRange(1, 100000)
        self.spin_cpr.setValue(self.counts_per_rev)
        self.spin_ratio = QDoubleSpinBox()
        self.spin_ratio.setRange(0.01, 1000.0)
        self.spin_ratio.setDecimals(2)
        self.spin_ratio.setValue(self.gear_ratio)
        self.btn_apply = QPushButton("应用参数")
        self.btn_apply.clicked.connect(self.apply_params)
        self.chk_csv = QCheckBox("记录 CSV")
        self.chk_csv.toggled.connect(self.toggle_csv)

        pf = QFormLayout()
        pf.addRow("上报周期", self.spin_period)
        pf.addRow("点动占空比", self.spin_duty)
        pf.addRow("点动看门狗", self.spin_watchdog)
        pf.addRow("编码器/圈", self.spin_cpr)
        pf.addRow("传动比", self.spin_ratio)
        pf.addRow(self.btn_apply)
        pf.addRow(self.chk_csv)
        gl.addLayout(pf, 0, 3, 3, 1)
        gl.setColumnStretch(4, 1)
        root.addWidget(gb)

        # ---------- 原始数据监视（小窗口） ----------
        self.monitor = RawMonitor(self)
        self.addDockWidget(Qt.BottomDockWidgetArea, self.monitor)

        self.setStatusBar(QStatusBar())
        self.statusBar().showMessage("就绪")

        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setWidget(central)
        self.setCentralWidget(scroll)

    def _build_menu(self):
        m_file = self.menuBar().addMenu("文件")
        act_quit = QAction("退出", self)
        act_quit.triggered.connect(self.close)
        m_file.addAction(act_quit)

        m_view = self.menuBar().addMenu("视图")
        self.act_monitor = QAction("原始数据监视窗口", self)
        self.act_monitor.setCheckable(True)
        self.act_monitor.setChecked(True)
        self.act_monitor.triggered.connect(lambda c: self.monitor.setVisible(c))
        m_view.addAction(self.act_monitor)

        m_help = self.menuBar().addMenu("帮助")
        act_proto = QAction("协议说明", self)
        act_proto.triggered.connect(self.show_protocol)
        act_about = QAction("关于", self)
        act_about.triggered.connect(self.show_about)
        m_help.addAction(act_proto)
        m_help.addAction(act_about)

    def _build_timers(self):
        # 状态轮询（冗余于下位机自动上报）
        self.poll_timer = QTimer(self)
        self.poll_timer.setInterval(200)
        self.poll_timer.timeout.connect(self.poll_status)

        # 心跳
        self.ping_timer = QTimer(self)
        self.ping_timer.setInterval(1000)
        self.ping_timer.timeout.connect(self.send_ping)

        # 通讯看门狗 / 状态刷新
        self.watch_timer = QTimer(self)
        self.watch_timer.setInterval(500)
        self.watch_timer.timeout.connect(self.check_comm)

        # 点动重复发送（保持下位机看门狗）
        self.jog_timer = QTimer(self)
        self.jog_timer.setInterval(150)
        self.jog_timer.timeout.connect(self.jog_repeat)
        self.jog_state: Optional[Tuple[int, int]] = None

        # 点动最长时限保护
        self.jog_max_timer = QTimer(self)
        self.jog_max_timer.setSingleShot(True)
        self.jog_max_timer.timeout.connect(self.jog_timeout_stop)

    # ================================================================== 串口
    def refresh_ports(self):
        current = self.combo_port.currentData()
        self.combo_port.clear()
        found = []
        if HAS_SERIAL:
            try:
                for p in list_ports.comports():
                    desc = (p.description or "")
                    hwid = (p.hwid or "")
                    found.append(p.device)
                    self.combo_port.addItem(f"{p.device}  {desc[:38]}", p.device)
                    idx = self.combo_port.count() - 1
                    self.combo_port.setItemData(idx, f"{p.device} | {desc} | {hwid}", Qt.ToolTipRole)
            except Exception as exc:
                self.statusBar().showMessage(f"枚举串口失败: {exc}")
        self.combo_port.addItem("SIM  —— 模拟设备（无硬件联调）", SIM_PORT)
        # 恢复上次端口
        saved = str(self.settings.value("port", ""))
        for i in range(self.combo_port.count()):
            if self.combo_port.itemData(i) == (current or saved):
                self.combo_port.setCurrentIndex(i)
                break
        self.statusBar().showMessage(f"发现 {len(found)} 个串口，另含模拟设备 SIM", 3000)

    def _serial_kwargs(self) -> dict:
        from serial import PARITY_NONE, PARITY_ODD, PARITY_EVEN, STOPBITS_ONE, STOPBITS_TWO
        parity_map = {0: PARITY_NONE, 1: PARITY_ODD, 2: PARITY_EVEN}
        return {
            "baudrate": int(self.combo_baud.currentText()),
            "bytesize": int(self.combo_databits.currentText()),
            "parity": parity_map.get(self.combo_parity.currentIndex(), PARITY_NONE),
            "stopbits": STOPBITS_ONE if self.combo_stop.currentIndex() == 0 else STOPBITS_TWO,
            "timeout": 0.2,
            "write_timeout": 0.5,
        }

    @Slot()
    def toggle_connection(self):
        if self.connected:
            self.disconnect_port()
        else:
            self.connect_port()

    def connect_port(self):
        port = self.combo_port.currentData() or ""
        baud = int(self.combo_baud.currentText())
        try:
            if port == SIM_PORT:
                self.link = SimLink()
            else:
                if not HAS_SERIAL:
                    raise RuntimeError("pyserial 未安装")
                if not port:
                    raise RuntimeError("请选择串口")
                self.link = serial.Serial(port, **self._serial_kwargs())
        except Exception as exc:
            QMessageBox.critical(self, "打开失败", f"无法打开 {port}：\n{exc}")
            return

        self.worker = SerialWorker(self)
        self.worker.frameRx.connect(self.on_frame_rx)
        self.worker.frameTx.connect(self.on_frame_tx)
        self.worker.error.connect(self.on_worker_error)
        self.worker.disconnected.connect(self.on_disconnected)
        self.worker.attach(self.link)

        self.connected = True
        self._last_rx = time.monotonic()
        self.btn_open.setText("关闭串口")
        self.lbl_conn.setText(f"● 已连接 {port} @ {baud}")
        self.lbl_conn.setStyleSheet("color:#2ecc71;font-weight:600;")
        self.combo_port.setEnabled(False)
        self.combo_baud.setEnabled(False)
        self.statusBar().showMessage(f"已连接 {port}")

        self.settings.setValue("port", port)
        self.settings.setValue("baud", self.combo_baud.currentText())

        self.poll_timer.start()
        self.ping_timer.start()
        self.watch_timer.start()
        # 连接后立即配置下位机
        self.send_cmd(P.CMD_REPORT_CFG, P.enc_report_cfg(self.report_period, True), "配置周期上报")
        self.send_cmd(P.CMD_JOG_CFG, P.enc_jog_cfg(0xFF, self.jog_duty, self.jog_watchdog), "配置点动参数")
        self.send_ping()

    def disconnect_port(self):
        self.poll_timer.stop()
        self.ping_timer.stop()
        self.watch_timer.stop()
        self.stop_all_jogs()
        if self.worker:
            self.worker.stop()
            self.worker = None
        self.link = None
        self.connected = False
        self.estop_locked = False
        self.device_estop = 0
        self.btn_open.setText("打开串口")
        self.lbl_conn.setText("● 未连接")
        self.lbl_conn.setStyleSheet("color:#e74c3c;font-weight:600;")
        self.combo_port.setEnabled(True)
        self.combo_baud.setEnabled(True)
        self.btn_estop.setEnabled(True)
        self.set_estop_ui(False)
        self.lbl_sys.setText("--")
        self.lbl_comm.setText("--")
        self.lbl_online.setText("--")
        for c in self.cards:
            c.reset_display()
        self.statusBar().showMessage("已断开")

    # ================================================================== 收发
    def send_cmd(self, cmd: int, payload: bytes = b"", note: str = "") -> bool:
        if not self.connected or self.worker is None:
            return False
        seq = self.worker.send(cmd, payload, note)
        if seq < 0:
            return False
        self._tx_frames += 1
        self.pending[seq] = (cmd, time.monotonic(), note or P.CMD_NAME.get(cmd, hex(cmd)))
        return True

    def poll_status(self):
        if self.connected:
            self.worker.send(P.CMD_GET_STATUS, b"", "轮询状态")

    def send_ping(self):
        if self.connected:
            self.send_cmd(P.CMD_PING, P.enc_ping(), "心跳")

    @Slot(int, int, bytes, bytes)
    def on_frame_tx(self, cmd: int, seq: int, payload: bytes, frame: bytes):
        self.monitor.log("TX", cmd, seq, payload, frame)

    @Slot(int, int, bytes)
    def on_frame_rx(self, cmd: int, seq: int, payload: bytes):
        self._last_rx = time.monotonic()
        self._rx_frames += 1
        frame = P.build_frame(cmd, seq, payload)
        self.monitor.log("RX", cmd, seq, payload, frame)

        if cmd == P.CMD_STATUS:
            try:
                st = P.dec_status(payload)
            except Exception:
                return
            self.apply_status(st)
            if self.csv_writer:
                self.log_csv(st)
        elif cmd == P.CMD_ACK:
            try:
                ack = P.dec_ack(payload)
            except Exception:
                return
            self.handle_ack(ack)
        elif cmd == P.CMD_EVENT:
            try:
                evt = P.dec_event(payload)
            except Exception:
                return
            ch = evt["ch"]
            name = "系统" if ch == 0xFF else f"通道 {ch + 1}"
            self.statusBar().showMessage(
                f"[{name}] 事件：{P.EVT_NAME.get(evt['type'], evt['type'])} "
                f"({P.fault_text(evt['code'])})", 5000)
        elif cmd == P.CMD_PING:
            info = self.pending.pop(seq, None)
            if info:
                self._rtt_ms = (time.monotonic() - info[1]) * 1000

    def handle_ack(self, ack: dict):
        seq = ack["seq"]
        info = self.pending.pop(seq, None)
        result = ack["result"]
        if result != 0:
            name = info[2] if info else P.CMD_NAME.get(ack["ack_cmd"], hex(ack["ack_cmd"]))
            self.statusBar().showMessage(
                f"指令被拒绝：{name} -> {P.RES_NAME.get(result, result)} (code={result})", 6000)
        elif ack["ack_cmd"] == P.CMD_PING and info:
            self._rtt_ms = (time.monotonic() - info[1]) * 1000
        elif ack["ack_cmd"] == P.CMD_ESTOP:
            self.device_estop = ack["value"]
            self.set_estop_ui(bool(self.device_estop))

    def apply_status(self, st: dict):
        self.lbl_sys.setText(P.SYS_NAME.get(st["sys_state"], str(st["sys_state"])))
        online = [str(i + 1) for i in range(P.CH_NUM) if st["ch_mask"] & (1 << i)]
        self.lbl_online.setText(",".join(online) if online else "无")
        estop = bool(st["estop"])
        self.device_estop = 1 if estop else 0
        self.set_estop_ui(estop or self.estop_locked)
        for i, card in enumerate(self.cards):
            if i < len(st["channels"]):
                card.update_status(st["channels"][i], self.counts_per_rev, self.gear_ratio)

    @Slot(str)
    def on_worker_error(self, msg: str):
        self.statusBar().showMessage(msg, 6000)

    @Slot(str)
    def on_disconnected(self, msg: str):
        self.statusBar().showMessage(f"{msg}", 6000)
        self.disconnect_port()

    @Slot()
    def check_comm(self):
        if not self.connected:
            return
        gap = time.monotonic() - self._last_rx
        if gap > 3.0:
            self.lbl_comm.setText(f"中断 {gap:.1f}s")
            self.lbl_comm.setStyleSheet("color:#e74c3c;font-weight:600;font-family:Consolas,monospace;")
            self.stop_all_jogs()
        elif gap > 1.0:
            self.lbl_comm.setText(f"无数据 {gap:.1f}s")
            self.lbl_comm.setStyleSheet("color:#f1c40f;font-weight:600;font-family:Consolas,monospace;")
        else:
            self.lbl_comm.setText(f"正常 RTT≈{self._rtt_ms:.0f}ms")
            self.lbl_comm.setStyleSheet("color:#2ecc71;font-weight:600;font-family:Consolas,monospace;")

        self.lbl_frames.setText(f"RX {self._rx_frames} / TX {self._tx_frames}")
        if self.worker:
            ok, err = self.worker.counters()
            self.monitor.set_error_count(err)
        # 指令超时清理
        now = time.monotonic()
        for seq in [s for s, (_, t, _) in self.pending.items() if now - t > 2.0]:
            item = self.pending.pop(seq)
            self.statusBar().showMessage(f"指令超时无应答：{item[2]}", 4000)

    # ================================================================== 控制
    @Slot(int, int)
    def on_jog_start(self, ch: int, action: int):
        if not self.connected:
            self.statusBar().showMessage("请先连接串口", 3000)
            return
        if self.estop_locked or self.device_estop:
            self.statusBar().showMessage("急停生效中，无法点动", 4000)
            return
        self.jog_state = (ch, action)
        self.send_cmd(P.CMD_MOTOR_CTRL, P.enc_motor_ctrl(ch, action, self.jog_duty),
                      f"CH{ch + 1} {P.ACT_NAME.get(action)}")
        self.jog_timer.start()
        self.jog_max_timer.start(self.jog_max_ms)

    @Slot(int)
    def on_jog_stop(self, ch: int):
        self.jog_timer.stop()
        self.jog_max_timer.stop()
        if self.jog_state and self.jog_state[0] == ch:
            self.jog_state = None
            if self.connected:
                self.worker.send(P.CMD_MOTOR_CTRL, P.enc_motor_ctrl(ch, P.ACT_STOP, 0),
                                 f"CH{ch + 1} 停止")

    def jog_repeat(self):
        if not self.jog_state or not self.connected:
            self.jog_timer.stop()
            return
        ch, action = self.jog_state
        self.worker.send(P.CMD_MOTOR_CTRL, P.enc_motor_ctrl(ch, action, self.jog_duty),
                         f"CH{ch + 1} {P.ACT_NAME.get(action)}(保持)")

    def jog_timeout_stop(self):
        if not self.jog_state:
            return
        ch, _ = self.jog_state
        self.stop_all_jogs()
        self.statusBar().showMessage(f"通道 {ch + 1} 点动超时保护，已自动停止", 5000)

    def stop_all_jogs(self):
        self.jog_timer.stop()
        self.jog_max_timer.stop()
        self.jog_state = None
        for c in self.cards:
            c.release_jog()

    @Slot(int)
    def on_zero_cal(self, ch: int):
        if not self.connected:
            self.statusBar().showMessage("请先连接串口", 3000)
            return
        name = "全部通道" if ch == 0xFF else f"通道 {ch + 1}"
        if self.confirm_actions:
            ret = QMessageBox.question(
                self, "零点标定",
                f"确认对 {name} 执行零点标定？\n将以当前编码器位置作为零点（Encoder = 0）。",
                QMessageBox.Yes | QMessageBox.No, QMessageBox.No)
            if ret != QMessageBox.Yes:
                return
        self.send_cmd(P.CMD_ZERO_CAL, P.enc_zero_cal(ch, P.CAL_SET_ZERO, 0), f"{name} 零点标定")

    @Slot(int)
    def on_clear_fault(self, ch: int):
        if not self.connected:
            return
        name = "全部通道" if ch == 0xFF else f"通道 {ch + 1}"
        self.send_cmd(P.CMD_CLEAR_FAULT, P.enc_ch_sel(ch), f"{name} 清除故障")

    @Slot()
    def on_estop(self):
        if not self.connected:
            QMessageBox.information(self, "急停", "请先连接串口")
            return
        self.stop_all_jogs()
        self.estop_locked = True
        self.set_estop_ui(True)
        self.send_cmd(P.CMD_ESTOP, P.enc_estop(1, 0xFF, 0), "总急停")
        self.statusBar().showMessage("已发送总急停指令", 5000)

    @Slot()
    def on_release_estop(self):
        if not self.connected:
            return
        if self.confirm_actions:
            ret = QMessageBox.warning(
                self, "解除急停",
                "确认解除急停？解除后各通道恢复可控，请确认设备处于安全状态。",
                QMessageBox.Yes | QMessageBox.No, QMessageBox.No)
            if ret != QMessageBox.Yes:
                return
        self.estop_locked = False
        self.send_cmd(P.CMD_ESTOP, P.enc_estop(0, 0xFF, 0), "解除急停")
        self.set_estop_ui(bool(self.device_estop))

    def set_estop_ui(self, active: bool):
        self.btn_estop.setEnabled(not active)
        self.btn_release.setEnabled(active)
        if active:
            self.lbl_estop.setText("急停生效")
            self.lbl_estop.setStyleSheet("color:#e74c3c;font-weight:700;font-family:Consolas,monospace;")
        else:
            self.lbl_estop.setText("正常")
            self.lbl_estop.setStyleSheet("color:#2ecc71;font-weight:600;font-family:Consolas,monospace;")
        for c in self.cards:
            c.set_estop(active)

    # ================================================================== 参数
    @Slot()
    def apply_params(self):
        self.report_period = self.spin_period.value()
        self.jog_duty = self.spin_duty.value()
        self.jog_watchdog = self.spin_watchdog.value()
        self.counts_per_rev = self.spin_cpr.value()
        self.gear_ratio = self.spin_ratio.value()
        for k, v in (("report_period", self.report_period), ("jog_duty", self.jog_duty),
                     ("jog_watchdog", self.jog_watchdog), ("counts_per_rev", self.counts_per_rev),
                     ("gear_ratio", self.gear_ratio)):
            self.settings.setValue(k, v)
        if self.connected:
            self.send_cmd(P.CMD_REPORT_CFG, P.enc_report_cfg(self.report_period, True), "应用上报周期")
            self.send_cmd(P.CMD_JOG_CFG, P.enc_jog_cfg(0xFF, self.jog_duty, self.jog_watchdog), "应用点动参数")
        self.statusBar().showMessage("参数已应用", 3000)

    # ================================================================== CSV
    @Slot(bool)
    def toggle_csv(self, checked: bool):
        if checked:
            name = dt.datetime.now().strftime("recliner_%Y%m%d_%H%M%S.csv")
            try:
                self.csv_fp = open(name, "w", newline="", encoding="utf-8-sig")
                self.csv_writer = csv.writer(self.csv_fp)
                self.csv_writer.writerow(["时间", "通道", "状态", "故障", "电压V", "电流A",
                                          "转速rpm", "温度C", "编码器", "角度deg"])
                self.statusBar().showMessage(f"开始记录：{name}", 5000)
            except Exception as exc:
                QMessageBox.warning(self, "记录失败", str(exc))
                self.chk_csv.setChecked(False)
        else:
            if self.csv_fp:
                self.csv_fp.close()
            self.csv_fp = None
            self.csv_writer = None
            self.statusBar().showMessage("停止记录", 3000)

    def log_csv(self, st: dict):
        now = dt.datetime.now().strftime("%H:%M:%S.%f")[:-3]
        for c in st["channels"]:
            self.csv_writer.writerow([now, c["ch"] + 1, P.RUN_NAME.get(c["run_state"], c["run_state"]),
                                      P.fault_text(c["fault"]), f"{c['voltage_v']:.3f}",
                                      f"{c['current_a']:.4f}", c["speed_rpm"], f"{c['temp_c']:.1f}",
                                      c["encoder"], f"{c['encoder'] / max(1, self.counts_per_rev) * 360.0 / (self.gear_ratio or 1.0):.3f}"])
        if time.monotonic() - self._last_csv_flush > 2.0:
            self.csv_fp.flush()
            self._last_csv_flush = time.monotonic()

    # ================================================================== 杂项
    def show_protocol(self):
        QMessageBox.information(
            self, "通信协议",
            "帧格式：AA 55 VER CMD SEQ LEN PAYLOAD CRC16(LE)\n"
            "波特率 115200 / 8N1，小端，CRC16-Modbus\n\n"
            "状态帧 CMD 0x11：uptime(4) sys_state(1) estop(1) ch_mask(1) rsv(1)\n"
            "  + 6 × [ch(1) run_state(1) fault(2) V(2) I(2) rpm(2) temp(2) enc(4)]\n\n"
            "控制指令：0x12 点动 / 0x13 零点标定 / 0x14 急停 / 0x15 清故障\n"
            "配置指令：0x16 上报周期 / 0x17 点动参数\n\n"
            "详见 docs/通信协议说明.md 与 mcu/recliner_protocol.h")

    def show_about(self):
        QMessageBox.information(self, "关于",
                                "调角器串口助手 V1.0\n六路调角器电机调试上位机\n"
                                "PySide6 + pyserial\n支持模拟设备（端口 SIM）无硬件联调")

    def closeEvent(self, event):
        if self.csv_fp:
            self.csv_fp.close()
        self.stop_all_jogs()
        if self.worker:
            self.worker.stop()
            self.worker = None
        event.accept()
