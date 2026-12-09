# -*- coding: utf-8 -*-
"""生成《电动轮椅 CAN 多帧通讯协议规范 V1.0》PDF 文档。"""

import os
from io import BytesIO

from reportlab.lib import colors
from reportlab.lib.enums import TA_CENTER
from reportlab.lib.pagesizes import A4
from reportlab.lib.styles import ParagraphStyle
from reportlab.lib.units import mm
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.pdfmetrics import registerFontFamily
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.platypus import (BaseDocTemplate, Frame, KeepTogether, PageBreak,
                                PageTemplate, Paragraph, Preformatted, Spacer,
                                Table, TableStyle)

# ----------------------------------------------------------------------------
# 字体
# ----------------------------------------------------------------------------
FONT_DIR = r"C:\Windows\Fonts"
pdfmetrics.registerFont(TTFont("SimSun", os.path.join(FONT_DIR, "simsun.ttc"), subfontIndex=0))
pdfmetrics.registerFont(TTFont("SimHei", os.path.join(FONT_DIR, "simhei.ttf")))
registerFontFamily("SimSun", normal="SimSun", bold="SimHei", italic="SimSun", boldItalic="SimHei")

C_BLUE = colors.HexColor("#1F4E79")
C_LIGHT = colors.HexColor("#F2F6FA")
C_GRID = colors.HexColor("#B7C4D2")
C_GREY = colors.HexColor("#7A7A7A")
C_CODE_BG = colors.HexColor("#F5F7F9")

# ----------------------------------------------------------------------------
# 样式
# ----------------------------------------------------------------------------
S = {}
S['CoverTitle'] = ParagraphStyle('CoverTitle', fontName='SimHei', fontSize=23, leading=30,
                                 textColor=colors.white, alignment=TA_CENTER)
S['CoverSub'] = ParagraphStyle('CoverSub', fontName='SimHei', fontSize=13, leading=20,
                               textColor=colors.HexColor("#D6E4F0"), alignment=TA_CENTER)
S['H1'] = ParagraphStyle('H1', fontName='SimHei', fontSize=14.5, leading=20,
                         textColor=C_BLUE, spaceBefore=14, spaceAfter=7, keepWithNext=1)
S['H2'] = ParagraphStyle('H2', fontName='SimHei', fontSize=11.5, leading=17,
                         textColor=colors.HexColor("#2E5F8A"), spaceBefore=10, spaceAfter=5,
                         keepWithNext=1)
S['H3'] = ParagraphStyle('H3', fontName='SimHei', fontSize=10.5, leading=15,
                         textColor=colors.HexColor("#333333"), spaceBefore=7, spaceAfter=3,
                         keepWithNext=1)
S['Body'] = ParagraphStyle('Body', fontName='SimSun', fontSize=10, leading=16.5,
                           spaceAfter=5, firstLineIndent=20)
S['Body0'] = ParagraphStyle('Body0', parent=S['Body'], firstLineIndent=0, spaceAfter=4)
S['Bullet'] = ParagraphStyle('Bullet', fontName='SimSun', fontSize=10, leading=16,
                             leftIndent=16, bulletIndent=4, spaceAfter=3)
S['Cell'] = ParagraphStyle('Cell', fontName='SimSun', fontSize=9, leading=13)
S['CellHead'] = ParagraphStyle('CellHead', fontName='SimHei', fontSize=9, leading=13,
                               textColor=colors.white)
S['CellMono'] = ParagraphStyle('CellMono', fontName='Courier', fontSize=8.6, leading=12.5)
S['CellMonoB'] = ParagraphStyle('CellMonoB', fontName='Courier-Bold', fontSize=8.6, leading=12.5)
S['Code'] = ParagraphStyle('Code', fontName='Courier', fontSize=8.4, leading=11.6)
S['Caption'] = ParagraphStyle('Caption', fontName='SimSun', fontSize=8.5, leading=12,
                              textColor=C_GREY, alignment=TA_CENTER, spaceBefore=3, spaceAfter=8)
S['Note'] = ParagraphStyle('Note', fontName='SimSun', fontSize=9.3, leading=14.5,
                           backColor=colors.HexColor("#FFF8E1"),
                           borderColor=colors.HexColor("#E8C46A"), borderWidth=0.6,
                           borderPadding=6, spaceBefore=4, spaceAfter=7)
S['Warn'] = ParagraphStyle('Warn', fontName='SimSun', fontSize=9.3, leading=14.5,
                           backColor=colors.HexColor("#FDECEA"),
                           borderColor=colors.HexColor("#D89A9A"), borderWidth=0.6,
                           borderPadding=6, spaceBefore=4, spaceAfter=7)
S['Toc0'] = ParagraphStyle('Toc0', fontName='SimHei', fontSize=10, leading=17)
S['Toc1'] = ParagraphStyle('Toc1', fontName='SimSun', fontSize=9.5, leading=15,
                           leftIndent=14)
S['TocTitle'] = ParagraphStyle('TocTitle', fontName='SimHei', fontSize=18, leading=26,
                               textColor=C_BLUE, spaceAfter=10)


# ----------------------------------------------------------------------------
# 辅助构件
# ----------------------------------------------------------------------------
def P(text, style='Body'):
    return Paragraph(text, S[style])


def H1(text):
    return Paragraph(text, S['H1'])


def H2(text):
    return Paragraph(text, S['H2'])


def H3(text):
    return Paragraph(text, S['H3'])


def bullets(items):
    return [Paragraph(t, S['Bullet'], bulletText='●') for t in items]


NON_ASCII = []          # 等宽字体（Courier）不支持中文，记录越界内容以便排查


def _check_ascii(text, where):
    for ln in text.split('\n'):
        bad = sorted({c for c in ln if ord(c) > 127})
        if bad:
            NON_ASCII.append("%s | %s | %s" % (where, ln.strip(), "".join(bad)))


def code_block(text):
    """代码块：每行一个表格单元，保证超长代码可跨页连续排版。"""
    _check_ascii(text, "code")
    lines = text.strip('\n').split('\n')
    rows = [[Preformatted(ln if ln.strip() else ' ', S['Code'])] for ln in lines]
    t = Table(rows, colWidths=[170 * mm])
    t.setStyle(TableStyle([
        ('BACKGROUND', (0, 0), (-1, -1), C_CODE_BG),
        ('BOX', (0, 0), (-1, -1), 0.5, colors.HexColor("#D0D7DE")),
        ('LINEBELOW', (0, 0), (-1, -2), 0, colors.white),
        ('LEFTPADDING', (0, 0), (-1, -1), 8),
        ('RIGHTPADDING', (0, 0), (-1, -1), 8),
        ('TOPPADDING', (0, 0), (-1, -1), 0),
        ('BOTTOMPADDING', (0, 0), (-1, -1), 0),
        ('TOPPADDING', (0, 0), (-1, 0), 6),
        ('BOTTOMPADDING', (0, -1), (-1, -1), 6),
    ]))
    return t


