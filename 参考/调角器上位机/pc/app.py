# -*- coding: utf-8 -*-
"""调角器串口助手  V1.0
六路调角器上位机：状态监测 / 点动 / 零点标定 / 总急停 / 原始数据监视

运行: python app.py
打包: build.bat  ->  dist/调角器串口助手.exe
"""

import os
import sys
import time
import queue
import random
import struct
import threading
import datetime
import tkinter as tk
from tkinter import ttk, messagebox, filedialog

import serial
import serial.tools.list_ports

from protocol import *

# ---------------- 让 Windows 下字体不发虚 ----------------
try:
    from ctypes import windll
    windll.shcore.SetProcessDpiAwareness(1)
except Exception:
    pass

# ---------------- 主题配色 ----------------
BG = "#151a21"
PANEL = "#1d2430"
CARD = "#232c3a"
CARD2 = "#1b2230"
TEXT = "#e6edf3"
DIM = "#8b98a9"
ACCENT = "#3d8bfd"
OK = "#3fb950"
WARN = "#d29922"
ERR = "#f85149"
BTN = "#2b3543"
BTN_ACT = "#3b4757"
MONO = ("Consolas", 10)
MONO_B = ("Consolas", 15, "bold")
FONT = ("Microsoft YaHei UI", 10)
FONT_B = ("Microsoft YaHei UI", 11, "bold")
FONT_T = ("Microsoft YaHei UI", 13, "bold")

BAUDS = [9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600]


def mkbtn(parent, text, cmd=None, bg=BTN, fg=TEXT, font=FONT, width=None, padx=10, pady=5):
    b = tk.Button(parent, text=text, command=cmd, bg=bg, fg=fg, activebackground=BTN_ACT,
                  activeforeground=TEXT, relief="flat", bd=0, font=font,
                  padx=padx, pady=pady, cursor="hand2", width=width,
                  highlightthickness=0, disabledforeground="#5b6675")
    return b


