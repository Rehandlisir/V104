# -*- coding: utf-8 -*-
"""调角器串口助手 —— 程序入口"""
from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from PySide6.QtGui import QColor, QPalette
from PySide6.QtWidgets import QApplication

from main_window import MainWindow

DARK_QSS = """
QWidget{background:#1b2027;color:#d8dee9;font-family:"Microsoft YaHei","Segoe UI";font-size:12px;}
QMainWindow,QDialog{background:#1b2027;}
QMenuBar{background:#212832;border-bottom:1px solid #2c3440;}
QMenuBar::item:selected{background:#2f3a48;}
QMenu{background:#212832;border:1px solid #2c3440;}
QMenu::item:selected{background:#2f3a48;}
QGroupBox{border:1px solid #2f3742;border-radius:6px;margin-top:12px;padding:10px 8px 8px 8px;}
QGroupBox::title{subcontrol-origin:margin;left:12px;padding:0 5px;color:#6cb6ff;font-weight:600;}
QPushButton{background:#2b3441;color:#d8dee9;border:1px solid #3a4553;border-radius:4px;padding:5px 12px;}
QPushButton:hover{background:#34404f;}
QPushButton:pressed{background:#263039;}
QPushButton:disabled{background:#252c35;color:#6b7480;border-color:#2c3440;}
QComboBox,QSpinBox,QDoubleSpinBox,QLineEdit{background:#141922;border:1px solid #39434f;border-radius:4px;padding:4px 6px;selection-background-color:#2f5d8a;}
QComboBox QAbstractItemView{background:#141922;border:1px solid #39434f;selection-background-color:#2f5d8a;}
QTableWidget{background:#141922;alternate-background-color:#181e27;gridline-color:#2a323c;border:1px solid #2f3742;}
QHeaderView::section{background:#212832;color:#9fb0c4;border:none;padding:4px 6px;}
QStatusBar{background:#212832;color:#9fb0c4;}
QScrollBar:vertical{background:#141922;width:10px;margin:0;}
QScrollBar::handle:vertical{background:#39434f;border-radius:5px;min-height:24px;}
QScrollBar:horizontal{background:#141922;height:10px;}
QScrollBar::handle:horizontal{background:#39434f;border-radius:5px;}
QDockWidget::title{background:#212832;padding:5px;}
QLabel{font-size:12px;}
"""


def apply_dark_theme(app: QApplication):
    app.setStyle("Fusion")
    pal = QPalette()
    pal.setColor(QPalette.Window, QColor("#1b2027"))
    pal.setColor(QPalette.WindowText, QColor("#d8dee9"))
    pal.setColor(QPalette.Base, QColor("#141922"))
    pal.setColor(QPalette.AlternateBase, QColor("#181e27"))
    pal.setColor(QPalette.ToolTipBase, QColor("#212832"))
    pal.setColor(QPalette.ToolTipText, QColor("#d8dee9"))
    pal.setColor(QPalette.Text, QColor("#d8dee9"))
    pal.setColor(QPalette.Button, QColor("#2b3441"))
    pal.setColor(QPalette.ButtonText, QColor("#d8dee9"))
    pal.setColor(QPalette.Highlight, QColor("#2f5d8a"))
    pal.setColor(QPalette.HighlightedText, QColor("#ffffff"))
    app.setPalette(pal)
    app.setStyleSheet(DARK_QSS)


