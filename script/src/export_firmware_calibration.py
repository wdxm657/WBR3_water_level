"""将上位机保存的 C2～C4 标定和滤波参数导出到固件头文件。"""

import argparse
import json
from pathlib import Path

from water_level_core import ELECTRODE_CHANNELS, WaterLevelAlgorithm, calibration_id


def main():
    here = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("calibration", nargs="?", type=Path,
                        default=here / "water_level_calibration_c2_c4.json")
    parser.add_argument("--output", type=Path,
                        default=here.parents[1] / "include" / "water_level_calibration.h")
    args = parser.parse_args()
    data = json.loads(args.calibration.read_text(encoding="utf-8"))
    if data.get("version") != 4 or tuple(data["channels"]) != ELECTRODE_CHANNELS:
        parser.error("需要 C2、C3、C4 顺序的 v4 标定文件")
    empty, full = (tuple(map(float, data[key])) for key in ("empty_pf", "full_pf"))
    median, average = data["median_window"], data["average_window"]
    if len(empty) != 3 or len(full) != 3 or not 1 <= median <= 51 or not 1 <= average <= 200:
        parser.error("标定通道数或滤波窗口无效")
    WaterLevelAlgorithm.validate_full_range(empty, full)
    identifier = calibration_id(empty, full, median, average)
    # 十六进制浮点常量可精确保存 Python double 的每一位。
    caps = lambda values: "{" + ", ".join(value.hex() for value in values) + "}"
    args.output.write_text(
        "#ifndef WATER_LEVEL_CALIBRATION_H\n#define WATER_LEVEL_CALIBRATION_H\n\n"
        "/* 由 export_firmware_calibration.py 生成，通道顺序 C2、C3、C4。 */\n"
        f'#define WATER_LEVEL_CAL_ID "{identifier}"\n'
        f"#define WATER_LEVEL_MEDIAN_WINDOW {median}u\n"
        f"#define WATER_LEVEL_AVERAGE_WINDOW {average}u\n"
        f"#define WATER_LEVEL_EMPTY_PF {caps(empty)}\n"
        f"#define WATER_LEVEL_FULL_PF {caps(full)}\n\n#endif\n", encoding="utf-8")
    print(f"{args.output} ({identifier})")


if __name__ == "__main__":
    main()
