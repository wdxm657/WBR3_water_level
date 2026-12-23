"""双串口调试：直接显示固件数据，命令面板复用 DP 串口工具。"""

import re
import sys
from pathlib import Path

from PyQt6.QtCore import QIODevice, Qt
from PyQt6.QtGui import QColor, QFont, QPainter, QPen
from PyQt6.QtSerialPort import QSerialPort, QSerialPortInfo
from PyQt6.QtWidgets import (
    QApplication, QComboBox, QFormLayout, QGroupBox, QHBoxLayout, QLabel,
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
        row = QHBoxLayout()
        for widget in (self.port, self.baud, refresh, self.connect_button, clear, self.align_button):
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
        # 右侧信息全部按 Key-Value 表格显示，充分利用宽屏空间。
        table_rows = [
            ("传感器", "固件水位 (%)", "Level"), ("传感器", "DP10 平均值 (%)", "DP10"),
            ("传感器", "C2 顶部", "C2"), ("传感器", "C3 中部", "C3"),
            ("传感器", "C4 底部", "C4"), ("传感器", "温度", "Temp"),
            ("标定", "空杯标定 (C2,C3,C4 pF)", "Empty"),
            ("标定", "满杯标定 (C2,C3,C4 pF)", "Full"),
            ("IO", "HALL 霍尔", "HALL"), ("IO", "O 雷达", "RADAR"),
            ("IO", "Motor_CON 水泵", "MOTOR"), ("IO", "UV_CON 紫外灯", "UV"),
            ("IO", "74HC595 LED", "LED"),
        ]
        self.value_items = {}
        self.data_table = QTableWidget(len(table_rows), 3)
        self.data_table.setHorizontalHeaderLabels(["类别", "项目", "当前值"])
        self.data_table.setEditTriggers(QTableWidget.EditTrigger.NoEditTriggers)
        self.data_table.setSelectionMode(QTableWidget.SelectionMode.NoSelection)
        self.data_table.setAlternatingRowColors(True)
        self.data_table.verticalHeader().setVisible(False)
        header = self.data_table.horizontalHeader()
        header.setSectionResizeMode(0, QHeaderView.ResizeMode.ResizeToContents)
        header.setSectionResizeMode(1, QHeaderView.ResizeMode.Stretch)
        header.setSectionResizeMode(2, QHeaderView.ResizeMode.Stretch)
        for row_index, (category, name, key) in enumerate(table_rows):
            self.data_table.setItem(row_index, 0, QTableWidgetItem(category))
            self.data_table.setItem(row_index, 1, QTableWidgetItem(name))
            item = QTableWidgetItem("--")
            self.data_table.setItem(row_index, 2, item)
            self.value_items[key] = item
        serial_log_panel = QGroupBox("日志串口数据（MC1081 采样行已转为曲线）")
        serial_log_panel.setMinimumWidth(700)
        serial_log_layout = QVBoxLayout(serial_log_panel)
        serial_log_layout.setContentsMargins(8, 12, 8, 8)
        serial_log_layout.setSpacing(6)
        serial_log_layout.addLayout(row)
        serial_log_layout.addWidget(self.data_table, 1)
        serial_log_layout.addWidget(self.raw_log, 2)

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
        for item in self.value_items.values():
            item.setText("--")
            item.setForeground(QColor("#9ca3af"))

    def close_log_port(self):
        self.serial.close()
        self.pending.clear()
        for item in self.value_items.values():
            item.setText("--")
            item.setForeground(QColor("#9ca3af"))
        self.port.setEnabled(True)
        self.baud.setEnabled(True)
        self.connect_button.setText("打开日志串口")

    def set_value(self, key, text, color=None):
        """更新右侧 Key-Value 表格中的值。"""
        item = self.value_items[key]
        item.setText(str(text))
        if color:
            item.setForeground(QColor(color))
        else:
            item.setForeground(QColor("#d1d5db"))

    def update_io_reply(self, line):
        """显示 UART0 主动查询返回的 IO 当前值。"""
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
                    if key in self.value_items:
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
        super().closeEvent(event)


if __name__ == "__main__":
    app = QApplication(sys.argv)
    window = WaterLevelWindow()
    window.show()
    sys.exit(app.exec())
