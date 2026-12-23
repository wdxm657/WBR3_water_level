# 饮水机双串口调试上位机

在本目录运行：

```sh
python -m pip install -r requirements.txt
python water_level_gui.py
```

- 日志串口：选择连接到板上日志 TX 的 COM 口，按实际波特率打开；显示原文及固件输出的 C2（顶部）、C3（中部）、C4（底部）、温度、Level 和 DP10 平均值。不在上位机计算水位。
- 命令串口：选择另一个 COM 口，接板上 UART0（TX/RX 交叉、共地，115200 · 8N1）。保留 DP 命令及应答超时提示。
- 先让水位稳定，再点空杯或满杯标定。设备支持 `WATER_LEVEL_EMPTY_PF` 和 `WATER_LEVEL_FULL_PF`（LF 或 CRLF）。`QUEUED` 仅表示收到请求；日志中的 `captured` 或 `rejected` 是最终结果。标定无需联网，只在 RAM 生效，重启后恢复固件默认值。
- 也可单独运行应用项目下的 `tools/dp_uart.py`，仅打开命令串口。
