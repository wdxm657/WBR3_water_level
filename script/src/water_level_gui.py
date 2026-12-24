"""双串口调试：直接显示固件数据，命令面板复用 DP 串口工具。"""

import json
import re
import sys
from pathlib import Path

from PyQt6.QtCore import QIODevice, Qt
from PyQt6.QtGui import QColor, QFont, QPainter, QPen
from PyQt6.QtSerialPort import QSerialPort, QSerialPortInfo
from PyQt6.QtWidgets import (
    QApplication, QComboBox, QDialog, QFormLayout, QFrame, QGroupBox, QHBoxLayout, QLabel,
    QHeaderView, QPlainTextEdit, QPushButton, QSplitter, QSpinBox, QTableWidget,
    QTableWidgetItem, QVBoxLayout, QWidget, QSizePolicy,
)

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from dp_uart import DpUartWindow

# 只提取固件已生成的字段，不在上位机换算电容、水位或剩余毫升。
FIELD = re.compile(r"\b(C2|C3|C4|Temp|Level|DP10|Empty|Full)=([^|]+?)(?=\s*\||$)")


class SampleChart(QWidget):
    """MC1081 连续采样曲线，避免重复采样日志淹没其他日志。"""

    def __init__(self, kind="cap", parent=None):
        super().__init__(parent)
        self.kind = kind
        self.setMinimumHeight(220)
        self.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Expanding)
        self.samples = []
        # 固件当前约每 200 ms 输出一帧，默认 1200 帧可保留约 4 分钟趋势。
        self.max_samples = 1200
        # False 显示原始电容；True 显示以 C4 底部为基准的偏移图。
        self.aligned = False
        self.colors = {
            "C2": QColor("#2f80ed"), "C3": QColor("#27ae60"),
            "C4": QColor("#f2994a"), "Level": QColor("#9b51e0"),
            "DP10": QColor("#eb5757"),
        }

    def clear(self):
        self.samples.clear()
        self.update()

    def set_aligned(self, aligned):
        """切换原始电容图和 C4 底部基准偏移图。"""
        self.aligned = bool(aligned)
        self.update()

    def set_history_limit(self, limit):
        """更新图表保留帧数，并立即丢弃超出窗口的最旧数据。"""
        self.max_samples = max(100, int(limit))
        if len(self.samples) > self.max_samples:
            del self.samples[:len(self.samples) - self.max_samples]
        self.update()

    def append(self, values):
        self.samples.append(values)
        if len(self.samples) > self.max_samples:
            del self.samples[:len(self.samples) - self.max_samples]
        self.update()

    @staticmethod
    def _number(value):
        # C2/C3/C4 字段带有“pF(raw=...)”后缀，只取前面的数值。
        if value is None:
            return None
        match = re.match(r"\s*([-+]?\d+(?:\.\d+)?)", str(value))
        return float(match.group(1)) if match else None

    def _cap_offset(self, key):
        if not self.aligned or key not in ("C2", "C3", "C4") or not self.samples:
            return 0.0
        # 优先使用固件输出的空杯标定值；尚未收到时退回第一帧。
        baseline_text = self.samples[0].get("Empty")
        if baseline_text:
            try:
                baseline = [float(value.strip()) for value in baseline_text.split(",")]
                if len(baseline) == 3:
                    return baseline[2] - baseline[int(key[1]) - 2]
            except ValueError:
                pass
        first = [self._number(self.samples[0].get(f"C{channel}")) for channel in (2, 3, 4)]
        if all(value is not None for value in first):
            return first[2] - first[int(key[1]) - 2]
        return 0.0

    def _sample_value(self, sample, key):
        value = self._number(sample.get(key))
        return value + self._cap_offset(key) if value is not None and key in ("C2", "C3", "C4") else value

    def _bounds(self, keys, fixed=None):
        if fixed:
            return fixed
        values = [self._sample_value(s, key) for s in self.samples for key in keys]
        values = [value for value in values if value is not None]
        if not values:
            return 0.0, 1.0
        low, high = min(values), max(values)
        pad = max(abs(low) * 0.05, 1.0) if low == high else (high - low) * 0.12
        return low - pad, high + pad

    def _draw_plot(self, painter, rect, keys, title, fixed=None):
        painter.save()
        painter.setPen(QPen(QColor("#6b7280"), 1))
        painter.drawRect(rect)
        low, high = self._bounds(keys, fixed)
        painter.setPen(QColor("#e5e7eb"))
        painter.drawText(rect.left() + 8, rect.top() + 16,
                         f"{title}  {low:.2f} ~ {high:.2f}")
        for fraction in (0.0, 0.5, 1.0):
            y = rect.bottom() - fraction * rect.height()
            painter.setPen(QPen(QColor("#374151"), 1, Qt.PenStyle.DashLine))
            painter.drawLine(rect.left(), int(y), rect.right(), int(y))
            painter.setPen(QColor("#9ca3af"))
            painter.drawText(rect.left() + 2, int(y) - 2,
                             f"{low + fraction * (high - low):.1f}")
        # 横轴显式标出当前窗口内的帧数，便于判断趋势覆盖范围。
        painter.setPen(QColor("#9ca3af"))
        count = len(self.samples)
        for fraction in (0.0, 0.25, 0.5, 0.75, 1.0):
            x = rect.left() + fraction * rect.width()
            painter.setPen(QPen(QColor("#2b3440"), 1, Qt.PenStyle.DotLine))
            painter.drawLine(int(x), rect.top(), int(x), rect.bottom())
            painter.setPen(QColor("#9ca3af"))
            painter.drawText(int(x) - 18, rect.bottom() + 15,
                             str(round((count - 1) * fraction)))
        painter.setPen(QColor("#9ca3af"))
        painter.drawText(rect.center().x() - 18, rect.bottom() + 29, "帧")
        if len(self.samples) < 2 or high <= low:
            painter.restore()
            return
        for key in keys:
            points = []
            for index, sample in enumerate(self.samples):
                value = self._sample_value(sample, key)
                if value is None:
                    continue
                x = rect.left() + index * rect.width() / (len(self.samples) - 1)
                y = rect.bottom() - (value - low) / (high - low) * rect.height()
                points.append((x, y))
            if len(points) < 2:
                continue
            painter.setPen(QPen(self.colors[key], 2))
            for first, second in zip(points, points[1:]):
                painter.drawLine(int(first[0]), int(first[1]), int(second[0]), int(second[1]))
        painter.restore()

    def paintEvent(self, event):
        del event
        painter = QPainter(self)
        # 深色曲线区，长时间观察时更护眼。
        painter.fillRect(self.rect(), QColor("#1e1e1e"))
        margin = 34
        plot_rect = self.rect().adjusted(margin, margin, -margin, -margin)
        if self.kind == "level":
            self._draw_plot(painter, plot_rect, ("Level", "DP10"), "水位 (%)", (0.0, 100.0))
            legend = ("Level", "DP10")
        else:
            cap_title = "电容 (pF) · C4 底部基准偏移" if self.aligned else "电容 (pF) · 原始值"
            self._draw_plot(painter, plot_rect, ("C2", "C3", "C4"), cap_title)
            legend = ("C2", "C3", "C4")
        x, y = max(margin, self.width() - 220), 14
        for key in legend:
            painter.setPen(QPen(self.colors[key], 3))
            painter.drawLine(x, y - 4, x + 16, y - 4)
            painter.setPen(QColor("#e5e7eb"))
            painter.drawText(x + 20, y, key)
            x += 68