# ==========================================================================
#  单路通道卡片
# ==========================================================================
class ChannelCard:
    def __init__(self, parent, idx, app):
        self.idx = idx
        self.app = app
        self.data = {"ch": idx, "state": 0, "err": 0, "volt_mv": 0, "curr_ma": 0, "enc": 0}
        self.hold = tk.BooleanVar(value=False)

        f = tk.Frame(parent, bg=CARD, highlightbackground="#334052",
                     highlightthickness=1, bd=0)
        f.columnconfigure(0, weight=1)
        self.frame = f

        # 标题行
        top = tk.Frame(f, bg=CARD)
        top.grid(row=0, column=0, sticky="ew", padx=8, pady=(6, 2))
        tk.Label(top, text=f"通道 {idx + 1}", font=FONT_T, bg=CARD, fg=TEXT).pack(side="left")
        self.led = tk.Label(top, text="●", font=("Consolas", 16), bg=CARD, fg=DIM)
        self.led.pack(side="left", padx=(6, 0))
        self.lbl_state = tk.Label(top, text="未连接", font=FONT, bg=CARD, fg=DIM)
        self.lbl_state.pack(side="right")

        # 数据行
        grid = tk.Frame(f, bg=CARD)
        grid.grid(row=1, column=0, sticky="ew", padx=8, pady=2)
        for c in range(4):
            grid.columnconfigure(c, weight=1)

        tk.Label(grid, text="电压", font=("Microsoft YaHei UI", 9), bg=CARD, fg=DIM).grid(row=0, column=0)
        tk.Label(grid, text="电流", font=("Microsoft YaHei UI", 9), bg=CARD, fg=DIM).grid(row=0, column=1)
        self.v_volt = tk.StringVar(value="--.-- V")
        self.v_curr = tk.StringVar(value="-.--- A")
        tk.Label(grid, textvariable=self.v_volt, font=MONO_B, bg=CARD, fg=TEXT).grid(row=1, column=0, sticky="w")
        tk.Label(grid, textvariable=self.v_curr, font=MONO_B, bg=CARD, fg=TEXT).grid(row=1, column=1, sticky="w")

        tk.Label(grid, text="编码器计数", font=("Microsoft YaHei UI", 9), bg=CARD, fg=DIM).grid(row=2, column=0)
        tk.Label(grid, text="故障", font=("Microsoft YaHei UI", 9), bg=CARD, fg=DIM).grid(row=2, column=1)
        self.v_enc = tk.StringVar(value="0")
        self.v_err = tk.StringVar(value="无")
        self.lbl_enc = tk.Label(grid, textvariable=self.v_enc, font=MONO_B, bg=CARD, fg=ACCENT)
        self.lbl_enc.grid(row=3, column=0, sticky="w")
        self.lbl_err = tk.Label(grid, textvariable=self.v_err, font=FONT, bg=CARD, fg=DIM, anchor="w")
        self.lbl_err.grid(row=3, column=1, sticky="w")

        # 零点标志
        self.lbl_zero = tk.Label(f, text="零点未标定", font=("Microsoft YaHei UI", 9), bg=CARD, fg=WARN)
        self.lbl_zero.grid(row=2, column=0, sticky="w", padx=10)

        # 按钮行
        br = tk.Frame(f, bg=CARD)
        br.grid(row=3, column=0, sticky="ew", padx=8, pady=(2, 4))
        self.b_fwd = mkbtn(br, "正转 ▲", bg=BTN, padx=6, pady=3)
        self.b_rev = mkbtn(br, "反转 ▼", bg=BTN, padx=6, pady=3)
        self.b_fwd.pack(side="left", fill="x", expand=True, padx=(0, 3))
        self.b_rev.pack(side="left", fill="x", expand=True, padx=3)
        self.b_fwd.bind("<ButtonPress-1>", lambda e: app.jog_start(idx, DIR_FWD))
        self.b_fwd.bind("<ButtonRelease-1>", lambda e: app.jog_stop(idx))
        self.b_rev.bind("<ButtonPress-1>", lambda e: app.jog_start(idx, DIR_REV))
        self.b_rev.bind("<ButtonRelease-1>", lambda e: app.jog_stop(idx))

        br2 = tk.Frame(f, bg=CARD)
        br2.grid(row=4, column=0, sticky="ew", padx=8, pady=(0, 8))
        self.b_zero = mkbtn(br2, "零点标定", bg=ACCENT, padx=4, pady=3, font=("Microsoft YaHei UI", 9))
        self.b_zero.pack(side="left", fill="x", expand=True, padx=(0, 3))
        self.b_clr = mkbtn(br2, "清错", padx=4, pady=3, font=("Microsoft YaHei UI", 9))
        self.b_clr.pack(side="left", fill="x", expand=True, padx=3)
        self.b_zenc = mkbtn(br2, "编码器清零", padx=4, pady=3, font=("Microsoft YaHei UI", 9))
        self.b_zenc.pack(side="left", fill="x", expand=True, padx=(3, 0))
        self.b_zero.configure(command=lambda: app.do_zero(idx))
        self.b_clr.configure(command=lambda: app.do_clr_err(idx))
        self.b_zenc.configure(command=lambda: app.do_zero_enc(idx))

        cb = tk.Checkbutton(f, text="松手保持运转", variable=self.hold, bg=CARD, fg=DIM,
                            activebackground=CARD, activeforeground=TEXT, selectcolor=CARD2,
                            font=("Microsoft YaHei UI", 8), bd=0, highlightthickness=0)
        cb.grid(row=5, column=0, sticky="w", padx=8, pady=(0, 6))

    def update(self, d):
        self.data = d
        st = d["state"]
        err = d["err"]
        self.v_volt.set(f"{d['volt_mv'] / 1000:.2f} V")
        self.v_curr.set(f"{d['curr_ma'] / 1000:.3f} A")
        self.v_enc.set(f"{d['enc']:+d}")

        if err:
            self.lbl_err.configure(text=err_text(err), fg=ERR)
        else:
            self.lbl_err.configure(text="无", fg=DIM)

        if err:
            color = ERR
        elif st & ST_ZEROING:
            color = ACCENT
        elif st & (ST_FWD | ST_REV):
            color = OK
        elif st & ST_ESTOP:
            color = WARN
        else:
            color = DIM
        self.led.configure(fg=color)
        self.lbl_state.configure(text=state_text(st), fg=TEXT if color != DIM else DIM)

        if st & ST_ZEROED:
            self.lbl_zero.configure(text="零点已标定", fg=OK)
        else:
            self.lbl_zero.configure(text="零点未标定", fg=WARN)

    def set_online(self, online):
        if online is False:
            self.led.configure(fg=DIM)
            self.lbl_state.configure(text="离线", fg=DIM)

    def set_motion(self, direction):
        """direction: DIR_FWD / DIR_REV 高亮对应按钮；其它值(DIR_STOP/None)全部熄灭"""
        self.b_fwd.configure(bg=ACCENT if direction == DIR_FWD else BTN)
        self.b_rev.configure(bg=ACCENT if direction == DIR_REV else BTN)

    def set_enabled(self, en):
        state = "normal" if en else "disabled"
        for b in (self.b_fwd, self.b_rev, self.b_zero):
            b.configure(state=state)