def selftest() -> int:
    """协议与 UI 自检（源码模式运行：python main.py --selftest）"""
    import struct
    import time

    import protocol as P
    from sim_device import SimLink

    ok = True

    def check(name: str, cond: bool):
        nonlocal ok
        ok = ok and cond
        print(f"[{'PASS' if cond else 'FAIL'}] {name}")

    # 1. CRC 标准向量
    check("CRC16-Modbus('123456789')==0x4B37", P.crc16_modbus(b"123456789") == 0x4B37)

    # 2. 组帧 + 解析回环
    payload = P.enc_motor_ctrl(2, P.ACT_JOG_FWD, 60, 0)
    frame = P.build_frame(P.CMD_MOTOR_CTRL, 0x21, payload)
    parser = P.FrameParser()
    # 加干扰字节，验证同步
    frames = parser.feed(b"\x00\xFF" + frame + b"\xAA")
    # 干扰字节 00 FF 被丢弃，尾部半个帧头 AA 保留等待下一包（故错误计数为 2）
    check("帧同步与CRC校验", len(frames) == 1 and frames[0][0] == P.CMD_MOTOR_CTRL
          and frames[0][2] == payload and parser.err_count == 2)

    # 3. 状态帧编解码
    st_payload = struct.pack("<IBBBB", 12345, 2, 0, 0x3F, 0)
    for i in range(P.CH_NUM):
        st_payload += P.FMT_CH.pack(i, i % 6, 1 << i, 24000, -1500, 120, 365, (i + 1) * 1000)
    st = P.dec_status(st_payload)
    check("状态帧长度 104", len(st_payload) == P.STATUS_PAYLOAD_LEN == 104)
    check("状态帧字段解析", st["uptime_ms"] == 12345 and st["channels"][3]["encoder"] == 4000
          and abs(st["channels"][0]["current_a"] + 1.5) < 1e-6
          and P.fault_text(0x0009) == "过流、堵转")

    # 4. 模拟设备交互
    sim = SimLink()
    p2 = P.FrameParser()

    def read_frames(min_frames: int = 1, timeout: float = 2.0):
        out = []
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            chunk = sim.read(4096)
            if chunk:
                out.extend(p2.feed(chunk))
            if len(out) >= min_frames:
                break
            time.sleep(0.01)
        return out

    sim.write(P.build_frame(P.CMD_GET_STATUS, 1, b""))
    got = read_frames(1)
    check("模拟设备应答状态帧", any(c == P.CMD_STATUS for c, _, _ in got))

    sim.write(P.build_frame(P.CMD_MOTOR_CTRL, 2, P.enc_motor_ctrl(0, P.ACT_JOG_FWD, 60)))
    time.sleep(0.3)
    sim.write(P.build_frame(P.CMD_GET_STATUS, 3, b""))
    st_frames = [f for f in read_frames(1) if f[0] == P.CMD_STATUS]
    if st_frames:
        s = P.dec_status(st_frames[-1][2])
        check("点动后编码器变化", s["channels"][0]["encoder"] != 100)
    else:
        check("点动后编码器变化", False)

    sim.write(P.build_frame(P.CMD_ESTOP, 4, P.enc_estop(1)))
    time.sleep(0.15)
    sim.write(P.build_frame(P.CMD_GET_STATUS, 5, b""))
    estop_seen = False
    for c, _, pl in read_frames(1):
        if c == P.CMD_STATUS and P.dec_status(pl)["estop"] == 1:
            estop_seen = True
    check("急停状态生效", estop_seen)
    sim.close()

    # 5. UI 构建（离屏）
    from PySide6.QtCore import QTimer

    win = MainWindow()
    win.confirm_actions = False
    win.show()
    QTimer.singleShot(300, lambda: None)
    for _ in range(3):
        QApplication.processEvents()
    check("主窗口构建 + 6 路面板", len(win.cards) == 6 and win.monitor is not None)

    # 6. 端到端联调（连接模拟设备 -> 点动 -> 急停 -> 断开）
    idx = win.combo_port.findData("SIM")
    win.combo_port.setCurrentIndex(idx)
    win.connect_port()

    def pump(seconds: float):
        t0 = time.monotonic()
        while time.monotonic() - t0 < seconds:
            QApplication.processEvents()
            time.sleep(0.01)

    pump(1.0)
    check("连接到模拟设备", win.connected)
    check("收到状态并刷新 UI", win.cards[0].lbl_volt.text() != "--" and win.monitor.table.rowCount() > 0)

    win.on_jog_start(0, P.ACT_JOG_FWD)
    pump(0.8)
    enc_txt = win.cards[0].lbl_enc.text()
    check("点动运行中", win.jog_state == (0, P.ACT_JOG_FWD) and enc_txt not in ("--", "100"))
    win.on_jog_stop(0)
    pump(0.3)

    win.on_estop()
    pump(0.4)
    check("急停后禁止点动", not win.cards[0].btn_fwd.isEnabled() and win.lbl_estop.text() == "急停生效")
    win.on_release_estop()
    pump(0.3)

    win.disconnect_port()
    check("断开连接", not win.connected and win.cards[0].lbl_volt.text() == "--")
    win.close()
    print("\n自检结果：", "全部通过" if ok else "存在失败项")
    return 0 if ok else 1


def main() -> int:
    args = [a for a in sys.argv[1:] if a != "--selftest"]
    app = QApplication(sys.argv[:1] + args)
    app.setApplicationName("调角器串口助手")
    app.setOrganizationName("Recliner")
    apply_dark_theme(app)

    if "--selftest" in sys.argv:
        return selftest()

    win = MainWindow()
    win.show()
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
