from __future__ import annotations

from dataclasses import dataclass, field
from datetime import UTC, datetime
from typing import Any
from zoneinfo import ZoneInfo

from homemind_ui.mqtt_feed import FeedBuffer

HOUSE_TZ = ZoneInfo("Europe/Paris")
NON_ROOM_LOCATIONS = {"outdoor", "meter"}


@dataclass
class RoomView:
    id: str
    temperature: float | None = None
    humidity: float | None = None
    motion: bool | None = None
    heater: bool | None = None
    door: bool | None = None
    alarm: bool | None = None
    temperature_history: list[tuple[int, float]] = field(default_factory=list)

    @property
    def name(self) -> str:
        return pretty_name(self.id)


@dataclass
class HouseSnapshot:
    rooms: dict[str, RoomView]
    outdoor_temperature: float | None
    outdoor_humidity: float | None
    outdoor_history: list[tuple[int, float]]
    power_w: float | None
    power_history: list[tuple[int, float]]
    sim_ms: int | None
    speed: float | None

    @property
    def sim_time(self) -> datetime | None:
        """Simulated time in the house's time zone."""
        if self.sim_ms is None:
            return None

        return datetime.fromtimestamp(self.sim_ms / 1000, tz=UTC).astimezone(HOUSE_TZ)


def pretty_name(room_id: str) -> str:
    return room_id.replace("_", " ").capitalize()


def _value(data: Any) -> Any:
    return data.get("value") if isinstance(data, dict) else None


def build_snapshot(buffer: FeedBuffer) -> HouseSnapshot:
    """Latest known state of every sensor, grouped by room. Only real sensor topics are used."""

    rooms: dict[str, RoomView] = {}

    for stats in buffer.topics():
        parts = stats.topic.split("/")

        if len(parts) != 3 or parts[1].startswith("_") or parts[1] in NON_ROOM_LOCATIONS:
            continue

        room = rooms.setdefault(parts[1], RoomView(parts[1]))
        value = _value(stats.last_data)

        if parts[2] in {"temperature", "humidity"} and isinstance(value, int | float) and not isinstance(value, bool):
            setattr(room, parts[2], float(value))
        elif parts[2] in {"motion", "heater", "door", "alarm"} and isinstance(value, bool):
            setattr(room, parts[2], value)

        if parts[2] == "temperature":
            room.temperature_history = buffer.history(stats.topic)

    def number(topic: str) -> float | None:
        value = _value(buffer.last_data(topic))

        return float(value) if isinstance(value, int | float) and not isinstance(value, bool) else None

    return HouseSnapshot(
        rooms=rooms,
        outdoor_temperature=number("home/outdoor/temperature"),
        outdoor_humidity=number("home/outdoor/humidity"),
        outdoor_history=buffer.history("home/outdoor/temperature"),
        power_w=number("home/meter/power"),
        power_history=buffer.history("home/meter/power"),
        sim_ms=buffer.latest_sim_ms,
        speed=buffer.sim_speed(),
    )


def sparkline_svg(points: list[tuple[int, float]], width: int = 160, height: int = 36, color: str = "#38bdf8") -> str:
    """Tiny inline SVG line chart (no axes); cheaper than a chart widget per tile."""
    if len(points) < 2:
        return f'<svg width="{width}" height="{height}"></svg>'

    xs = [p[0] for p in points]
    ys = [p[1] for p in points]
    x0, x1 = min(xs), max(xs)
    y0, y1 = min(ys), max(ys)

    if y1 - y0 < 1e-9:
        y0, y1 = y0 - 1, y1 + 1

    span = max(x1 - x0, 1)
    coords = " ".join(
        f"{(x - x0) / span * (width - 2) + 1:.1f},{height - 2 - (y - y0) / (y1 - y0) * (height - 4):.1f}"
        for x, y in points
    )

    return (
        f'<svg width="{width}" height="{height}" viewBox="0 0 {width} {height}">'
        f'<polyline fill="none" stroke="{color}" stroke-width="1.6" stroke-linejoin="round" points="{coords}"/></svg>'
    )


def temperature_color(temp: float | None) -> str:
    """Blue (cold) to orange (warm) between 15 °C and 23 °C."""
    if temp is None:
        return "#64748b"

    t = min(max((temp - 15.0) / 8.0, 0.0), 1.0)
    cold, warm = (56, 189, 248), (251, 146, 60)
    r, g, b = (round(c + (w - c) * t) for c, w in zip(cold, warm, strict=True))

    return f"#{r:02x}{g:02x}{b:02x}"
