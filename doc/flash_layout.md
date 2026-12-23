# RTL8720CF：当前项目的 2 MiB FLASH 分区

适用于当前工程的 `CONFIG_FLASH_SIZE=2`、`CONFIG_OTA_MODE=1`（压缩 OTA）。下表是相对 FLASH 芯片起始位置的偏移，结束地址包含在区间内。不是 CPU XIP 地址。不要套用未压缩的 `FLASH_2MB` 分区表。

| FLASH 偏移 | 用途 | 业务使用 |
| --- | --- | --- |
| 0x000000–0x00FFFF | 启动、分区表、系统前置保留区；BOOT 从 0x004000 开始 | 不写 |
| 0x010000–0x01FFFF | FW1：二级引导 | 不写 |
| 0x020000–0x11FFFF | FW2：运行中的应用镜像 | 不写 |
| 0x120000–0x1CEFFF | 压缩 OTA 暂存，QIO 产测镜像也从 0x120000 放置 | 不写 |
| 0x1CF000–0x1CFFFF | KV 保护主区 | 不写 |
| 0x1D0000–0x1D3FFF | 未分配给应用；含 SDK Wi-Fi 国家码定义所在扇区 0x1D1000 | 不作为空闲扇区 |
| 0x1D4000–0x1D4FFF | KV 保护备份 | 不写 |
| 0x1D5000–0x1D7FFF | KV SWAP | 由 SDK 管理 |
| 0x1D8000–0x1D8FFF | KV KEY 区 | 由 SDK 管理 |
| 0x1D9000–0x1E4FFF | KV DATA（48 KiB 总分区，和系统数据共享） | 通过 SDK KV 存小块业务数据 |
| 0x1E5000–0x1FFFFF | UF（108 KiB 总分区） | 仅通过 SDK 文件存储接口使用，不裸写 |

**没有确认可直接擦写的用户分区。** `TUYA_FLASH_TYPE_USER0` / `USER1` 虽然有枚举，当前适配层没有为它们分配地址。不要根据某版固件大小或者读出全 `0xFF` 就判断有空位。

空杯/满杯标定值需要掉电保持时，推荐通过 `tuya_ws_db.h` 的 `wd_common_write` / `wd_common_read` 使用独立业务键，如 `water_level_cal_v1`，只在标定成功时写一次。本次串口标定未增加 Flash 写入。

核对依据（相对 TuyaOS 根目录）：

- `build/tuya_iot.config`
- `vendor/rtl8720cf_ameba/rtl8720cf-os/project/realtek_amebaz2_v0_example/FLASH_COMPRESS_2MB/partition.json`
- `vendor/rtl8720cf_ameba/tuyaos/tuyaos_adapter/src/system/tkl_ota.c`
- `vendor/rtl8720cf_ameba/tuyaos/tuyaos_adapter/src/driver/tkl_flash.c` 和同目录的 `tkl_wifi.c`
