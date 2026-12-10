from __future__ import annotations

import statistics
import threading
from collections import deque
from dataclasses import dataclass, field
from datetime import datetime
from itertools import pairwise

MINUTE_MS = 60_000
HOUR_MS = 60 * MINUTE_MS
ANALOG_SENSORS = {"temperature", "humidity", "power"}


@dataclass
class Series:
    """Readings of one sensor, in simulated time (ms), oldest first."""

    key: str  # "kitchen/temperature"
    points: deque[tuple[int, float]] = field(default_factory=lambda: deque(maxlen=12_000))

    @property
    def room(self) -> str:
        return self.key.split("/")[0]

    @property
    def sensor(self) -> str:
        return self.key.split("/")[1]

    @property
    def last(self) -> tuple[int, float] | None:
        return self.points[-1] if self.points else None

    def since(self, start_ms: int) -> list[tuple[int, float]]:
        out = []

        for p in reversed(self.points):
            if p[0] < start_ms:
                break

            out.append(p)

        out.reverse()

        return out

    def value_at(self, ts_ms: int) -> float | None:
        """Last known value at `ts_ms` (sample-and-hold, as for event-driven binary sensors)."""

        value = None

        for t, v in self.points:
            if t > ts_ms:
                break

            value = v

        return value

    def typical_interval_ms(self, n: int = 20) -> float | None:
        if len(self.points) < 4:
            return None

        recent = list(self.points)[-(n + 1) :]
        deltas = [b[0] - a[0] for a, b in pairwise(recent) if b[0] > a[0]]

        return statistics.median(deltas) if deltas else None


def parse_ts(ts: str) -> int | None:
    try:
        return int(datetime.fromisoformat(ts).timestamp() * 1000)
    except (TypeError, ValueError):
        return None


class SensorStore:
    """Thread-safe store fed by the MQTT thread and read by the detection loop.

    Only real sensor topics (`home/{room}/{sensor}`) are accepted: the AI must work exactly as it would with
    physical devices, so simulator internals and ground truth never reach it.
    """

    def __init__(self, prefix: str = "home") -> None:
        self.prefix = prefix
        self._series: dict[str, Series] = {}
        self._lock = threading.Lock()
        self.sim_now_ms: int | None = None
        self.processed = 0

    @staticmethod
    def sensor_key(topic: str, prefix: str = "home") -> str | None:
        parts = topic.split("/")

        if len(parts) != 3 or parts[0] != prefix or parts[1].startswith("_") or not parts[2]:
            return None

        return f"{parts[1]}/{parts[2]}"

    def add(self, topic: str, data: object) -> bool:
        key = self.sensor_key(topic, self.prefix)

        if key is None or not isinstance(data, dict):
            return False

        ts = parse_ts(data.get("ts")) if isinstance(data.get("ts"), str) else None
        value = data.get("value")

        if ts is None or not isinstance(value, int | float):
            return False

        with self._lock:
            series = self._series.setdefault(key, Series(key))

            if series.points and ts < series.points[-1][0]:
                return False  # Out of order (e.g. a resent message): keep series monotonic.

            series.points.append((ts, float(value)))
            if self.sim_now_ms is None or ts > self.sim_now_ms:
                self.sim_now_ms = ts

            self.processed += 1

        return True

    def add_point(self, key: str, ts: int, value: float) -> None:
        """Bulk loading from the database history."""
        with self._lock:
            series = self._series.setdefault(key, Series(key))

            if not series.points or ts >= series.points[-1][0]:
                series.points.append((ts, value))

            if self.sim_now_ms is None or ts > self.sim_now_ms:
                self.sim_now_ms = ts

    def snapshot(self) -> dict[str, Series]:
        """Copies of every series, safe to analyse without holding the lock."""
        with self._lock:
            return {k: Series(k, deque(s.points, maxlen=s.points.maxlen)) for k, s in self._series.items()}


def slope_per_hour(points: list[tuple[int, float]]) -> float | None:
    """Least-squares slope in units per hour; robust to sensor noise, unlike a two-point difference."""
    if len(points) < 3:
        return None

    t0 = points[0][0]
    xs = [(t - t0) / HOUR_MS for t, _ in points]
    ys = [v for _, v in points]
    mx, my = sum(xs) / len(xs), sum(ys) / len(ys)
    var = sum((x - mx) ** 2 for x in xs)

    if var <= 0:
        return None

    return sum((x - mx) * (y - my) for x, y in zip(xs, ys, strict=True)) / var