def table(data, widths, mono_cols=(), head=True, font_size=9.0, aligns=None):
    rows = []
    for r, row in enumerate(data):
        cells = []
        for c, val in enumerate(row):
            if r == 0 and head:
                st = S['CellHead']
            elif c in mono_cols:
                _check_ascii(str(val), "table")
                st = S['CellMono']
            else:
                st = S['Cell']
            cells.append(Paragraph(str(val), st))
        rows.append(cells)
    t = Table(rows, colWidths=widths, repeatRows=1 if head else 0)
    cmds = [
        ('GRID', (0, 0), (-1, -1), 0.5, C_GRID),
        ('VALIGN', (0, 0), (-1, -1), 'MIDDLE'),
        ('LEFTPADDING', (0, 0), (-1, -1), 5),
        ('RIGHTPADDING', (0, 0), (-1, -1), 5),
        ('TOPPADDING', (0, 0), (-1, -1), 4),
        ('BOTTOMPADDING', (0, 0), (-1, -1), 4),
    ]
    if head:
        cmds += [('BACKGROUND', (0, 0), (-1, 0), C_BLUE)]
        for i in range(1, len(rows)):
            if i % 2 == 0:
                cmds.append(('BACKGROUND', (0, i), (-1, i), C_LIGHT))
    t.setStyle(TableStyle(cmds))
    return t


# ----------------------------------------------------------------------------
# 文档模板（页眉页脚 + 目录条目采集）
# ----------------------------------------------------------------------------
class Doc(BaseDocTemplate):
    def __init__(self, stream, **kw):
        BaseDocTemplate.__init__(
            self, stream, pagesize=A4,
            leftMargin=20 * mm, rightMargin=20 * mm,
            topMargin=22 * mm, bottomMargin=18 * mm,
            title="电动轮椅 CAN 多帧通讯协议规范 V1.0",
            author="电动轮椅项目组",
            subject="上下位机 CAN 多帧通讯协议",
            **kw)
        frame = Frame(self.leftMargin, self.bottomMargin, self.width, self.height, id='normal')
        self.addPageTemplates([PageTemplate(id='all', frames=[frame], onPage=self._decorate)])
        self.total_pages = 1
        self.toc_entries = []

    def _decorate(self, canv, doc):
        canv.saveState()
        if doc.page > 1:
            canv.setFont("SimSun", 8)
            canv.setFillColor(C_GREY)
            canv.drawString(20 * mm, A4[1] - 14 * mm, "电动轮椅 CAN 多帧通讯协议规范 V1.0")
            canv.drawRightString(A4[0] - 20 * mm, A4[1] - 14 * mm, "上位机(PC) <-> 下位机(MCU)")
            canv.setStrokeColor(colors.HexColor("#C8D0DA"))
            canv.setLineWidth(0.5)
            canv.line(20 * mm, A4[1] - 16 * mm, A4[0] - 20 * mm, A4[1] - 16 * mm)
        canv.setFont("SimSun", 8)
        canv.setFillColor(C_GREY)
        canv.drawCentredString(A4[0] / 2.0, 11 * mm,
                               "第 %d 页 / 共 %d 页" % (doc.page, self.total_pages))
        canv.drawString(20 * mm, 11 * mm, "内部公开")
        canv.drawRightString(A4[0] - 20 * mm, 11 * mm, "CAN-PROT-001")
        canv.restoreState()

    def afterFlowable(self, flowable):
        if isinstance(flowable, Paragraph):
            sn = flowable.style.name
            if sn == 'H1':
                self.toc_entries.append((0, flowable.getPlainText(), self.page))
            elif sn == 'H2':
                self.toc_entries.append((1, flowable.getPlainText(), self.page))


