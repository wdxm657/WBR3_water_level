# DP199 关键事件日志

云端定义：DP199、只上报（ro）、String，字符串长度至少 127 字节。固件入口为 `water_event_log("EVENT key=%u", value)`。返回成功表示已入队。`t` 为事件发生时的 Unix 秒数（未同步时为 0），`up` 为开机秒数。超过长度的消息以 `~` 标记截断。

| 场景 | 关键事件与排查方式 |
| --- | --- |
| 开机、配网、时间 | `BOOT` 看固件版本与重启原因；`NET` 看激活、MQTT 和网络灯；`CLOCK` 看时间及时区是否可用，未就绪时日结和早 7 点逻辑不会执行。 |
| APP、按键和勿扰 | `APP_SET`/`LOCAL_SET` 看配置项；`PUMP_MODE` 看设定与实际模式（0 持续、1 感应）、勿扰和起止分钟；`SETTINGS_KV` 看写入异常及恢复。`K1_LONG` 是解绑请求，KV 清理结果看串口 `APP unbind cleanup`。 |
| 水仓、传感器、标定 | `TANK present=1/0` 分别表示在位/取走；`IO_FAIL`、`SENSOR_INIT`、`SENSOR_FRAME` 看输入与传感器故障；`CAL_LOAD`、`CAL_MANUAL`、`CAL_AUTO` 看标定来源、保存结果和自动判断；`LOW_WATER` 看见底状态变化。 |
| 饮水结算 | `LEVEL_SAMPLE` 看票据、即时水位和时钟；`INTAKE` 看本次增量、当日累计与待发条数；`INTAKE_SEND` 看 DP22 发送返回码；`INTAKE_DROP` 看业务补报队列丢弃记录；`INTAKE_KV` 看存储异常和恢复。 |
| 日结、剩余天数与滤芯 | `DAY_CLOSE` 看日期、是否达到 50 mL 纳入平均、历史天数及告警日期；`AVG_REPORT` 对应 DP103；`DAY_ALARM`、`FILTER_ALARM` 对应 DP23；`WATER_DAYS` 对应 DP102（值变化时记录）；`FILTER_DAYS` 对应 DP3；`FILTER_RESET`、`FILTER_REPLY` 看换芯及 DP3/109/110 回报。 |
| UV 和 OTA | `UV_CONFIG` 看 DP104/105，`UV_CYCLE` 看即时水位和本次时长，`UV_OUTPUT` 看实际输出和错误，`UV_MANUAL` 看串口控制结果；`OTA` 看暂停或恢复触发。 |

`level` 单位是 0.01 个百分点（例如 5000 表示 50%）；`ml` 是毫升，`ms` 是毫秒。普通业务的异步上报成功事件表示 SDK 接收了请求；上云后应对照设备日志确认。

DP199 复用 DP 分发线程，并且每 0.5 秒最多尝试一次；实际间隔还取决于同步上报耗时和其他 DP 业务。离线和 OTA 暂存在 24 条 RAM 队列，重连后按序发送；长时间离线积满会丢新日志，`LOG_LOSS` 给出累计丢失条数。发送失败最多尝试 3 次。RAM 日志断电、重启和解绑后不会恢复，因此成功 OTA 或解绑前的最后一批事件仍需看串口。`RADAR_TARGET state=start/end` 分别表示雷达低转高检测到目标、高转低目标离开。仅记录有效电平翻转，首次读取和读错恢复只建立基准。原始电容帧、周期性雷达电平和周期性 DP10 均保留在串口侧，不占 DP199 队列。

建议联调：先联网确认 `BOOT`/`NET` 和时间戳，再改模式看 `APP_SET`/`PUMP_MODE`；分别验证断网补报、40 分钟 UV 周期、跨午夜的 `DAY_CLOSE`、07:00 告警与换芯回报。确认云端设备日志能逐条查看 DP199，面板属性通常只显示最新一条。
