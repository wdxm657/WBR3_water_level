"""饮水机 DP 串口上位机，运行前安装 PyQt6。"""

import sys

from PyQt6.QtCore import QTimer, pyqtSignal
from PyQt6.QtSerialPort import QSerialPort, QSerialPortInfo
from PyQt6.QtWidgets import (
    QApplication, QComboBox, QFormLayout, QHBoxLayout, QLabel, QPlainTextEdit,
    QPushButton, QSpinBox, QVBoxLayout, QWidget,
)
from PyQt6.QtGui import QFont


# 编号、名称、最大值、输入提示。数值下限均为 0。
DP_VALUES = [
    (1, "总开关", 1, "0 关，1 开"),
    (2, "出水模式", 1, "0 持续，1 感应"),
    (3, "滤芯剩余天数", 90, "天"),
    (22, "每次饮水量", 2000, "mL，每次发送都会上报"),
    (5, "勿扰开关", 1, "0 关，1 开"),
    (10, "剩余水量", 100, "%"),
    (23, "故障位图", 0x3F, "0x00 清除全部告警"),
    (101, "当日饮水量", 1_000_000, "mL"),
    (102, "剩余水量可用天数", 360, "天"),
    (103, "近 7 天平均饮水量", 99_999, "mL"),
    (104, "杀菌模式", 1, "0 定时，1 感应"),
    (105, "杀菌间隔", 4, "0～4 对应 40 / 60 / 80 / 100 / 120 分钟"),
    (106, "勿扰开始时间", 1440, "分钟"),
    (107, "勿扰结束时间", 1439, "分钟"),
    (109, "距上次更换滤芯的天数", 366, "天"),
]


