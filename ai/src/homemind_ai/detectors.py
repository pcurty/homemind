from __future__ import annotations

from dataclasses import dataclass, field
from itertools import pairwise
from typing import Any

from homemind_ai.store import ANALOG_SENSORS, HOUR_MS, MINUTE_MS, Series, slope_per_hour


@dataclass(frozen=True)
class Detection:
    type: str
    room: str
    sensor: str | None
    start_ms: int  # Estimated start of the anomaly (simulated time).
    score: float  # Confidence in [0, 1].
    message: str
    evidence: dict[str, Any] = field(default_factory=dict)


@dataclass
class RuleConfig:
    # A closed room cools at most (T - T_out) / tau ≈ 3 °C/h (entrance, tau = 6 h); a wide open window several
    # times faster. -4 °C/h separates the two with margin.
    window_slope_c_per_h: float = -4.0
    window_lookback_min: float = 12.0
    window_min_gap_to_outdoor_c: float = 3.0
    # Alarm panels: leaving gives an exit delay, coming back an entry delay to disarm.
    exit_delay_ms: int = 90_000
    entry_delay_ms: int = 60_000
    # Quantized noisy readings rarely repeat: 12 identical values in a row is ~1e-6 for a healthy probe.
    stuck_run: int = 12
    silent_factor: float = 5.0
    silent_min_ms: int = 10 * MINUTE_MS
    # Fridge compressor: ~100 W steps every 35-63 min. None for 2 h means it no longer runs.
    fridge_room: str = "kitchen"
    fridge_meter: str = "meter/power"
    fridge_window_ms: int = 2 * HOUR_MS
    fridge_edge_w: tuple[float, float] = (60.0, 170.0)


def _pretty(room: str) -> str:
    return room.replace("_", " ").capitalize()


def detect_windows(series: dict[str, Series], now: int, cfg: RuleConfig) -> list[Detection]:
    """Fast temperature drop toward the outdoor temperature = open window; the radiator state tells which kind."""

    out: list[Detection] = []
    outdoor = series.get("outdoor/temperature")
    t_out = outdoor.last[1] if outdoor and outdoor.last else None

    for key, s in series.items():
        if s.sensor != "temperature" or s.room == "outdoor":
            continue

        window = s.since(now - int(cfg.window_lookback_min * MINUTE_MS))

        if len(window) < 5 or window[-1][0] - window[0][0] < 5 * MINUTE_MS:
            continue

        slope = slope_per_hour(window)
        temp = window[-1][1]

        if slope is None or slope > cfg.window_slope_c_per_h:
            continue

        if t_out is not None and temp - t_out < cfg.window_min_gap_to_outdoor_c:
            continue

        heater = series.get(f"{s.room}/heater")
        heating = bool(heater and heater.last and heater.last[1] >= 0.5)
        peak = max(v for _, v in window)
        start = next(t for t, v in window if v >= peak - 0.2)
        kind = "heating_window_open" if heating else "window_open"
        reason = (
            "while the radiator keeps heating: open window with heating on (energy waste)"
            if heating
            else "with the radiator off: a window is probably open"
        )

        out.append(
            Detection(
                kind,
                s.room,
                "temperature",
                start,
                min(1.0, abs(slope) / 15.0),
                f"{_pretty(s.room)} temperature falling at {abs(slope):.1f} °C/h "
                f"({peak:.1f} → {temp:.1f} °C) {reason}.",
                {
                    "slope_c_per_h": round(slope, 2),
                    "temperature_c": temp,
                    "outdoor_c": t_out,
                    "heater_on": heating,
                    "series": key,
                },
            )
        )

    return out


def detect_intrusion(series: dict[str, Series], now: int, cfg: RuleConfig) -> list[Detection]:
    """Door or motion while the alarm is armed, not followed by a disarm within the entry delay."""

    alarm_key = next((k for k in series if k.endswith("/alarm")), None)

    if alarm_key is None:
        return []

    alarm = series[alarm_key]
    points = list(alarm.points)

    if not points or points[-1][1] < 0.5:
        return []

    armed_since = points[-1][0]

    for t, v in reversed(points):
        if v < 0.5:
            break

        armed_since = t

    first_event: tuple[int, str] | None = None

    for key, s in series.items():
        if s.sensor not in {"door", "motion"}:
            continue

        for t, v in s.since(armed_since + cfg.exit_delay_ms):
            if v >= 0.5 and (first_event is None or t < first_event[0]):
                first_event = (t, key)

                break

    if first_event is None or now < first_event[0] + cfg.entry_delay_ms:
        return []

    t, key = first_event
    room = alarm.room
    what = "door opened" if key.endswith("/door") else f"motion in {key.split('/')[0].replace('_', ' ')}"

    return [
        Detection(
            "intrusion",
            room,
            None,
            t,
            0.95,
            f"Intrusion suspected: {what} while the alarm was armed, and nobody disarmed it within "
            f"{cfg.entry_delay_ms // 1000} s.",
            {"armed_since_ms": armed_since, "trigger": key, "trigger_ms": t},
        )
    ]


