"""从实测抽水表换算剩余容量。"""

from bisect import bisect_right
from math import isfinite
from pathlib import Path
from statistics import mean


class WaterVolumeCurve:
    def __init__(self, samples: list[tuple[float, float]]) -> None:
        # 第一列为每次抽取量；最后一行视为抽空，用总抽取量反推满杯容量。
        if (len(samples) < 2 or samples[0] != (0, 100) or samples[-1][1] != 0
                or any(not isfinite(ml) or ml < 0 or not isfinite(pct) or not 0 <= pct <= 100
                       for ml, pct in samples)
                or any(pct > prev_pct for (_, prev_pct), (_, pct) in zip(samples, samples[1:]))):
            raise ValueError("抽水表须从 0 mL / 100% 开始，百分比不递增，并以 0% 结束")
        self.full_ml = sum(ml for ml, _ in samples)
        if not isfinite(self.full_ml) or self.full_ml <= 0:
            raise ValueError("总抽取量须为正数")
        remaining = self.full_ml
        grouped: dict[float, list[float]] = {}
        for ml, pct in samples:
            remaining -= ml
            grouped.setdefault(pct, []).append(remaining)
        self.percent = tuple(sorted(grouped))
        # 同一百分比对应多笔实测时，取剩余量的平均；两端仍以空杯、满杯为准。
        self.volume = tuple(0.0 if pct == 0 else self.full_ml if pct == 100 else mean(grouped[pct])
                            for pct in self.percent)

    @classmethod
    def from_file(cls, path: Path) -> "WaterVolumeCurve":
        lines = path.read_text(encoding="utf-8-sig").splitlines()
        rounds = []
        samples = []
        first_line = 1

        def finish_round() -> None:
            try:
                rounds.append(cls(samples))
            except ValueError as exc:
                raise ValueError(f"第 {len(rounds) + 1} 轮（第 {first_line} 行起）：{exc}") from exc

        for line_no, line in enumerate(lines, 1):
            fields = line.split()
            if not fields or fields[0] == "抽取毫升":
                continue
            try:
                ml, pct = map(float, fields)
            except ValueError as exc:
                raise ValueError(f"第 {line_no} 行应为两列数字：抽取毫升、百分比") from exc
            if samples and (ml, pct) == (0, 100):
                finish_round()
                samples = []
            if not samples:
                first_line = line_no
            samples.append((ml, pct))
        if not samples:
            raise ValueError("抽水表没有测量数据")
        finish_round()
        if len(rounds) == 1:
            return rounds[0]

        # 在所有轮次的测量百分比上取等权平均，再用同一套分段插值。
        # 相邻合并节点之间，各轮都是直线，所以其平均也是直线。
        combined = rounds[0]
        percent = tuple(sorted({pct for curve in rounds for pct in curve.percent}))
        volume = tuple(mean(curve.remaining_ml(pct) for curve in rounds) for pct in percent)
        combined.percent = percent
        combined.volume = volume
        combined.full_ml = volume[-1]
        return combined

    def remaining_ml(self, percent: float) -> float:
        if percent <= 0:
            return 0.0
        if percent >= 100:
            return self.full_ml
        right = bisect_right(self.percent, percent)
        left = right - 1
        # 实测点之间线性插值，避免在接近 0% 或 100% 时出现反向变化。
        fraction = (percent - self.percent[left]) / (self.percent[right] - self.percent[left])
        return self.volume[left] + fraction * (self.volume[right] - self.volume[left])