class DraggableValueCard(QFrame):
    """浮动监控窗中的单个 KV 卡片，可在画布中任意拖动。"""

    def __init__(self, name, parent=None):
        super().__init__(parent)
        self.setObjectName("draggableValueCard")
        self.setFixedSize(250, 105)
        self.setStyleSheet("""
            QFrame#draggableValueCard { background:#30343b; border:1px solid #555d68;
                border-radius:8px; }
            QLabel#cardName { color:#aeb8c5; font-size:13px; border:0; }
            QLabel#cardValue { color:#f3f4f6; font-size:20px; font-weight:600; border:0; }
        """)
        layout = QVBoxLayout(self)
        layout.setContentsMargins(14, 10, 14, 10)
        layout.setSpacing(6)
        self.name_label = QLabel(name)
        self.name_label.setObjectName("cardName")
        self.name_label.setWordWrap(True)
        self.name_label.setAttribute(Qt.WidgetAttribute.WA_TransparentForMouseEvents, True)
        self.value_label = QLabel("--")
        self.value_label.setObjectName("cardValue")
        self.value_label.setWordWrap(True)
        # 让鼠标事件落到卡片本身，卡片任意位置都可直接拖动。
        self.value_label.setAttribute(Qt.WidgetAttribute.WA_TransparentForMouseEvents, True)
        layout.addWidget(self.name_label)
        layout.addWidget(self.value_label, 1)
        self._drag_offset = None
        self.position_changed = None

    def set_value(self, text, color=None):
        self.value_label.setText(str(text))
        self.value_label.setStyleSheet("color:{}; border:0;".format(color or "#f3f4f6"))

    def mousePressEvent(self, event):
        if event.button() == Qt.MouseButton.LeftButton:
            self._drag_offset = event.position().toPoint()
            event.accept()
            return
        super().mousePressEvent(event)

    def mouseMoveEvent(self, event):
        if self._drag_offset is not None and event.buttons() & Qt.MouseButton.LeftButton:
            parent = self.parentWidget()
            target = parent.mapFromGlobal(event.globalPosition().toPoint() - self._drag_offset)
            x = max(0, min(target.x(), parent.width() - self.width()))
            y = max(0, min(target.y(), parent.height() - self.height()))
            self.move(x, y)
            event.accept()
            return
        super().mouseMoveEvent(event)

    def mouseReleaseEvent(self, event):
        was_dragging = self._drag_offset is not None
        self._drag_offset = None
        if was_dragging and self.position_changed is not None:
            self.position_changed()
        super().mouseReleaseEvent(event)