def detect_stuck(series: dict[str, Series], now: int, cfg: RuleConfig) -> list[Detection]:
    out = []

    for key, s in series.items():
        if s.sensor not in ANALOG_SENSORS or len(s.points) < cfg.stuck_run:
            continue

        run = list(s.points)[-cfg.stuck_run :]

        if len({v for _, v in run}) != 1:
            continue

        start = run[0][0]

        for t, v in reversed(list(s.points)[: -cfg.stuck_run]):
            if v != run[0][1]:
                break

            start = t

        out.append(
            Detection(
                "stuck_sensor",
                s.room,
                s.sensor,
                start,
                0.9,
                f"{_pretty(s.room)} {s.sensor} sensor repeats exactly {run[0][1]:g} for "
                f"{(now - start) / MINUTE_MS:.0f} min: real readings always carry some noise.",
                {"value": run[0][1], "identical_readings": cfg.stuck_run, "series": key},
            )
        )

    return out


def detect_silent(series: dict[str, Series], now: int, cfg: RuleConfig) -> list[Detection]:
    out = []

    for key, s in series.items():
        interval = s.typical_interval_ms()

        if interval is None or s.last is None:
            continue

        threshold = max(cfg.silent_factor * interval, cfg.silent_min_ms)
        gap = now - s.last[0]

        if gap <= threshold:
            continue

        out.append(
            Detection(
                "silent_sensor",
                s.room,
                s.sensor,
                int(s.last[0] + interval),
                min(1.0, gap / (2 * threshold)),
                f"{_pretty(s.room)} {s.sensor} sensor silent for {gap / MINUTE_MS:.0f} min "
                f"(it normally reports every {interval / 1000:.0f} s).",
                {"last_reading_ms": s.last[0], "typical_interval_s": interval / 1000, "series": key},
            )
        )

    return out


def fridge_edges(points: list[tuple[int, float]], band: tuple[float, float]) -> list[int]:
    """Timestamps of compressor starts: consecutive meter readings rising by a fridge-sized step."""

    lo, hi = band

    return [b[0] for a, b in pairwise(points) if lo <= b[1] - a[1] <= hi]


def detect_fridge_failure(series: dict[str, Series], now: int, cfg: RuleConfig) -> list[Detection]:
    meter = series.get(cfg.fridge_meter)

    if meter is None or not meter.points or now - meter.points[0][0] < cfg.fridge_window_ms:
        return []

    recent = meter.since(now - cfg.fridge_window_ms)

    if len(recent) < 10 or fridge_edges(recent, cfg.fridge_edge_w):
        return []

    previous = fridge_edges(meter.since(now - 4 * cfg.fridge_window_ms), cfg.fridge_edge_w)
    start = previous[-1] if previous else now - cfg.fridge_window_ms

    return [
        Detection(
            "fridge_failure",
            cfg.fridge_room,
            None,
            start,
            0.8,
            f"No fridge compressor cycle on the electricity meter for {(now - start) / HOUR_MS:.1f} h "
            "(normally every 35-60 min): the fridge has probably stopped.",
            {"window_h": cfg.fridge_window_ms / HOUR_MS, "last_cycle_ms": previous[-1] if previous else None},
        )
    ]


RULES = (detect_windows, detect_intrusion, detect_stuck, detect_silent, detect_fridge_failure)


def run_rules(series: dict[str, Series], now: int, cfg: RuleConfig | None = None) -> list[Detection]:
    cfg = cfg or RuleConfig()
    detections: list[Detection] = []

    for rule in RULES:
        detections.extend(rule(series, now, cfg))

    # A silent sensor also looks "stuck" or makes a room look cold only through missing data: report it once.
    silent = {(d.room, d.sensor) for d in detections if d.type == "silent_sensor"}

    return [d for d in detections if d.type == "silent_sensor" or (d.room, d.sensor) not in silent]