# ==========================================================================
#  主程序
# ==========================================================================
class App:
    def __init__(self, root):
        self.root = root
        self.root.title("调角器串口助手  V1.0")
        self.root.geometry("1230x900")
        self.root.minsize(1060, 760)
        self.root.configure(bg=BG)

        self.ser = None
        self.rx_thread = None
        self.rx_queue = queue.Queue()
        self.parser = FrameParser()
        self.io_lock = threading.Lock()
        self.running = False

        self.stats = {"tx": 0, "rx": 0, "crc": 0}
        self.last_rx = 0.0
        self.jog_active = {}
        self.jog_holding = {}
        self.estop = False
        self.port_map = {}

        self.sim = tk.BooleanVar(value=False)
        self.paused = tk.BooleanVar(value=False)
        self.show_parse = tk.BooleanVar(value=True)
        self.hide_status = tk.BooleanVar(value=False)
        self.monitors = []

        self._style()
        self._ui()
        self.refresh_ports()

        self.root.bind("<ButtonRelease-1>", self._global_release)
        self.root.bind("<Control-e>", lambda e: self.toggle_estop())
        self.root.protocol("WM_DELETE_WINDOW", self.on_close)

        self._sim_tick = 0.0
        self._pump()

    # ---------------- 样式 ----------------
    def _style(self):
        st = ttk.Style()
        try:
            st.theme_use("clam")
        except Exception:
            pass
        st.configure(".", background=BG, foreground=TEXT, fieldbackground=PANEL,
                     troughcolor=PANEL, bordercolor=PANEL)
        st.configure("TCombobox", fieldbackground=PANEL, background=PANEL,
                     foreground=TEXT, arrowcolor=TEXT, padding=(4, 3))
        st.map("TCombobox", fieldbackground=[("readonly", PANEL)],
               foreground=[("readonly", TEXT)])
        st.configure("TSpinbox", fieldbackground=PANEL, background=PANEL, foreground=TEXT)
        self.root.option_add("*TCombobox*Listbox.background", PANEL)
        self.root.option_add("*TCombobox*Listbox.foreground", TEXT)
        self.root.option_add("*TCombobox*Listbox.selectBackground", ACCENT)
        self.root.option_add("*TCombobox*Listbox.selectForeground", "#ffffff")

    # ---------------- 界面 ----------------
    def _ui(self):
        # ===== 顶部连接栏 =====
        top = tk.Frame(self.root, bg=PANEL, height=46)
        top.pack(fill="x", padx=8, pady=(8, 4))
        tk.Label(top, text="串口", font=FONT, bg=PANEL, fg=TEXT).pack(side="left", padx=(10, 4))
        self.combo_port = ttk.Combobox(top, width=34, state="readonly", font=FONT)
        self.combo_port.pack(side="left", padx=2)
        mkbtn(top, "搜索串口", self.refresh_ports, bg=BTN, padx=8, pady=4).pack(side="left", padx=4)

        tk.Label(top, text="波特率", font=FONT, bg=PANEL, fg=TEXT).pack(side="left", padx=(12, 4))
        self.combo_baud = ttk.Combobox(top, width=10, state="readonly", font=FONT,
                                       values=[str(b) for b in BAUDS])
        self.combo_baud.set("115200")
        self.combo_baud.pack(side="left", padx=2)

        self.btn_open = mkbtn(top, "打开串口", self.toggle_port, bg=ACCENT, padx=14, pady=4, font=FONT_B)
        self.btn_open.pack(side="left", padx=10)
        self.led_conn = tk.Label(top, text="●", font=("Consolas", 16), bg=PANEL, fg=ERR)
        self.led_conn.pack(side="left")
        self.lbl_conn = tk.Label(top, text="未连接", font=FONT, bg=PANEL, fg=DIM, width=14, anchor="w")
        self.lbl_conn.pack(side="left", padx=(2, 6))

        tk.Label(top, text="上报周期", font=FONT, bg=PANEL, fg=TEXT).pack(side="left", padx=(10, 2))
        self.sp_period = tk.Spinbox(top, from_=0, to=10000, width=6, font=FONT,
                                    bg=PANEL, fg=TEXT, relief="flat",
                                    buttonbackground=BTN, insertbackground=TEXT)
        self.sp_period.delete(0, "end")
        self.sp_period.insert(0, "100")
        self.sp_period.pack(side="left", padx=2)
        mkbtn(top, "设置", self.do_set_period, padx=6, pady=3).pack(side="left", padx=(0, 8))

        tk.Label(top, text="点动速度%", font=FONT, bg=PANEL, fg=TEXT).pack(side="left", padx=(6, 2))
        self.sp_speed = tk.Spinbox(top, from_=0, to=100, width=5, font=FONT,
                                   bg=PANEL, fg=TEXT, relief="flat",
                                   buttonbackground=BTN, insertbackground=TEXT)
        self.sp_speed.delete(0, "end")
        self.sp_speed.insert(0, "50")
        self.sp_speed.pack(side="left", padx=2)

        mkbtn(top, "手动查询", self.do_query, padx=8, pady=4).pack(side="left", padx=10)
        tk.Checkbutton(top, text="模拟模式", variable=self.sim, bg=PANEL, fg=TEXT,
                       activebackground=PANEL, activeforeground=TEXT, selectcolor=CARD2,
                       font=("Microsoft YaHei UI", 9), bd=0, highlightthickness=0,
                       command=self._on_sim_toggle).pack(side="left", padx=4)

        # ===== 急停条 =====
        eb = tk.Frame(self.root, bg=PANEL)
        eb.pack(fill="x", padx=8, pady=4)
        self.btn_estop = mkbtn(eb, "⛔ 急  停  (Ctrl+E)", self.toggle_estop,
                               bg="#b62324", fg="#ffffff", font=("Microsoft YaHei UI", 14, "bold"),
                               padx=26, pady=8)
        self.btn_estop.pack(side="left", padx=10, pady=8)
        self.lbl_estop = tk.Label(eb, text="系统正常 — 六路均可点动操作",
                                  font=FONT_B, bg=PANEL, fg=OK)
        self.lbl_estop.pack(side="left", padx=12)

        # ===== 六路卡片 =====
        cf = tk.Frame(self.root, bg=BG)
        cf.pack(fill="x", padx=8, pady=4)
        for c in range(3):
            cf.columnconfigure(c, weight=1)
        self.cards = []
        for i in range(CH_NUM):
            c = ChannelCard(cf, i, self)
            c.frame.grid(row=i // 3, column=i % 3, sticky="nsew", padx=5, pady=5)
            self.cards.append(c)

        # ===== 原始数据监视 =====
        mf = tk.Frame(self.root, bg=PANEL)
        mf.pack(fill="both", expand=True, padx=8, pady=(4, 4))

        bar = tk.Frame(mf, bg=PANEL)
        bar.pack(fill="x", padx=6, pady=(6, 2))
        tk.Label(bar, text="原始数据监视", font=FONT_B, bg=PANEL, fg=TEXT).pack(side="left", padx=4)
        mkbtn(bar, "清空", self.mon_clear, padx=8, pady=2).pack(side="left", padx=4)
        mkbtn(bar, "保存日志", self.mon_save, padx=8, pady=2).pack(side="left", padx=4)
        mkbtn(bar, "弹出独立窗口", self.mon_popout, padx=8, pady=2).pack(side="left", padx=4)
        for txt, var in (("暂停刷新", self.paused), ("解析字段", self.show_parse), ("隐藏状态帧", self.hide_status)):
            tk.Checkbutton(bar, text=txt, variable=var, bg=PANEL, fg=TEXT,
                           activebackground=PANEL, activeforeground=TEXT, selectcolor=CARD2,
                           font=("Microsoft YaHei UI", 9), bd=0, highlightthickness=0).pack(side="left", padx=6)

        self.mon = self._mk_monitor(mf)
        self.mon.pack(fill="both", expand=True, padx=6, pady=(2, 6))
        self.monitors.append(self.mon)

        # ===== 状态栏 =====
        sb = tk.Frame(self.root, bg=PANEL)
        sb.pack(fill="x", padx=8, pady=(0, 8))
        self.v_stat = tk.StringVar(value="就绪")
        tk.Label(sb, textvariable=self.v_stat, font=FONT, bg=PANEL, fg=DIM, anchor="w").pack(
            side="left", fill="x", expand=True, padx=10, pady=5)
        tk.Label(sb, text="右上「模拟模式」可在无硬件时自检界面", font=("Microsoft YaHei UI", 9),
                 bg=PANEL, fg=DIM).pack(side="right", padx=10)

    def _mk_monitor(self, parent):
        f = tk.Frame(parent, bg=CARD2)
        txt = tk.Text(f, bg=CARD2, fg=TEXT, insertbackground=TEXT, font=MONO,
                      relief="flat", bd=0, wrap="none", height=10, undo=False)
        sb = tk.Scrollbar(f, command=txt.yview, bg=PANEL, troughcolor=PANEL,
                          activebackground=BTN_ACT)
        txt.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y")
        txt.pack(side="left", fill="both", expand=True, padx=(4, 0), pady=4)
        txt.tag_config("tx", foreground="#ffa657")
        txt.tag_config("rx", foreground=OK)
        txt.tag_config("err", foreground=ERR)
        txt.tag_config("dim", foreground=DIM)
        txt.tag_config("ack", foreground=ACCENT)
        txt.configure(state="disabled")
        return txt

    # ---------------- 串口 ----------------
    def refresh_ports(self):
        try:
            ports = list(serial.tools.list_ports.comports())
        except Exception as e:
            ports = []
        self.port_map = {}
        items = []
        for p in ports:
            desc = (p.description or "").strip()
            if p.manufacturer and p.manufacturer not in desc:
                desc = f"{desc} ({p.manufacturer})".strip()
            key = f"{p.device} - {desc}" if desc else p.device
            self.port_map[key] = p.device
            items.append(key)
        self.combo_port["values"] = items
        if items:
            cur = self.combo_port.get()
            self.combo_port.set(cur if cur in items else items[0])
        else:
            self.combo_port.set("")
        self.status(f"搜索到 {len(items)} 个串口")

    def connected(self):
        return self.ser is not None and self.ser.is_open

    def toggle_port(self):
        if self.connected():
            self.close_port()
        else:
            self.open_port()

    def open_port(self):
        key = self.combo_port.get().strip()
        if not key:
            messagebox.showwarning("提示", "没有可用串口，请插入 USB-TTL 后点击「搜索串口」")
            return
        dev = self.port_map.get(key, key.split()[0])
        try:
            baud = int(self.combo_baud.get())
        except Exception:
            baud = 115200
        try:
            self.ser = serial.Serial(port=dev, baudrate=baud, bytesize=8, parity="N",
                                     stopbits=1, timeout=0.2, write_timeout=1)
        except Exception as e:
            messagebox.showerror("打开失败", f"无法打开 {dev}\n{e}")
            self.ser = None
            return

        self.parser.reset()
        while not self.rx_queue.empty():
            try:
                self.rx_queue.get_nowait()
            except Exception:
                break
        self.running = True
        self.last_rx = 0.0
        self.rx_thread = threading.Thread(target=self._rx_loop, daemon=True)
        self.rx_thread.start()

        self.btn_open.configure(text="关闭串口", bg=WARN)
        self.led_conn.configure(fg=OK)
        self.lbl_conn.configure(text=f"已连接 {baud}", fg=OK)
        self.status(f"已打开 {dev} @ {baud}")
        # 打开后自动下发一次上报周期
        self.root.after(150, lambda: self.send(frame_set_period(int(self.sp_period.get()))))

    def close_port(self):
        self.running = False
        try:
            if self.ser:
                self.ser.close()
        except Exception:
            pass
        self.ser = None
        self.btn_open.configure(text="打开串口", bg=ACCENT)
        self.led_conn.configure(fg=ERR)
        self.lbl_conn.configure(text="未连接", fg=DIM)
        if self.estop:
            self.set_estop_ui(False)
        for c in self.cards:
            c.set_online(False)
            c.set_motion(DIR_STOP)
        self.jog_active.clear()
        self.jog_holding.clear()
        self.status("串口已关闭")

    def _rx_loop(self):
        while self.running:
            try:
                if not self.connected():
                    break
                b = self.ser.read(1)
                if not b:
                    continue
                n = self.ser.in_waiting
                if n:
                    b += self.ser.read(n)
                self.rx_queue.put(("DATA", b))
            except Exception as e:
                self.rx_queue.put(("ERR", str(e)))
                break

    # ---------------- 数据泵（主线程） ----------------
    def _pump(self):
        try:
            # 1) 取串口数据
            try:
                while True:
                    kind, payload = self.rx_queue.get_nowait()
                    if kind == "DATA":
                        frames = self.parser.feed(payload)
                        for cmd, p, raw, ok in frames:
                            self.on_frame(cmd, p, raw, ok)
                    else:
                        self.status(f"串口异常: {payload}")
                        self.root.after(0, self.close_port)
            except queue.Empty:
                pass

            # 2) 模拟模式（无硬件自检）
            if self.sim.get() and not self.connected():
                now = time.time()
                if now - self._sim_tick > 0.2:
                    self._sim_tick = now
                    self._simulate()

            # 3) 掉线检测
            if self.connected():
                if self.last_rx == 0:
                    pass
                elif time.time() - self.last_rx > 3.0:
                    self.lbl_conn.configure(text="已连接(无响应)", fg=WARN)
                    self.led_conn.configure(fg=WARN)
                else:
                    self.lbl_conn.configure(text=f"已连接 {self.combo_baud.get()}", fg=OK)
                    self.led_conn.configure(fg=OK)

            self._flush_stats()
        except Exception as e:
            self.status(f"内部错误: {e}")
        self.root.after(30, self._pump)

    def on_frame(self, cmd, payload, raw, ok):
        self.last_rx = time.time()
        if not ok:
            self.stats["crc"] += 1
            self.log_frame("RX", cmd, payload, raw, ok=False)
            return
        self.stats["rx"] += 1

        if cmd == RPT_STATUS:
            chs = parse_status(payload)
            for d in chs:
                if 0 <= d["ch"] < CH_NUM:
                    self.cards[d["ch"]].update(d)
            self.log_frame("RX", cmd, payload, raw, ok=True)
            return

        if cmd == RPT_ACK and len(payload) >= 3:
            src, ch, res = payload[0], payload[1], payload[2]
            txt = f"应答 {CMD_NAMES.get(src, hex(src))} CH{ch + 1 if ch != 0xFF else 'ALL'}: {RES_NAMES.get(res, res)}"
            self.log_frame("RX", cmd, payload, raw, ok=True, note=txt)
            if res != RES_OK:
                self.status("下位机返回: " + RES_NAMES.get(res, str(res)))
            return

        if cmd == RPT_LOG:
            self.log_frame("RX", cmd, payload, raw, ok=True,
                           note="LOG: " + payload.decode("gbk", errors="replace"))
            return

        self.log_frame("RX", cmd, payload, raw, ok=True)

    # ---------------- 发送 ----------------
    def send(self, frame, note=""):
        cmd = frame[2]
        payload = frame[4:-2]
        self.stats["tx"] += 1

        if self.sim.get() and not self.connected():
            self.log_frame("TX", cmd, payload, frame, ok=True, note=note)
            if cmd != CMD_QUERY:
                self.root.after(60, lambda c=cmd, p=payload:
                                self._sim_ack(c, p[0] if p else 0xFF))
            return True

        if not self.connected():
            self.status("未连接串口，指令未发送（可勾选「模拟模式」自检）")
            return False

        try:
            with self.io_lock:
                self.ser.write(frame)
            self.log_frame("TX", cmd, payload, frame, ok=True, note=note)
            return True
        except Exception as e:
            self.status(f"发送失败: {e}")
            return False

    # ---------------- 指令 ----------------
    def _speed(self):
        try:
            return max(0, min(100, int(self.sp_speed.get())))
        except Exception:
            return 50

    def jog_start(self, ch, direction):
        if self.estop:
            self.status("急停生效中，无法点动")
            return

        # 保持模式下，电机松手后仍在转；再次按下同方向按钮 = 停止
        if self.cards[ch].hold.get() and self.jog_holding.get(ch) \
                and self.jog_active.get(ch) == direction:
            self.jog_active.pop(ch, None)
            self.jog_holding.pop(ch, None)
            self.cards[ch].set_motion(DIR_STOP)
            self.send(frame_jog(ch, DIR_STOP, 0))
            return

        self.jog_holding.pop(ch, None)
        self.jog_active[ch] = direction
        self.cards[ch].set_motion(direction)
        self.send(frame_jog(ch, direction, self._speed()))

    def jog_stop(self, ch):
        d = self.jog_active.pop(ch, None)
        if d is None:
            return

        if self.cards[ch].hold.get():           # 松手保持：保留记录并继续高亮，不停止
            self.jog_active[ch] = d
            self.jog_holding[ch] = True
            self.cards[ch].set_motion(d)
            if not self.estop:
                self.status(f"通道{ch + 1} 保持运转中，再次点击同方向按钮可停止，或按急停")
            return

        self.jog_holding.pop(ch, None)
        self.cards[ch].set_motion(DIR_STOP)
        self.send(frame_jog(ch, DIR_STOP, 0))

    def _global_release(self, event):
        for ch in list(self.jog_active.keys()):
            self.jog_stop(ch)

    def do_zero(self, ch):
        if self.estop:
            self.status("急停生效中，无法标定")
            return
        self.send(frame_zero(ch), note="零点标定指令(只发一次)")

    def do_clr_err(self, ch):
        self.send(frame_clr_err(ch))

    def do_zero_enc(self, ch):
        self.send(frame_set_enc(ch, 0), note="编码器计数值清零")

    def do_query(self):
        self.send(frame_query())

    def do_set_period(self):
        try:
            ms = int(self.sp_period.get())
        except Exception:
            ms = 100
        self.send(frame_set_period(ms), note=f"自动上报周期 {ms} ms")

    def toggle_estop(self):
        if self.estop:
            ok = messagebox.askyesno("解除急停", "确认解除急停？解除后六路恢复可操作。")
            if not ok:
                return
            self.send(frame_estop(0), note="解除急停")
            self.set_estop_ui(False)
        else:
            self.send(frame_estop(1), note="触发急停")
            self.set_estop_ui(True)

    def set_estop_ui(self, on):
        self.estop = on
        if on:
            self.btn_estop.configure(text="解除急停", bg=WARN, fg="#000000")
            self.lbl_estop.configure(text="⛔ 急停已触发 —— 六路输出已禁止", fg=ERR)
            for c in self.cards:
                c.set_enabled(False)
                c.set_motion(DIR_STOP)
            self.jog_active.clear()
            self.jog_holding.clear()
        else:
            self.btn_estop.configure(text="⛔ 急  停  (Ctrl+E)", bg="#b62324", fg="#ffffff")
            self.lbl_estop.configure(text="系统正常 — 六路均可点动操作", fg=OK)
            for c in self.cards:
                c.set_enabled(True)

    # ---------------- 日志 ----------------
    def log_frame(self, direction, cmd, payload, raw, ok=True, note=""):
        if self.paused.get():
            return
        if cmd == RPT_STATUS and self.hide_status.get():
            return

        ts = datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
        name = CMD_NAMES.get(cmd, "未知")
        tag = "tx" if direction == "TX" else ("err" if not ok else ("dim" if cmd == RPT_STATUS else "rx"))

        line = f"[{ts}] {direction} {name}(0x{cmd:02X}) LEN={len(payload):3d} | {hexstr(raw)}"
        self._write(line + "\n", tag)

        if note:
            self._write(f"        └ {note}\n", "ack" if direction == "RX" else "dim")

        if self.show_parse.get() and ok:
            parsed = self._describe(cmd, payload)
            if parsed:
                self._write(f"        └ {parsed}\n", tag)

    def _describe(self, cmd, payload):
        try:
            if cmd == RPT_STATUS:
                chs = parse_status(payload)
                parts = []
                for d in chs:
                    parts.append(f"CH{d['ch'] + 1} {d['volt_mv'] / 1000:5.2f}V "
                                 f"{d['curr_ma'] / 1000:5.3f}A ENC={d['enc']:+7d} "
                                 f"[{state_text(d['state'])}]"
                                 + (f" 故障:{err_text(d['err'])}" if d["err"] else ""))
                return " | ".join(parts)
            if cmd == CMD_JOG and len(payload) >= 3:
                return f"CH{payload[0] + 1} {DIR_NAMES.get(payload[1], payload[1])} 速度{payload[2]}%"
            if cmd == CMD_ZERO and len(payload) >= 1:
                return f"CH{payload[0] + 1} 零点标定"
            if cmd == CMD_ESTOP and len(payload) >= 1:
                return "急停" if payload[0] else "解除急停"
            if cmd == CMD_SET_PERIOD and len(payload) >= 2:
                return f"上报周期 {payload[0] | (payload[1] << 8)} ms"
            if cmd == CMD_CLR_ERR and len(payload) >= 1:
                return f"清除故障 CH{payload[0] + 1}" if payload[0] != 0xFF else "清除全部故障"
            if cmd == CMD_SET_ENC and len(payload) >= 5:
                v = struct.unpack("<i", payload[1:5])[0]
                return f"CH{payload[0] + 1} 编码器置为 {v}"
            if cmd == RPT_ACK and len(payload) >= 3:
                return f"ACK src=0x{payload[0]:02X} ch={payload[1]} result={RES_NAMES.get(payload[2], payload[2])}"
            if cmd == RPT_LOG:
                return payload.decode("gbk", errors="replace")
        except Exception as e:
            return f"(解析失败 {e})"
        return ""

    def _write(self, text, tag):
        for w in list(self.monitors):
            try:
                if not w.winfo_exists():
                    self.monitors.remove(w)
                    continue
                w.configure(state="normal")
                w.insert("end", text, tag)
                lines = int(float(w.index("end-1c")))
                if lines > 2000:
                    w.delete("1.0", f"{lines - 1500}.0")
                w.see("end")
                w.configure(state="disabled")
            except Exception:
                pass

    def mon_clear(self):
        for w in self.monitors:
            try:
                w.configure(state="normal")
                w.delete("1.0", "end")
                w.configure(state="disabled")
            except Exception:
                pass

    def mon_save(self):
        path = filedialog.asksaveasfilename(defaultextension=".txt",
                                            filetypes=[("文本", "*.txt")],
                                            initialfile=f"调角器日志_{time.strftime('%Y%m%d_%H%M%S')}.txt")
        if not path:
            return
        try:
            data = self.mon.get("1.0", "end")
            with open(path, "w", encoding="utf-8") as f:
                f.write(data)
            self.status(f"日志已保存: {path}")
        except Exception as e:
            messagebox.showerror("保存失败", str(e))

    def mon_popout(self):
        win = tk.Toplevel(self.root)
        win.title("原始数据监视 —— 独立窗口")
        win.geometry("900x520")
        win.configure(bg=PANEL)
        txt = self._mk_monitor(win)
        txt.pack(fill="both", expand=True, padx=6, pady=6)
        self.monitors.append(txt)
        win.protocol("WM_DELETE_WINDOW", lambda: (self.monitors.remove(txt)
                                                  if txt in self.monitors else None, win.destroy()))

    # ---------------- 模拟模式 ----------------
    def _on_sim_toggle(self):
        if self.sim.get():
            self.status("模拟模式：上位机自行产生虚拟状态帧，用于无硬件自检")
            self.lbl_conn.configure(text="模拟模式", fg=ACCENT)

    def _simulate(self):
        payload = bytearray()
        for i, c in enumerate(self.cards):
            d = c.data
            d["volt_mv"] = 24000 + random.randint(-30, 30)
            step = self.jog_active.get(i)
            base = 120 if step else 0
            d["curr_ma"] = max(0, base + random.randint(-10, 10))
            if step == DIR_FWD:
                d["enc"] += 12
            elif step == DIR_REV:
                d["enc"] -= 12
            st = ST_ENABLE | ST_ZEROED
            if step == DIR_FWD:
                st |= ST_FWD
            elif step == DIR_REV:
                st |= ST_REV
            if self.estop:
                st |= ST_ESTOP
            d["state"] = st
            v = d["enc"] & 0xFFFFFFFF
            payload += bytes([i, st, d["err"] & 0xFF, (d["err"] >> 8) & 0xFF,
                              d["volt_mv"] & 0xFF, (d["volt_mv"] >> 8) & 0xFF,
                              d["curr_ma"] & 0xFF, (d["curr_ma"] >> 8) & 0xFF,
                              v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, (v >> 24) & 0xFF])
        frame = build_frame(RPT_STATUS, bytes(payload))
        for cmd, p, raw, ok in self.parser.feed(frame):
            self.on_frame(cmd, p, raw, ok)

    def _sim_ack(self, src, ch):
        frame = build_frame(RPT_ACK, bytes([src, ch, RES_OK]))
        for cmd, p, raw, ok in self.parser.feed(frame):
            self.on_frame(cmd, p, raw, ok)

    # ---------------- 杂项 ----------------
    def status(self, msg):
        self._msg = (msg, time.time())
        self.v_stat.set(msg)

    def _flush_stats(self):
        if getattr(self, "_msg", None) and time.time() - self._msg[1] < 4.0:
            return                                   # 保留提示信息 4 秒
        link = "模拟模式" if (self.sim.get() and not self.connected()) else \
               ("已连接" if self.connected() else "未连接")
        self.v_stat.set(f"TX帧 {self.stats['tx']}    RX帧 {self.stats['rx']}    "
                        f"CRC错误 {self.stats['crc']}    {link}")

    def on_close(self):
        try:
            if self.estop and self.connected():
                self.send(frame_estop(0))
        except Exception:
            pass
        self.running = False
        try:
            if self.ser:
                self.ser.close()
        except Exception:
            pass
        self.root.destroy()


def main():
    root = tk.Tk()
    App(root)
    root.mainloop()


if __name__ == "__main__":
    main()