# ----------------------------------------------------------------------------
# 正文内容
# ----------------------------------------------------------------------------
def make_story(toc_entries, total_pages):
    st = []

    # ---------------- 封面 ----------------
    cover = Table([[Paragraph("电动轮椅控制系统", S['CoverTitle'])],
                   [Paragraph("CAN 总线多帧通讯协议规范", S['CoverSub'])],
                   [Paragraph("Multi-Frame Communication Protocol over CAN 2.0B", S['CoverSub'])]],
                  colWidths=[170 * mm])
    cover.setStyle(TableStyle([
        ('BACKGROUND', (0, 0), (-1, -1), C_BLUE),
        ('TOPPADDING', (0, 0), (-1, -1), 16),
        ('BOTTOMPADDING', (0, 0), (-1, -1), 16),
        ('LEFTPADDING', (0, 0), (-1, -1), 10),
        ('RIGHTPADDING', (0, 0), (-1, -1), 10),
    ]))
    st.append(Spacer(1, 42 * mm))
    st.append(cover)
    st.append(Spacer(1, 16 * mm))

    info = [
        ["项目名称", "电动轮椅控制系统（上位机 / 下位机）"],
        ["文档名称", "CAN 总线多帧通讯协议规范"],
        ["文档编号", "CAN-PROT-001"],
        ["版本号", "V1.0"],
        ["文档状态", "正式发布（受控）"],
        ["编制日期", "2026-10-28"],
        ["适用范围", "上位机 PC 监控软件、下位机 MCU 固件、CAN 总线联调与验收"],
        ["密级", "内部公开"],
    ]
    st.append(table(info, [40 * mm, 130 * mm], head=False))
    st.append(Spacer(1, 10 * mm))
    st.append(P("<b>摘要：</b>本规范规定了电动轮椅控制系统中，上位机与下位机在 CAN 2.0B "
                "总线上传输超过 7 字节数据时的<b>分片（发送）</b>与<b>重组（接收）</b>规则，"
                "包括 8 字节数据场中 1 字节控制头（Header）的位域定义、包序号（SEQ_NUM）"
                "与结束标志（END_FLAG）的用法、会话管理与超时处理、完整性判定方法，"
                "并给出可直接用于联调比对的分帧实例。", 'Body0'))
    st.append(PageBreak())

    # ---------------- 目录 ----------------
    st.append(Paragraph("目  录", S['TocTitle']))
    if toc_entries:
        rows = []
        for level, text, page in toc_entries:
            style = S['Toc0'] if level == 0 else S['Toc1']
            rows.append([Paragraph(text, style), Paragraph(str(page), S['Cell'])])
        t = Table(rows, colWidths=[152 * mm, 18 * mm])
        t.setStyle(TableStyle([
            ('VALIGN', (0, 0), (-1, -1), 'MIDDLE'),
            ('ALIGN', (1, 0), (1, -1), 'RIGHT'),
            ('LINEBELOW', (0, 0), (-1, -2), 0.25, colors.HexColor("#DDE4EC")),
            ('TOPPADDING', (0, 0), (-1, -1), 3),
            ('BOTTOMPADDING', (0, 0), (-1, -1), 3),
        ]))
        st.append(t)
    else:
        st.append(Paragraph("（自动生成）", S['Body0']))
    st.append(PageBreak())

    # ================= 1 概述 =================
    st.append(H1("1  概述"))
    st.append(H2("1.1  编写目的"))
    st.append(P("本文档用于统一电动轮椅项目中上位机（PC 端监控/调试软件）与下位机（MCU 控制器）"
                "之间基于 CAN 总线的<b>长报文（&gt;7 字节）传输规则</b>，明确每一个 CAN 数据字节的含义、"
                "分片与重组算法、边界条件与异常处理方式，作为双方软件设计、编码、联调和验收的唯一依据。"
                "任何与本规范不一致的实现，均视为不符合接口要求。"))

    st.append(H2("1.2  适用范围"))
    st.extend(bullets([
        "适用于<b>单次应用层报文长度大于 7 字节</b>、必须由多个 CAN 帧承载的全部通信场景；",
        "适用于下位机发送接口 <font face='Courier'>can_send_long_msg()</font> 与接收回调 "
        "<font face='Courier'>HAL_CAN_RxFifo0MsgPendingCallback()</font>；",
        "适用于上位机 CAN 收发模块的组包与解包实现；",
        "本协议<b>仅约定 CAN 数据场（Data Field，8 字节）的用法</b>，不涉及位定时、采样点、"
        "验收过滤器、波特率等 CAN 控制器配置，也不涉及应用层命令字与业务数据结构的定义。",
    ]))

    st.append(H2("1.3  术语与缩略语"))
    st.append(table([
        ["术语 / 缩略语", "全称", "含义"],
        ["CAN", "Controller Area Network", "控制器局域网，本系统采用 CAN 2.0B，单帧数据场最大 8 字节"],
        ["DLC", "Data Length Code", "CAN 帧数据长度码，本协议中恒为 8"],
        ["Header", "Packet Header", "控制头，CAN 数据场第 0 字节，含 END_FLAG 与 SEQ_NUM"],
        ["Payload", "Payload Data", "有效载荷，CAN 数据场第 1~7 字节，共 7 字节"],
        ["SEQ_NUM", "Sequence Number", "包序号，6 bit，取值 0~63，标识本帧在报文中的位置"],
        ["END_FLAG", "End Flag", "结束标志，1 bit，置 1 表示本帧为报文的最后一个分片"],
        ["分片", "Fragmentation", "发送端把一条长报文拆分为多个 CAN 帧的过程"],
        ["重组", "Reassembly", "接收端把多个 CAN 帧还原为一条长报文的过程"],
        ["会话", "Session", "一次重组过程，从收到 SEQ_NUM=0 起，到报文收全或超时为止"],
        ["received_map", "Received Bitmap", "64 位位图，bit n = 1 表示 SEQ_NUM=n 的帧已收妥"],
    ], [32 * mm, 42 * mm, 96 * mm]))

    st.append(H2("1.4  参考文档"))
    st.append(table([
        ["编号", "文档名称", "说明"],
        ["REF-1", "ISO 11898-1 / CAN 2.0B 规范", "CAN 数据链路层与物理层基础规范"],
        ["REF-2", "STM32 HAL CAN 驱动手册", "HAL_CAN_Transmit / RxFifo0 回调接口说明"],
        ["REF-3", "电动轮椅上位机软件需求说明书", "上位机 CAN 收发与界面显示需求"],
        ["REF-4", "电动轮椅下位机固件设计说明", "下位机 CAN 驱动与应用层命令定义"],
    ], [22 * mm, 68 * mm, 80 * mm]))
    st.append(PageBreak())

    # ================= 2 协议总体设计 =================
    st.append(H1("2  协议总体设计"))
    st.append(H2("2.1  设计目标"))
    st.append(table([
        ["序号", "设计目标", "实现手段", "收益"],
        ["1", "兼容标准 CAN 帧", "每帧严格使用 8 字节数据场，DLC 恒为 8", "可直接运行于任何 CAN 2.0B 网络，无需扩展帧长"],
        ["2", "重组确定性", "控制头携带 6 bit 包序号 + 1 bit 结束标志", "接收端可明确判断数据边界、顺序与是否收全"],
        ["3", "轻量级开销", "协议头仅 1 字节", "有效数据占比 7/8 = 87.5%，头部开销仅 12.5%"],
        ["4", "实现简单", "接收端按 offset = SEQ_NUM × 7 直接定位写入", "无需链表与排序，乱序到达亦可正确重组"],
    ], [14 * mm, 32 * mm, 66 * mm, 58 * mm]))

    st.append(H2("2.2  协议层次与封装位置"))
    st.append(P("本协议位于应用层与 CAN 数据链路层之间，属于<b>传输适配层</b>，"
                "只负责“把一条长报文拆成若干 8 字节帧”和“把若干 8 字节帧还原成一条长报文”，"
                "不解释业务数据含义。"))
    st.append(code_block("""
  +-------------------------------------------+
  |  Application Message  (1 ~ 448 bytes)     |   <-- app layer : cmd + data + checksum
  +-------------------------------------------+
                 |  can_send_long_msg()  : split into fragments
                 v
  +-------------------------------------------+
  |  Fragment / CAN Frame   (8 bytes)         |   <-- this spec : 1 Header + 7 Payload
  +-------------------------------------------+
                 |  CAN 2.0B Controller
                 v
  +-------------------------------------------+
  |  CAN Bus / PHY                            |
  +-------------------------------------------+
"""))
    st.append(Paragraph("图 2-1  协议层次与封装位置", S['Caption']))

    st.append(H2("2.3  关键参数一览表"))
    st.append(P("下表为本协议的<b>全部硬性参数</b>，实现时必须严格遵守。", 'Body0'))
    st.append(table([
        ["参数名称", "符号 / 宏", "取值", "说明"],
        ["CAN 数据场长度", "-", "8 字节", "CAN 2.0B 上限，DLC 恒为 8"],
        ["控制头长度", "-", "1 字节", "数据场 Byte 0"],
        ["单帧有效载荷", "PKT_PAYLOAD_SIZE", "7 字节", "数据场 Byte 1 ~ Byte 7"],
        ["序号位宽 / 范围", "PKT_SEQ_MASK", "6 bit / 0 ~ 63", "Header 的 bit[5:0]"],
        ["单报文最大帧数", "PKT_MAX_FRAMES", "64 帧", "受 6 bit 序号限制"],
        ["单报文最大长度", "PKT_MAX_MSG_SIZE", "448 字节", "64 × 7，超出必须拒绝发送"],
        ["结束标志掩码", "PKT_END_FLAG", "0x40", "Header bit 6"],
        ["保留位掩码", "-", "0x80", "Header bit 7，恒为 0"],
        ["协议头开销占比", "-", "12.5%", "1 / 8"],
        ["有效数据占比", "-", "87.5%", "7 / 8"],
        ["重组缓冲区", "rx_buf[]", "448 字节", "按 offset = SEQ_NUM × 7 写入"],
        ["接收超时", "PKT_RX_TIMEOUT_MS", "200 ms", "自最近一帧起算，超时丢弃会话"],
        ["字节序", "-", "原样传输", "本协议不做大小端转换，字节序由应用层定义"],
    ], [34 * mm, 40 * mm, 28 * mm, 68 * mm], mono_cols=(1,)))
    st.append(PageBreak())

    # ================= 3 帧格式 =================
    st.append(H1("3  帧格式定义"))
    st.append(H2("3.1  单帧结构（8 字节）"))
    st.append(P("每一个 CAN 帧的数据场固定为 8 字节：第 0 字节为控制头 Header，"
                "第 1~7 字节为有效载荷 Payload。"))
    st.append(code_block("""
  CAN Data Field : 8 Bytes (DLC = 8)

   Byte Index :   0        1      2      3      4      5      6      7
               +--------+------+------+------+------+------+------+------+
               | Header |  P1  |  P2  |  P3  |  P4  |  P5  |  P6  |  P7  |
               +--------+------+------+------+------+------+------+------+
                   |                                  |
                   |  1 Byte                          +-- Payload : up to 7 bytes
                   +-- R(1) + E(1) + SEQ_NUM(6)          pad with 0x00 if < 7 bytes
"""))
    st.append(Paragraph("图 3-1  单帧结构：第 0 字节为控制头，第 1~7 字节为有效载荷；"
                        "有效数据不足 7 字节时，剩余字节填充 0x00。", S['Caption']))
    st.append(table([
        ["字节索引", "字段名", "位域定义", "说明"],
        ["0", "Header", "bit7=R, bit6=E, bit[5:0]=SEQ_NUM", "控制头，含包序号与结束标志"],
        ["1 ~ 7", "Payload", "—", "有效数据，每帧最多 7 字节，不足补 0x00"],
    ], [20 * mm, 26 * mm, 74 * mm, 50 * mm], mono_cols=(0, 1)))

    st.append(H2("3.2  控制头（Header）位域定义"))
    st.append(table([
        ["位", "名称", "取值", "含义"],
        ["bit 7", "R (Reserved)", "0", "保留未使用，发送端必须置 0，接收端必须忽略该位"],
        ["bit 6", "E (END_FLAG)", "0 / 1", "1 = 本帧是报文的最后一个分片；0 = 后续还有分片"],
        ["bit 5 ~ 0", "SEQ_NUM", "0 ~ 63", "包序号，从 0 开始递增；决定本帧载荷在缓冲区中的偏移"],
    ], [20 * mm, 30 * mm, 22 * mm, 98 * mm], mono_cols=(0, 1, 2)))

    st.append(H2("3.3  位域示意图"))
    st.append(code_block(r"""
  Bit position :   7       6       5       4       3       2       1       0
                +-------+-------+-------+-------+-------+-------+-------+-------+
                |   R   |   E   |              SEQ_NUM [5:0]                    |
                +-------+-------+-------+-------+-------+-------+-------+-------+
                    |       |                           |
                    |       |                           +-- SEQ_NUM : 0 ~ 63
                    |       +-- E (END_FLAG) : 1 = last fragment , 0 = more to come
                    +-- R (Reserved) : always 0

  Header = (R << 7) | (E << 6) | SEQ_NUM  ==>  Header = (E ? 0x40 : 0x00) | SEQ_NUM
"""))
    st.append(Paragraph("图 3-2  Header 位域示意：bit 7 为保留位（恒 0），bit 6 为结束标志，"
                        "bit[5:0] 为包序号；Header 十六进制值 = 0x40 × END_FLAG + SEQ_NUM。",
                        S['Caption']))

    st.append(H2("3.4  常量（宏）定义"))
    st.append(P("下位机与上位机应使用完全一致的宏定义，建议直接复制以下代码。", 'Body0'))
    st.append(code_block("""
/* ---------- CAN multi-frame protocol constants ---------- */
#define PKT_PAYLOAD_SIZE     7u          /* payload bytes per CAN frame       */
#define PKT_SEQ_MASK         0x3Fu       /* SEQ_NUM field mask   : bit[5:0]   */
#define PKT_END_FLAG         0x40u       /* END_FLAG field mask  : bit 6      */
#define PKT_RESERVED         0x80u       /* reserved bit         : bit 7      */
#define PKT_MAX_FRAMES       64u         /* max fragments per message         */
#define PKT_MAX_MSG_SIZE     (PKT_MAX_FRAMES * PKT_PAYLOAD_SIZE)   /* 448     */
#define PKT_RX_TIMEOUT_MS    200u        /* reassembly session timeout        */

/* build / parse the 1-byte header */
#define PKT_HDR(seq, end)    ((uint8_t)(((end) ? PKT_END_FLAG : 0u) | ((seq) & PKT_SEQ_MASK)))
#define PKT_SEQ(hdr)         ((uint8_t)((hdr) & PKT_SEQ_MASK))
#define PKT_IS_END(hdr)      (((hdr) & PKT_END_FLAG) != 0u)

/* payload offset inside the reassembly buffer */
#define PKT_OFFSET(seq)      ((uint16_t)((seq) * PKT_PAYLOAD_SIZE))
"""))

    st.append(H2("3.5  Header 取值速查表"))
    st.append(P("联调时可直接对照下表判断一个帧的序号与结束标志（Header = 0x40×E + SEQ_NUM）。", 'Body0'))
    st.append(table([
        ["SEQ_NUM（十进制）", "SEQ_NUM（二进制）", "END_FLAG=0（非末帧）", "END_FLAG=1（末帧）", "末帧二进制"],
        ["0", "000000", "0x00", "0x40", "0100 0000"],
        ["1", "000001", "0x01", "0x41", "0100 0001"],
        ["2", "000010", "0x02", "0x42", "0100 0010"],
        ["3", "000011", "0x03", "0x43", "0100 0011"],
        ["4", "000100", "0x04", "0x44", "0100 0100"],
        ["5", "000101", "0x05", "0x45", "0100 0101"],
        ["6", "000110", "0x06", "0x46", "0100 0110"],
        ["7", "000111", "0x07", "0x47", "0100 0111"],
        ["8", "001000", "0x08", "0x48", "0100 1000"],
        ["...", "...", "...", "...", "..."],
        ["63", "111111", "0x3F", "0x7F", "0111 1111"],
    ], [30 * mm, 32 * mm, 36 * mm, 36 * mm, 36 * mm], mono_cols=(0, 1, 2, 3, 4)))
    st.append(PageBreak())

    # ================= 4 发送端 =================
    st.append(H1("4  发送端规则：分片与组包"))
    st.append(H2("4.1  分片算法"))
    st.append(table([
        ["步骤", "操作", "计算公式 / 说明"],
        ["1", "合法性检查", "len = 0 或 len &gt; 448：返回错误，不发送任何帧"],
        ["2", "计算总帧数", "total = (len + 6) / 7，即 ceil(len / 7)"],
        ["3", "逐帧填充", "第 i 帧：SEQ_NUM = i；n = min(len − 7×i, 7)"],
        ["4", "计算 Header", "Header = PKT_HDR(i, i == total − 1)"],
        ["5", "拷贝载荷并补零", "data[7×i … 7×i+n−1] 拷入 Byte 1~n+1，其余字节填 0x00"],
        ["6", "发送", "DLC 固定为 8；同一报文的帧应连续发送，不得插入其它报文的帧"],
    ], [14 * mm, 34 * mm, 122 * mm]))

    st.append(H2("4.2  强制性规则（Must）"))
    st.extend(bullets([
        "<b>[M1]</b> 一个 CAN 帧的数据场必须恒为 8 字节（DLC = 8），"
        "即使最后一帧有效数据不足 7 字节，也<b>不得缩短 DLC</b>，剩余字节必须填充 0x00；",
        "<b>[M2]</b> SEQ_NUM 从 0 开始，每发送一帧加 1，单调递增；",
        "<b>[M3]</b> 只有报文的<b>最后一个</b>分片允许将 END_FLAG 置 1，其余分片必须为 0；"
        "单帧报文（len ≤ 7）也必须置 END_FLAG = 1，否则接收端永远不会判定收全；",
        "<b>[M4]</b> SEQ_NUM 上限为 63；单条报文长度不得超过 448 字节（64 帧）；",
        "<b>[M5]</b> 同一报文的所有分片必须<b>连续发送完毕</b>后，才允许发送下一条报文，"
        "不得与其它报文的分片交错；",
        "<b>[M6]</b> 保留位 R（bit 7）必须置 0。",
    ]))
    st.append(P("<b>说明：</b>本协议不携带“报文总长度”字段，接收端依靠 END_FLAG 判断边界；"
                "报文中有效数据的确切长度由应用层自行解析（例如应用层首字节携带长度或命令字），"
                "最后一帧尾部的 0x00 填充字节不计入有效数据。", 'Note'))

    st.append(H2("4.3  发送流程（伪代码）"))
    st.append(code_block("""
int can_send_long_msg(uint32_t can_id, const uint8_t *data, uint16_t len)
{
    uint8_t  frame[8];
    uint16_t i, total, offset;
    uint8_t  seq, n;

    if (len == 0 || len > PKT_MAX_MSG_SIZE)      /* [M1][M4] 1 .. 448 bytes   */
        return -1;

    total = (len + PKT_PAYLOAD_SIZE - 1) / PKT_PAYLOAD_SIZE;

    for (i = 0; i < total; i++) {
        seq    = (uint8_t)(i & PKT_SEQ_MASK);              /* [M2] 0,1,2,... */
        offset = (uint16_t)(i * PKT_PAYLOAD_SIZE);
        n      = (uint8_t)((len - offset) > PKT_PAYLOAD_SIZE
                            ? PKT_PAYLOAD_SIZE : (len - offset));

        frame[0] = PKT_HDR(seq, (i == total - 1));          /* [M3]           */
        memset(&frame[1], 0x00, PKT_PAYLOAD_SIZE);          /* pad with 0x00 */
        memcpy(&frame[1], &data[offset], n);

        if (can_send(can_id, frame, 8) != HAL_OK)           /* [M1] DLC = 8  */
            return -2;
    }
    return 0;
}
"""))
    st.append(PageBreak())

    # ================= 5 接收端 =================
    st.append(H1("5  接收端规则：重组与校验"))
    st.append(H2("5.1  重组上下文数据结构"))
    st.append(code_block("""
typedef struct {
    uint8_t  active;                    /* 1 = a session is running           */
    uint8_t  buf[PKT_MAX_MSG_SIZE];     /* reassembly buffer : 448 bytes      */
    uint64_t received_map;              /* bit n = 1 : SEQ_NUM n received     */
    uint8_t  end_seen;                  /* 1 = the END_FLAG frame arrived     */
    uint8_t  end_seq;                   /* SEQ_NUM of the END_FLAG frame      */
    uint8_t  max_seq;                   /* highest SEQ_NUM received so far    */
    uint32_t last_tick;                 /* timestamp of the latest frame (ms) */
} can_rx_session_t;
"""))

    st.append(H2("5.2  会话管理"))
    st.append(table([
        ["事件", "判定条件", "处理动作"],
        ["新建会话", "收到 SEQ_NUM = 0 且当前无会话", "清空 buf，received_map = 0，end_seen = 0，"
                                                      "max_seq = 0，active = 1，记录 last_tick"],
        ["重置会话", "收到 SEQ_NUM = 0 且已有会话在进行", "立即复位重组上下文后按新报文处理，"
                                                        "避免上一条报文的残留数据污染新报文"],
        ["刷新超时", "收到任意属于当前会话的帧", "last_tick = 当前系统时间（ms）"],
        ["超时丢弃", "active = 1 且（当前时间 − last_tick）&gt; 200 ms", "复位重组上下文，"
                                                                    "丢弃已收数据；此后收到的非 0 序号帧一律丢弃，"
                                                                    "直到下一个 SEQ_NUM = 0"],
        ["孤儿帧", "会话未建立（active = 0）却收到 SEQ_NUM ≠ 0", "直接丢弃，不做任何处理"],
    ], [22 * mm, 62 * mm, 86 * mm]))

    st.append(H2("5.3  数据写入与位图标记"))
    st.extend(bullets([
        "写入位置：<font face='Courier'>offset = SEQ_NUM × 7</font>，"
        "即 <font face='Courier'>memcpy(&amp;buf[offset], &amp;frame[1], 7)</font>，"
        "因此<b>帧到达顺序不影响重组结果</b>，天然支持乱序；",
        "位图标记：<font face='Courier'>received_map |= (1ULL &lt;&lt; SEQ_NUM)</font>；",
        "更新 <font face='Courier'>max_seq = MAX(max_seq, SEQ_NUM)</font>；",
        "若 <font face='Courier'>PKT_IS_END(header)</font> 为真，则置 "
        "<font face='Courier'>end_seen = 1; end_seq = SEQ_NUM</font>；",
        "重复收到同一 SEQ_NUM 的帧时，覆盖写入相同位置，结果不变（幂等），不判定为错误；",
        "SEQ_NUM ≥ 64 属于非法帧（6 bit 序号无法表示），必须丢弃。",
    ]))

    st.append(H2("5.4  完整性判定"))
    st.append(P("以下两个条件<b>同时满足</b>时，判定一条报文接收完成：", 'Body0'))
    st.extend(bullets([
        "<b>条件 A：</b><font face='Courier'>end_seen == 1</font>，即已收到带 END_FLAG 的分片；",
        "<b>条件 B：</b>对区间 [0, end_seq] 内的<b>每一个</b> SEQ_NUM，<font face='Courier'>received_map</font> "
        "对应位均为 1，即 <font face='Courier'>(received_map &amp; need) == need</font>，"
        "其中 <font face='Courier'>need = (1 &lt;&lt; (end_seq+1)) − 1</font>。",
    ]))
    st.append(P("判定完成后：由应用层解析出有效长度 app_len（建议应用层报文中自带长度或命令字字段），"
                "取 buf[0 … app_len−1] 交付上层，随后复位重组上下文，准备接收下一条报文。", 'Body0'))

    st.append(H2("5.5  接收流程（伪代码）"))
    st.append(code_block("""
void HAL_CAN_RxFifo0MsgPendingCallback(CAN_HandleTypeDef *hcan)
{
    CAN_RxHeaderTypeDef rx;
    uint8_t  frame[8], hdr, seq;

    HAL_CAN_GetRxMessage(hcan, CAN_RX_FIFO0, &rx, frame);
    if (rx.DLC != 8) return;                       /* must be 8 bytes         */

    hdr = frame[0];
    seq = PKT_SEQ(hdr);                            /* bit[5:0] : 0 .. 63      */
    if (seq >= PKT_MAX_FRAMES) return;             /* invalid sequence        */

    if (seq == 0) {                                /* start / restart session */
        session_reset();
        session.active = 1;
    } else if (!session.active) {
        return;                                    /* orphan frame : drop     */
    }

    session.last_tick = HAL_GetTick();             /* refresh 200 ms timeout  */

    memcpy(&session.buf[PKT_OFFSET(seq)], &frame[1], PKT_PAYLOAD_SIZE);
    session.received_map |= (1ULL << seq);
    if (seq > session.max_seq) session.max_seq = seq;

    if (PKT_IS_END(hdr)) {
        session.end_seq  = seq;
        session.end_seen = 1;
    }

    if (session.end_seen && map_complete(0, session.end_seq)) {
        uint16_t app_len = app_parse_length(session.buf);   /* app layer     */
        on_long_msg(session.buf, app_len);
        session_reset();
    }
}

static int map_complete(uint8_t from, uint8_t to)
{
    uint64_t need = 0; uint8_t s;
    for (s = from; s <= to; s++) need |= (1ULL << s);
    return (session.received_map & need) == need;
}

void can_rx_tick_1ms(void)                         /* called every 1 ms       */
{
    if (session.active &&
        (HAL_GetTick() - session.last_tick > PKT_RX_TIMEOUT_MS))
        session_reset();                           /* 200 ms idle : drop      */
}
"""))

    st.append(H2("5.6  异常处理策略"))
    st.append(table([
        ["异常现象", "判定方式", "处理策略", "上报"],
        ["中间分片丢失", "收到 END_FLAG 帧但位图不连续", "等待补齐；200 ms 后超时丢弃整条报文", "可记 1 次丢包计数"],
        ["末帧丢失", "始终未收到 END_FLAG 帧", "200 ms 超时丢弃整条报文", "可记 1 次超时计数"],
        ["首帧丢失", "会话未建立时收到 SEQ_NUM ≠ 0", "丢弃该帧（孤儿帧）", "可记 1 次孤儿帧计数"],
        ["分片乱序", "SEQ_NUM 非递增到达", "正常处理，按 offset 写入即可", "无需上报"],
        ["分片重复", "同一 SEQ_NUM 重复到达", "覆盖写入，幂等处理", "无需上报"],
        ["序号越界", "SEQ_NUM ≥ 64", "丢弃该帧", "建议上报 1 次协议错误"],
        ["报文超长", "重组所需长度 &gt; 448 字节", "丢弃并复位会话", "上报协议错误"],
        ["会话超时", "200 ms 内未收到新帧", "复位重组上下文", "上报 1 次接收超时"],
        ["DLC ≠ 8", "rx.DLC != 8", "丢弃该帧", "上报协议错误"],
    ], [26 * mm, 52 * mm, 62 * mm, 30 * mm]))
    st.append(PageBreak())

    # ================= 6 实例 =================
    st.append(H1("6  传输实例"))
    st.append(P("本章给出 4 个可直接用于联调比对的实例。所有数值均为十六进制（HEX）。"
                "CAN 标识符（ID）由项目另行约定，不在本协议定义范围内，表中以 ID 表示。", 'Body0'))

    st.append(H2("6.1  实例一：19 字节数据（3 帧，最典型场景）"))
    st.append(P("待发送数据（19 字节，十进制序号 0x00 ~ 0x12）：", 'Body0'))
    st.append(code_block("""
  data[19] = 00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F 10 11 12

  total = ceil(19 / 7) = 3 frames
  frame 0 : bytes  0 ..  6  (7 bytes)
  frame 1 : bytes  7 .. 13  (7 bytes)
  frame 2 : bytes 14 .. 18  (5 bytes + 2 bytes padding 0x00)
"""))
    st.append(table([
        ["帧序", "Header", "SEQ_NUM", "END_FLAG", "CAN 数据场（8 字节，HEX）", "有效字节", "说明"],
        ["1", "0x00", "0", "0", "<font face='Courier'>00 00 01 02 03 04 05 06</font>", "7",
         "首帧，建立重组会话"],
        ["2", "0x01", "1", "0", "<font face='Courier'>01 07 08 09 0A 0B 0C 0D</font>", "7",
         "中间帧，非结束"],
        ["3", "0x42", "2", "1", "<font face='Courier'>42 0E 0F 10 11 12 00 00</font>", "5",
         "末帧，END_FLAG=1，末 2 字节填充"],
    ], [12 * mm, 18 * mm, 18 * mm, 18 * mm, 58 * mm, 18 * mm, 28 * mm], mono_cols=(1, 2, 3, 4, 5)))
    st.append(Paragraph("表 6-1  19 字节报文的分帧结果", S['Caption']))

    st.append(H3("末帧（帧序 3）二进制展开"))
    st.append(code_block(r"""
  Header = 0x42

     bit :   7     6     5     4     3     2     1     0
            +-----+-----+-----+-----+-----+-----+-----+-----+
            |  0  |  1  |  0     0     0     0     1     0   |
            +-----+-----+-----+-----+-----+-----+-----+-----+
               |     |     \___________________________/
               |     |                    |
               |     |                    +-- SEQ_NUM = 000010b = 2
               |     +-- E (END_FLAG) = 1 : this is the last fragment
               +-- R (Reserved) = 0

  Payload = 0E 0F 10 11 12 00 00
             \____________/  \____/
                    |            +-- padding : 2 bytes of 0x00 (ignored)
                    +-- valid data : 5 bytes (0x0E .. 0x12)
"""))
    st.append(P("<b>重组结果：</b>接收端按 offset = SEQ_NUM × 7 写入："
                "帧 0 → buf[0…6]，帧 1 → buf[7…13]，帧 2 → buf[14…20]（后 2 字节为填充）。"
                "收到 END_FLAG 且位图 bit0~bit2 全为 1（0b111）时判定完成，"
                "由应用层取前 19 字节，得到 00 01 … 12，与发送端完全一致。", 'Body0'))

    st.append(H2("6.2  实例二：5 字节数据（单帧即可承载）"))
    st.append(code_block("""
  data[5] = A1 A2 A3 A4 A5

  total = ceil(5 / 7) = 1 frame

  frame 0 : Header = 0x40   (END_FLAG = 1, SEQ_NUM = 0)
            Data   = 40 A1 A2 A3 A4 A5 00 00
"""))
    st.append(P("<b>要点：</b>即使只有一帧，也<b>必须</b>将 END_FLAG 置 1，"
                "否则接收端因未收到结束标志而永远不判定报文收全，最终触发 200 ms 超时。", 'Note'))

    st.append(H2("6.3  实例三：448 字节满负载（64 帧，边界场景）"))
    st.append(table([
        ["项目", "取值", "说明"],
        ["数据长度", "448 字节", "协议支持的上限 = 64 × 7"],
        ["总帧数", "64 帧", "SEQ_NUM = 0 ~ 63，恰好用满 6 bit 序号"],
        ["首帧 Header", "0x00", "SEQ=0，END_FLAG=0"],
        ["末帧 Header", "0x7F", "SEQ=63，END_FLAG=1（0111 1111b）"],
        ["填充字节", "0 字节", "448 = 64 × 7，无填充"],
    ], [26 * mm, 30 * mm, 114 * mm]))
    st.append(P("<b>警告：</b>数据长度超过 448 字节时，发送接口必须返回错误并拒绝发送，"
                "否则序号将发生回绕（0~63 循环），导致接收端把不同位置的数据写入同一偏移，"
                "重组结果必然错误。", 'Warn'))

    st.append(H2("6.4  实例四：乱序到达与重复帧"))
    st.append(table([
        ["到达顺序", "收到帧", "received_map（bit 低位在右）", "处理"],
        ["1", "SEQ=0, END=0", "0b0000_0001", "新建会话，写入 buf[0…6]"],
        ["2", "SEQ=2, END=1", "0b0000_0101", "写入 buf[14…20]，end_seen=1, end_seq=2"],
        ["3", "SEQ=1, END=0", "0b0000_0111", "写入 buf[7…13]，位图连续 → 判定收全"],
        ["4", "SEQ=1, END=0 (dup)", "0b0000_0111", "覆盖写入相同位置，结果不变（幂等）"],
    ], [18 * mm, 34 * mm, 58 * mm, 60 * mm], mono_cols=(1, 2)))
    st.append(P("<b>结论：</b>由于写入位置由 SEQ_NUM 唯一决定，本协议<b>天然支持乱序到达</b>；"
                "重复帧不会破坏数据，但会浪费总线带宽，通常由 ACK/重传机制屏蔽。", 'Body0'))
    st.append(PageBreak())

    # ================= 7 时序 =================
    st.append(H1("7  时序与性能要求"))
    st.append(table([
        ["指标", "要求", "说明"],
        ["单报文帧数", "1 ~ 64 帧", "由数据长度决定：ceil(len / 7)"],
        ["帧间间隔（发送）", "建议 ≤ 20 ms", "同一报文相邻两帧的时间间隔，越短越不易触发超时"],
        ["帧间超时（接收）", "200 ms", "自最近一帧到达起算，超时即丢弃整个会话"],
        ["最坏重组时延", "(N − 1) × 帧间隔", "必须显著小于 200 ms，否则必然超时（64 帧时尤其注意）"],
        ["总线占用（448 B）", "64 帧", "满负载一次传输占用 64 个 CAN 帧"],
        ["并发会话数", "1 个（单向）", "同一时刻同一方向只允许一条报文在传；"
                                       "双向通信建议为上行/下行分配两个不同 CAN ID"],
    ], [34 * mm, 34 * mm, 102 * mm]))
    st.append(P("<b>设计约束：</b>本协议在接收端仅维护<b>单一重组会话</b>，不区分报文来源与通道。"
                "因此：同一方向的报文必须串行发送（前一报文收全或超时后，再发下一条）；"
                "若存在多个逻辑通道，应使用不同 CAN ID 分别建立会话，或在应用层报文中增加通道标识字段。", 'Note'))

    # ================= 8 限制 =================
    st.append(H1("8  协议限制与设计取舍"))
    st.append(H2("8.1  优点"))
    st.append(table([
        ["优点", "说明"],
        ["低开销", "协议头仅 1 字节，占 12.5%；有效数据占比 87.5%，总线利用率高"],
        ["简单可靠", "序号机制天然解决乱序与重复问题，接收端实现仅需数十行代码"],
        ["资源占用小", "重组缓冲区 448 字节 + 64 位位图，适合 MCU 片上资源"],
        ["扩展性好", "支持最大 64 × 7 = 448 字节，满足本项目全部长报文需求"],
        ["确定性强", "END_FLAG + 位图使“是否收全”成为可判定的确定性问题"],
    ], [26 * mm, 144 * mm]))

    st.append(H2("8.2  局限与规避措施"))
    st.append(table([
        ["局限", "潜在影响", "规避措施（建议）"],
        ["无重传机制", "中间分片丢失后，整条报文被丢弃",
         "由应用层实现“请求—应答”：接收方超时未收全则上报错，发送方整条报文重发"],
        ["无跨帧 CRC", "无法检测重组后数据的整体正确性",
         "CAN 物理层自带 15 位 CRC 保证单帧正确；应用层报文应增加长度字段 + 校验和（CRC16 / 异或和）"],
        ["序号回绕风险", "超过 64 帧时序号冲突，写入位置覆盖",
         "发送端硬性限制 len ≤ 448 字节；超出时应拆分为多条应用层报文分次传输"],
        ["不含总长度字段", "接收端无法从协议层得知有效字节数",
         "应用层报文首部自带长度或命令字；本协议保证字节流顺序正确，长度语义交由应用层"],
        ["单一会话，无地址标识", "多通道/多节点同时发送会互相破坏",
         "不同通道/方向使用不同 CAN ID，或在应用层报文中增加源地址字段"],
        ["依赖 200 ms 超时", "总线负载高、帧间隔过大时会误判超时",
         "发送端保证同一报文连续发送；必要时按帧数上限适当放宽超时门限"],
    ], [30 * mm, 56 * mm, 84 * mm]))
    st.append(PageBreak())

    # ================= 9 版本记录 =================
    st.append(H1("9  版本记录"))
    st.append(table([
        ["版本", "日期", "修订人", "修订说明"],
        ["V1.0", "2026-10-28", "项目组", "首次发布：定义 8 字节帧结构、Header 位域、"
                                        "分片/重组规则、200 ms 超时与实例"],
    ], [20 * mm, 30 * mm, 30 * mm, 90 * mm]))

    # ================= 附录 A =================
    st.append(H1("附录 A  发送端参考实现（C 语言）"))
    st.append(P("以下代码可直接用于下位机固件，亦可等价移植到上位机（Python / C#）。", 'Body0'))
    st.append(code_block("""
/* ------------------------------------------------------------------
 * can_send_long_msg : split a long message into CAN frames and send
 *  can_id : CAN identifier agreed by the project
 *  data   : pointer to the application message
 *  len    : message length in bytes (1 .. 448)
 *  return :  0 = OK , -1 = length error , -2 = bus error
 * ------------------------------------------------------------------ */
int can_send_long_msg(uint32_t can_id, const uint8_t *data, uint16_t len)
{
    uint8_t  frame[8];
    uint16_t i, total, offset;
    uint8_t  seq, n;

    if (data == NULL || len == 0 || len > PKT_MAX_MSG_SIZE)
        return -1;

    total = (len + PKT_PAYLOAD_SIZE - 1) / PKT_PAYLOAD_SIZE;

    for (i = 0; i < total; i++) {
        seq    = (uint8_t)(i & PKT_SEQ_MASK);
        offset = (uint16_t)(i * PKT_PAYLOAD_SIZE);
        n      = (uint8_t)((len - offset) > PKT_PAYLOAD_SIZE
                            ? PKT_PAYLOAD_SIZE : (len - offset));

        frame[0] = PKT_HDR(seq, (i == total - 1));
        memset(&frame[1], 0x00, PKT_PAYLOAD_SIZE);
        memcpy(&frame[1], &data[offset], n);

        if (can_send(can_id, frame, 8) != HAL_OK)
            return -2;
    }
    return 0;
}
"""))

    # ================= 附录 B =================
    st.append(H1("附录 B  接收端参考实现（C 语言）"))
    st.append(code_block("""
static can_rx_session_t session;

static void session_reset(void)
{
    memset(&session, 0, sizeof(session));
    session.last_tick = HAL_GetTick();
}

static int map_complete(uint8_t from, uint8_t to)
{
    uint64_t need = 0;
    uint8_t  s;

    for (s = from; s <= to; s++)
        need |= (1ULL << s);

    return (session.received_map & need) == need;
}

void HAL_CAN_RxFifo0MsgPendingCallback(CAN_HandleTypeDef *hcan)
{
    CAN_RxHeaderTypeDef rx;
    uint8_t  frame[8], hdr, seq;

    if (HAL_CAN_GetRxMessage(hcan, CAN_RX_FIFO0, &rx, frame) != HAL_OK)
        return;
    if (rx.DLC != 8)
        return;

    hdr = frame[0];
    seq = PKT_SEQ(hdr);
    if (seq >= PKT_MAX_FRAMES)          /* invalid : 6-bit seq only 0..63 */
        return;

    if (seq == 0) {
        session_reset();                /* new message : start session    */
        session.active = 1;
    } else if (!session.active) {
        return;                         /* orphan fragment : drop         */
    }

    session.last_tick = HAL_GetTick();  /* refresh the 200 ms timeout     */

    memcpy(&session.buf[PKT_OFFSET(seq)], &frame[1], PKT_PAYLOAD_SIZE);
    session.received_map |= (1ULL << seq);
    if (seq > session.max_seq)
        session.max_seq = seq;

    if (PKT_IS_END(hdr)) {
        session.end_seq  = seq;
        session.end_seen = 1;
    }

    if (session.end_seen && map_complete(0, session.end_seq)) {
        uint16_t app_len = app_parse_length(session.buf);   /* app layer  */
        on_long_msg(session.buf, app_len);
        session_reset();
    }
}

/* call this every 1 ms from the main loop or a timer ISR */
void can_rx_tick_1ms(void)
{
    if (session.active &&
        (HAL_GetTick() - session.last_tick > PKT_RX_TIMEOUT_MS)) {
        session_reset();                /* 200 ms idle : drop the session */
    }
}
"""))

    # ================= 附录 C =================
    st.append(H1("附录 C  联调自查清单"))
    st.extend(bullets([
        "发送端：DLC 是否恒为 8？最后一帧不足 7 字节时是否补 0x00？",
        "发送端：SEQ_NUM 是否从 0 开始递增？是否只有最后一帧 END_FLAG = 1？",
        "发送端：单帧报文（len ≤ 7）是否也置了 END_FLAG = 1（Header = 0x40）？",
        "发送端：报文长度是否 ≤ 448 字节？超长是否正确返回错误而不发送？",
        "接收端：收到 SEQ_NUM = 0 时是否复位重组缓冲区与位图？",
        "接收端：是否实现了 200 ms 超时并复位会话？超时计时是否在每帧到达时刷新？",
        "接收端：是否丢弃会话外的孤儿帧（会话未建立时的 SEQ ≠ 0 帧）？",
        "接收端：完整性判定是否同时检查了 END_FLAG 与位图连续性？",
        "接收端：乱序与重复帧场景下重组结果是否正确？",
        "双方：Header 的取值是否与 3.5 速查表一致？保留位是否恒为 0？",
        "应用层：是否自带长度或命令字字段，用于裁剪最后一帧的填充字节？",
        "应用层：是否增加了校验和，用于弥补本协议无跨帧 CRC 的不足？",
        "总线：同一报文是否连续发送，未被其它报文打断？帧间隔是否远小于 200 ms？",
    ]))

    return st


# ----------------------------------------------------------------------------
def main():
    out_path = os.environ.get("CAN_PDF_OUT") or os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "电动轮椅CAN多帧通讯协议规范V1.0.pdf")
    entries = []
    total_pages = 1
    buf = None
    for _ in range(3):
        buf = BytesIO()
        doc = Doc(buf)
        doc.total_pages = total_pages
        doc.build(make_story(entries, total_pages))
        entries = list(doc.toc_entries)
        total_pages = doc.page
    data = buf.getvalue()
    try:
        with open(out_path, "wb") as f:
            f.write(data)
    except PermissionError:
        alt = out_path.replace(".pdf", "_new.pdf")
        with open(alt, "wb") as f:
            f.write(data)
        print("LOCKED -> wrote to", alt)
        out_path = alt
    print("OK", out_path, total_pages)
    if NON_ASCII:
        print("!! NON-ASCII in monospace content: %d" % len(NON_ASCII))
        for x in NON_ASCII[:40]:
            print("   ", x)


if __name__ == "__main__":
    main()