class DpUartWindow(QWidget):
    io_status_received = pyqtSignal(str)

    def __init__(self, port_guard=None):
        super().__init__()
        self.port_guard = port_guard
        self.setWindowTitle("饮水机 DP 串口测试")
        self.resize(590, 430)
        self.serial = QSerialPort(self)
        self.received = bytearray()
        self.pending_reply = None
        self.reply_timer = QTimer(self)
        self.reply_timer.setSingleShot(True)
        self.reply_timer.timeout.connect(self.on_timeout)
        self.serial.readyRead.connect(self.read_replies)
        self.serial.errorOccurred.connect(self.on_serial_error)

        self.port_box = QComboBox()
        self.port_box.setEditable(True)
        self.port_box.setPlaceholderText("选择或输入串口名")
        self.refresh_button = QPushButton("刷新")
        self.refresh_button.clicked.connect(self.refresh_ports)
        self.connect_button = QPushButton("打开串口")
        self.connect_button.clicked.connect(self.toggle_port)
        port_row = QHBoxLayout()
        port_row.addWidget(self.port_box, 1)
        port_row.addWidget(self.refresh_button)
        port_row.addWidget(self.connect_button)

        self.dp_box = QComboBox()
        for dpid, name, *_ in DP_VALUES:
            self.dp_box.addItem(f"DP{dpid} · {name}")
        self.dp_box.currentIndexChanged.connect(self.select_dp)
        self.value_box = QSpinBox()
        self.value_hint = QLabel()
        value_row = QHBoxLayout()
        value_row.addWidget(self.value_box)
        value_row.addWidget(self.value_hint, 1)
        self.send_button = QPushButton("发送并上报")
        self.send_button.clicked.connect(self.send_value)
        self.send_button.setEnabled(False)
        self.empty_button = QPushButton("重新采集空杯")
        self.empty_button.clicked.connect(lambda: self.send_calibration("WATER_LEVEL_EMPTY_PF"))
        self.full_button = QPushButton("重新采集满杯")
        self.full_button.clicked.connect(lambda: self.send_calibration("WATER_LEVEL_FULL_PF"))
        self.empty_button.setEnabled(False)
        self.full_button.setEnabled(False)
        self.calibration_row = QHBoxLayout()
        self.calibration_row.addWidget(self.empty_button)
        self.calibration_row.addWidget(self.full_button)

        self.motor_on_button = QPushButton("打开水泵")
        self.motor_off_button = QPushButton("关闭水泵")
        for button in (self.motor_on_button, self.motor_off_button):
            button.setToolTip("仅台架直控固件可用；正常运行请通过 APP 总开关和出水模式控制")
        self.uv_on_button = QPushButton("打开紫外灯")
        self.uv_off_button = QPushButton("关闭紫外灯")
        self.io_row = QHBoxLayout()
        for button, command in (
            (self.motor_on_button, "IO MOTOR 1"), (self.motor_off_button, "IO MOTOR 0"),
            (self.uv_on_button, "IO UV 1"), (self.uv_off_button, "IO UV 0"),
        ):
            button.setEnabled(False)
            button.clicked.connect(lambda checked=False, cmd=command: self.send_io_command(cmd))
            self.io_row.addWidget(button)

        form = QFormLayout()
        form.addRow("串口", port_row)
        form.addRow("参数", QLabel("115200 · 8N1"))
        form.addRow("DP", self.dp_box)
        form.addRow("上报值", value_row)
        form.addRow(self.send_button)
        form.addRow("水位标定", self.calibration_row)
        form.addRow("板载 IO", self.io_row)

        self.log = QPlainTextEdit()
        self.log.setReadOnly(True)
        self.log.setLineWrapMode(QPlainTextEdit.LineWrapMode.NoWrap)
        self.log.setFont(QFont("Consolas", 10))
        self.log.setStyleSheet("QPlainTextEdit { background:#151515; color:#d1d5db; border:1px solid #374151; }")
        self.log.setMaximumBlockCount(300)
        # DP 串口日志也提供清空和上限，避免长期运行无限增长。
        self.log_limit = QSpinBox()
        self.log_limit.setRange(100, 10000)
        self.log_limit.setValue(300)
        self.log_limit.setSuffix(" 行")
        self.log_limit.valueChanged.connect(self.log.setMaximumBlockCount)
        clear_log = QPushButton("清空 DP 日志")
        clear_log.clicked.connect(self.log.clear)
        log_control = QHBoxLayout()
        log_control.addWidget(QLabel("日志上限"))
        log_control.addWidget(self.log_limit)
        log_control.addStretch(1)
        log_control.addWidget(clear_log)
        layout = QVBoxLayout(self)
        layout.addLayout(form)
        layout.addLayout(log_control)
        layout.addWidget(self.log, 1)
        layout.addWidget(QLabel("DP110 请在 App 点更换滤芯。OK 表示设备已提交上报。"))
        self.select_dp(0)
        self.refresh_ports()

    def refresh_ports(self):
        selected = self.port_box.currentText().strip()
        self.port_box.clear()
        self.port_box.addItems([port.portName() for port in QSerialPortInfo.availablePorts()])
        if selected:
            self.port_box.setCurrentText(selected)

    def select_dp(self, index):
        dpid, _, maximum, hint = DP_VALUES[index]
        self.value_box.setDisplayIntegerBase(16 if dpid == 23 else 10)
        self.value_box.setPrefix("0x" if dpid == 23 else "")
        self.value_box.setRange(0, maximum)
        self.value_box.setValue(0)
        self.value_hint.setText(hint)

    def toggle_port(self):
        if self.serial.isOpen():
            self.close_port()
            return
        name = self.port_box.currentText().strip()
        if not name:
            self.log.appendPlainText("请选择串口。")
            return
        if self.port_guard is not None and not self.port_guard(name):
            self.log.appendPlainText("该端口已用于日志接收，请选择另一个端口。")
            return
        self.serial.setPortName(name)
        self.serial.setBaudRate(115200)
        if not self.serial.open(QSerialPort.OpenModeFlag.ReadWrite):
            self.log.appendPlainText(f"打开失败：{self.serial.errorString()}")
            return
        self.port_box.setEnabled(False)
        self.refresh_button.setEnabled(False)
        self.connect_button.setText("关闭串口")
        self.send_button.setEnabled(True)
        self.empty_button.setEnabled(True)
        self.full_button.setEnabled(True)
        self.set_io_buttons_enabled(True)
        self.log.appendPlainText(f"已打开 {name}。")
        # 打开命令串口后主动读取一次 IO，避免错过设备启动时的首次日志。
        self.send_command("IO STATUS", "OK IO STATUS")

    def close_port(self):
        self.serial.close()
        self.received.clear()
        self.finish_request()
        self.port_box.setEnabled(True)
        self.refresh_button.setEnabled(True)
        self.connect_button.setText("打开串口")

    def send_value(self):
        dpid = DP_VALUES[self.dp_box.currentIndex()][0]
        value = self.value_box.value()
        command = f"DP {dpid} {value}"
        self.send_command(command, f"OK {command}")

    def send_calibration(self, command):
        self.send_command(command, f"OK {command} QUEUED")

    def send_io_command(self, command):
        self.send_command(command, f"OK {command}")

    def set_io_buttons_enabled(self, enabled):
        for button in (self.motor_on_button, self.motor_off_button,
                       self.uv_on_button, self.uv_off_button):
            button.setEnabled(enabled)

    def send_command(self, command, expected):
        if not self.serial.isOpen() or self.pending_reply is not None:
            return
        payload = f"{command}\n".encode("ascii")
        if self.serial.write(payload) != len(payload):
            self.log.appendPlainText(f"发送失败：{self.serial.errorString()}")
            return
        self.pending_reply = expected
        self.send_button.setEnabled(False)
        self.empty_button.setEnabled(False)
        self.full_button.setEnabled(False)
        self.set_io_buttons_enabled(False)
        self.reply_timer.start(2000)
        self.log.appendPlainText(f"发送  {command}")

    def read_replies(self):
        self.received.extend(bytes(self.serial.readAll()))
        while b"\n" in self.received:
            line, _, self.received = self.received.partition(b"\n")
            response = line.decode("ascii", errors="replace").strip()
            if not response:
                continue
            self.log.appendPlainText(f"接收  {response}")
            matched = (response == self.pending_reply or
                       (self.pending_reply == "OK IO STATUS" and response.startswith("OK IO STATUS ")))
            if self.pending_reply and (matched or response.startswith("ERR ")):
                if response.startswith("OK IO STATUS "):
                    self.io_status_received.emit(response)
                elif matched and response in ("OK IO MOTOR 0", "OK IO MOTOR 1"):
                    # 设备确认 QG 锁存后直接刷新水泵卡片，无需等待日志串口。
                    self.io_status_received.emit(f"OK IO STATUS MOTOR={response[-1]}")
                if response == "ERR IO MOTOR APP_CONTROLLED":
                    self.log.appendPlainText("当前水泵由 APP 业务接管，请通过总开关和出水模式控制。")
                if response == "ERR OFFLINE":
                    self.log.appendPlainText("设备 MQTT 未就绪，联网后重试。")
                if response.endswith(" QUEUED"):
                    self.log.appendPlainText("标定请求已受理，请在调试日志确认 captured 或 rejected。")
                self.finish_request()
        if len(self.received) > 4096:
            self.received.clear()

    def finish_request(self):
        self.reply_timer.stop()
        self.pending_reply = None
        connected = self.serial.isOpen()
        self.send_button.setEnabled(connected)
        self.empty_button.setEnabled(connected)
        self.full_button.setEnabled(connected)
        self.set_io_buttons_enabled(connected)

    def on_timeout(self):
        self.log.appendPlainText("设备应答超时。请检查固件版本和 UART0 双向接线。")
        self.finish_request()

    def on_serial_error(self, error):
        if error == QSerialPort.SerialPortError.ResourceError:
            self.log.appendPlainText(f"串口断开：{self.serial.errorString()}")
            self.close_port()

    def closeEvent(self, event):
        self.close_port()
        super().closeEvent(event)


if __name__ == "__main__":
    app = QApplication(sys.argv)
    window = DpUartWindow()
    window.show()
    sys.exit(app.exec())