class FloatingValueMonitor(QDialog):
    """只显示 KV 数据的弹窗；卡片位置保存到本地 JSON 并在下次启动恢复。"""

    DEFAULT_POSITIONS = {
        # C2/C3/C4 实测值、空杯值、满杯值按列对齐，方便直接横向比较。
        "C2": (18, 18), "C3": (286, 18), "C4": (554, 18),
        "EMPTY_C2": (18, 140), "EMPTY_C3": (286, 140), "EMPTY_C4": (554, 140),
        "FULL_C2": (18, 262), "FULL_C3": (286, 262), "FULL_C4": (554, 262),
        "Level": (18, 384), "DP10": (286, 384), "Temp": (554, 384),
        "HALL": (822, 384), "RADAR": (18, 506), "MOTOR": (286, 506),
        "UV": (554, 506), "LED": (822, 506),
    }

    def __init__(self, rows, parent=None):
        super().__init__(parent)
        self.setWindowTitle("水位 KV 浮动监控")
        self.resize(1200, 760)
        self.setMinimumSize(850, 480)
        self.layout_file = Path(__file__).with_name("water_level_gui_layout.json")
        self.saved_positions = self._load_positions()
        layout = QVBoxLayout(self)
        hint = QLabel("拖动任意数据卡片即可调整位置；电容实测值与空杯/满杯标定按 C2、C3、C4 对齐。")
        hint.setStyleSheet("color:#aeb8c5; padding:4px 8px;")
        layout.addWidget(hint)
        self.canvas = QWidget(self)
        self.canvas.setStyleSheet("background:#202329;")
        layout.addWidget(self.canvas, 1)
        self.value_items = {}
        card_w, card_h, gap_x, gap_y = 250, 105, 18, 18
        for index, (_category, name, key) in enumerate(rows):
            card = DraggableValueCard(name, self.canvas)
            default_x, default_y = self.DEFAULT_POSITIONS.get(
                key, (18 + (index % 4) * (card_w + gap_x),
                      18 + (index // 4) * (card_h + gap_y)))
            saved = self.saved_positions.get(key)
            card.move(int(saved[0]), int(saved[1])) if isinstance(saved, list) and len(saved) == 2 else card.move(default_x, default_y)
            card.position_changed = self.save_positions
            card.show()
            self.value_items[key] = card

    def _load_positions(self):
        """读取本地卡片坐标；配置文件缺失/损坏时使用默认布局。"""
        try:
            with self.layout_file.open("r", encoding="utf-8") as f:
                data = json.load(f)
            if not isinstance(data, dict):
                return {}
            positions = {}
            for key, value in data.items():
                if isinstance(value, list) and len(value) == 2:
                    try:
                        x, y = int(value[0]), int(value[1])
                    except (TypeError, ValueError, OverflowError):
                        continue
                    if x >= 0 and y >= 0:
                        positions[str(key)] = [x, y]
            return positions
        except (OSError, ValueError, TypeError):
            return {}

    def save_positions(self):
        """拖动结束后立即保存所有卡片位置，便于下次启动恢复。"""
        positions = {key: [card.x(), card.y()] for key, card in self.value_items.items()}
        try:
            with self.layout_file.open("w", encoding="utf-8") as f:
                json.dump(positions, f, ensure_ascii=False, indent=2)
        except OSError as exc:
            print("KV 卡片位置保存失败: {}".format(exc))

    def set_value(self, key, text, color=None):
        # 实时电容和温度卡片只显示单位值，避免 raw 字段过长挤出卡片。
        if key in ("C2", "C3", "C4"):
            text = str(text).split(" pF", 1)[0] + " pF"
        elif key == "Temp":
            text = str(text).split(" C(raw=", 1)[0] + " C"
        if key in ("Empty", "Full"):
            # 固件日志按 C2,C3,C4 顺序输出三项标定值，拆成三张独立卡片。
            values = [value.strip() for value in str(text).split(",")]
            prefix = key.upper()
            for channel, value in zip(("C2", "C3", "C4"), values):
                card = self.value_items.get("{}_{}".format(prefix, channel))
                if card is not None:
                    card.set_value("{} pF".format(value), color)
            return
        card = self.value_items.get(key)
        if card is not None:
            card.set_value(text, color)

    def closeEvent(self, event):
        self.save_positions()
        super().closeEvent(event)


class WaterLevelWindow(QWidget):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("饮水机双串口调试")
        self.resize(1250, 680)
        self.serial = QSerialPort(self)
        self.serial.readyRead.connect(self.read_log)
        self.serial.errorOccurred.connect(self.on_serial_error)
        self.pending = bytearray()

        self.port = QComboBox()
        self.port.setEditable(True)
        self.baud = QComboBox()
        self.baud.addItems(["115200", "921600", "460800", "57600", "38400", "19200", "9600"])
        self.connect_button = QPushButton("打开日志串口")
        self.connect_button.clicked.connect(self.toggle_port)
        refresh = QPushButton("刷新端口")
        refresh.clicked.connect(self.refresh_ports)
        clear = QPushButton("清空日志")
        self.align_button = QPushButton("切换到 C4 底部对齐图")
        self.align_button.setCheckable(True)
        self.align_button.toggled.connect(self.toggle_cap_view)
        self.monitor_button = QPushButton("打开 KV 浮动面板")
        self.monitor_button.clicked.connect(self.show_floating_monitor)
        row = QHBoxLayout()
        for widget in (self.port, self.baud, refresh, self.connect_button, clear, self.align_button, self.monitor_button):
            row.addWidget(widget)
        self.raw_log = QPlainTextEdit(readOnly=True, maximumBlockCount=1000)
        self.raw_log.setLineWrapMode(QPlainTextEdit.LineWrapMode.NoWrap)
        self.raw_log.setFont(QFont("Consolas", 10))
        self.raw_log.setStyleSheet("QPlainTextEdit { background:#151515; color:#d1d5db; border:1px solid #374151; }")
        self.raw_limit = QSpinBox()
        self.raw_limit.setRange(100, 10000)
        self.raw_limit.setValue(1000)
        self.raw_limit.setSuffix(" 行")
        self.raw_limit.valueChanged.connect(self.raw_log.setMaximumBlockCount)
        self.chart_limit = QSpinBox()
        self.chart_limit.setRange(100, 10000)
        self.chart_limit.setValue(1200)
        self.chart_limit.setSingleStep(200)
        self.chart_limit.setSuffix(" 帧")
        self.chart_limit.setToolTip("两个图表保留的最近采样帧数；默认 1200 帧，约 4 分钟")
        self.chart_limit.valueChanged.connect(self.set_chart_history_limit)
        row.addWidget(QLabel("日志上限"))
        row.addWidget(self.raw_limit)
        row.addWidget(QLabel("图表帧数"))
        row.addWidget(self.chart_limit)
        clear.clicked.connect(self.clear_display)

        self.cap_chart = SampleChart("cap")
        self.level_chart = SampleChart("level")
        log_panel = QGroupBox("调试数据图表")
        log_panel.setMinimumWidth(760)
        log_layout = QVBoxLayout(log_panel)
        log_layout.setContentsMargins(8, 12, 8, 8)
        log_layout.setSpacing(8)
        log_layout.addWidget(self.cap_chart, 1)
        log_layout.addWidget(self.level_chart, 1)
        # 浮动窗中的实时监控项目；主窗口不再重复显示这些 KV。
        table_rows = [
            ("传感器", "固件水位 (%)", "Level"), ("传感器", "DP10 平均值 (%)", "DP10"),
            ("传感器", "C2 顶部", "C2"), ("传感器", "C3 中部", "C3"),
            ("传感器", "C4 底部", "C4"), ("传感器", "温度", "Temp"),
            ("空杯", "空杯标定 · C2", "EMPTY_C2"),
            ("空杯", "空杯标定 · C3", "EMPTY_C3"),
            ("空杯", "空杯标定 · C4", "EMPTY_C4"),
            ("满杯", "满杯标定 · C2", "FULL_C2"),
            ("满杯", "满杯标定 · C3", "FULL_C3"),
            ("满杯", "满杯标定 · C4", "FULL_C4"),
            ("IO", "HALL 霍尔", "HALL"), ("IO", "O 雷达", "RADAR"),
            ("IO", "水泵 · 74HC595 QG", "MOTOR"), ("IO", "UV_CON 紫外灯", "UV"),
            ("IO", "74HC595 LED", "LED"),
        ]
        # KV 状态只在独立弹窗显示；主窗口保留两张实时曲线和日志。
        self.floating_monitor = FloatingValueMonitor(table_rows, self)
        self.value_items = self.floating_monitor.value_items
        serial_log_panel = QGroupBox("日志串口数据（MC1081 采样行已转为曲线）")
        serial_log_panel.setMinimumWidth(700)
        serial_log_layout = QVBoxLayout(serial_log_panel)
        serial_log_layout.setContentsMargins(8, 12, 8, 8)
        serial_log_layout.setSpacing(6)
        serial_log_layout.addLayout(row)
        serial_log_layout.addWidget(self.raw_log, 1)

        self.commands = DpUartWindow(lambda name: not self.uses_port(self.serial, name))
        self.commands.io_status_received.connect(self.update_io_reply)
        command_panel = QGroupBox("设备命令串口（UART0，115200 · 8N1）")
        QVBoxLayout(command_panel).addWidget(self.commands)
        right_panel = QWidget()
        right_panel.setMinimumWidth(700)
        right_layout = QVBoxLayout(right_panel)
        right_layout.setContentsMargins(0, 0, 0, 0)
        right_layout.addWidget(serial_log_panel, 1)
        right_layout.addWidget(command_panel, 1)
        splitter = QSplitter(Qt.Orientation.Horizontal)
        splitter.addWidget(log_panel)
        splitter.addWidget(right_panel)
        splitter.setStretchFactor(0, 1)
        splitter.setStretchFactor(1, 1)
        splitter.setSizes([1000, 1000])
        QVBoxLayout(self).addWidget(splitter)
        self.refresh_ports()

    def show_floating_monitor(self):
        """显示可拖拽的独立图表和数据面板。"""
        self.floating_monitor.show()
        self.floating_monitor.raise_()
        self.floating_monitor.activateWindow()

    @staticmethod
    def uses_port(port, name):
        return port.isOpen() and port.portName().casefold() == name.casefold()

    def refresh_ports(self):
        if not self.serial.isOpen():
            name = self.port.currentText().strip()
            self.port.clear()
            self.port.addItems([port.portName() for port in QSerialPortInfo.availablePorts()])
            if name:
                self.port.setCurrentText(name)
        if not self.commands.serial.isOpen():
            self.commands.refresh_ports()

    def toggle_port(self):
        if self.serial.isOpen():
            self.close_log_port()
            return
        name = self.port.currentText().strip()
        if not name or self.uses_port(self.commands.serial, name):
            self.raw_log.appendPlainText("请选择一个未被命令面板占用的日志端口。")
            return
        self.serial.setPortName(name)
        self.serial.setBaudRate(int(self.baud.currentText()))
        if not self.serial.open(QIODevice.OpenModeFlag.ReadOnly):
            self.raw_log.appendPlainText(f"打开失败：{self.serial.errorString()}")
            return
        self.port.setEnabled(False)
        self.baud.setEnabled(False)
        self.connect_button.setText("关闭日志串口")

    def set_chart_history_limit(self, limit):
        """同时调整电容和水位图的历史窗口。"""
        self.cap_chart.set_history_limit(limit)
        self.level_chart.set_history_limit(limit)

    def toggle_cap_view(self, aligned):
        """切换电容图显示方式，算法和固件数据本身不受影响。"""
        self.cap_chart.set_aligned(aligned)
        self.align_button.setText("切换到原始电容图" if aligned else "切换到 C4 底部对齐图")

    def clear_display(self):
        """清空文字日志、字段和采样曲线。"""
        self.raw_log.clear()
        self.cap_chart.clear()
        self.level_chart.clear()
        for card in self.value_items.values():
            card.set_value("--", "#9ca3af")

    def close_log_port(self):
        self.serial.close()
        self.pending.clear()
        for card in self.value_items.values():
            card.set_value("--", "#9ca3af")
        self.port.setEnabled(True)
        self.baud.setEnabled(True)
        self.connect_button.setText("打开日志串口")

    def set_value(self, key, text, color=None):
        """更新浮动 KV 卡片中的值。"""
        self.floating_monitor.set_value(key, text, color or "#d1d5db")

    def update_io_reply(self, line):
        """显示 UART0 查询或水泵命令成功应答确认的 IO 状态。"""
        values = dict(re.findall(r"(HALL|RADAR|MOTOR|UV)=([01])", line))
        labels = {"HALL": "HALL", "RADAR": "RADAR", "MOTOR": "MOTOR", "UV": "UV"}
        for key, value in values.items():
            text = ("高电平" if value == "1" else "低电平") if key in ("HALL", "RADAR") else ("开启" if value == "1" else "关闭")
            self.set_value(labels[key], text, "#22c55e" if value == "1" else "#ef4444")

    def update_io_status(self, line):
        """从固件日志提取 HALL、雷达、输出和 595 测试状态。"""
        def set_state(key, text, active):
            self.set_value(key, text, "#22c55e" if active else "#ef4444")

        hall = re.search(r"\bHALL\b.*?\blevel=(0|1)", line, re.IGNORECASE)
        radar = re.search(r"\bRadar\s+O\b.*?\blevel=(0|1)", line, re.IGNORECASE)
        if hall:
            set_state("HALL", "高电平" if hall.group(1) == "1" else "低电平", hall.group(1) == "1")
        if radar:
            set_state("RADAR", "高电平" if radar.group(1) == "1" else "低电平", radar.group(1) == "1")

        motor = re.search(r"\bMotor_CON\b.*?(?:enable|level|state)\s*[=:]\s*(0|1)", line, re.IGNORECASE)
        uv = re.search(r"\bUV_CON\b.*?(?:enable|level|state)\s*[=:]\s*(0|1)", line, re.IGNORECASE)
        if motor:
            set_state("MOTOR", "开启" if motor.group(1) == "1" else "关闭", motor.group(1) == "1")
        if uv:
            set_state("UV", "开启" if uv.group(1) == "1" else "关闭", uv.group(1) == "1")

        led = re.search(r"74HC595.*?:\s*([^ ]+.*?)(?:\s+rt=|$)", line, re.IGNORECASE)
        if led:
            self.set_value("LED", led.group(1).strip(), "#f59e0b")

    @staticmethod
    def format_log_line(line):
        """去掉重复的外层时间戳，保留等级、线程和源码位置，便于阅读。"""
        return re.sub(r"^\[[^\]]+\]\s*", "", line).strip()

    @staticmethod
    def is_io_status_line(line):
        """判断是否已经在 IO 状态卡片中显示的重复日志。"""
        return bool(re.search(
            r"(?:\bHALL\b.*\blevel=(?:0|1)|\bRadar\s+O\b.*\blevel=(?:0|1)|"
            r"\bMotor_CON\b.*\bstate=|\bUV_CON\b.*\bstate=|74HC595\s+test:)",
            line, re.IGNORECASE))

    def read_log(self):
        # 串口一次可能收到半行或多行，收到完整行再显示及提取字段。
        self.pending.extend(bytes(self.serial.readAll()))
        lines = self.pending.split(b"\n")
        self.pending = lines.pop()
        if len(self.pending) > 8192:
            lines.append(self.pending)
            self.pending = bytearray()
        for raw in lines:
            line = raw.decode("utf-8", errors="replace").rstrip("\r")
            display_line = self.format_log_line(line)
            self.update_io_status(line)
            # 已经在 IO 状态卡片显示的内容，不再重复写入原始日志框。
            if self.is_io_status_line(line):
                continue
            if "MC1081 C2=" in line:
                # MC1081 高频采样行不再进入文字框，只更新字段和曲线。
                values = {key: value.strip() for key, value in FIELD.findall(line)}
                for key, value in values.items():
                    if key in self.value_items or key in ("Empty", "Full"):
                        self.set_value(key, value)
                self.cap_chart.append(values)
                self.level_chart.append(values)
                continue
            # 非采样日志保持原样显示，便于定位网络、DP、异常等问题。
            self.raw_log.appendPlainText(display_line)

    def on_serial_error(self, error):
        if error == QSerialPort.SerialPortError.ResourceError and self.serial.isOpen():
            self.raw_log.appendPlainText(f"日志串口断开：{self.serial.errorString()}")
            self.close_log_port()

    def closeEvent(self, event):
        self.close_log_port()
        self.commands.close_port()
        self.floating_monitor.close()
        super().closeEvent(event)


if __name__ == "__main__":
    app = QApplication(sys.argv)
    window = WaterLevelWindow()
    window.show()
    sys.exit(app.exec())
