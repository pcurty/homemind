import json

from homemind_ui.house_state import build_snapshot, pretty_name, sparkline_svg, temperature_color
from homemind_ui.mqtt_feed import FeedBuffer


def reading(value, ts="2026-12-07T07:30:00.000Z", unit="°C") -> bytes:
    return json.dumps({"device_id": "esp32-x", "ts": ts, "value": value, "unit": unit}).encode()


def test_snapshot_groups_sensors_by_room_and_ignores_internal_topics() -> None:
    buf = FeedBuffer()

    buf.add("home/kitchen/temperature", reading(19.4))
    buf.add("home/kitchen/humidity", reading(48.2, unit="%"))
    buf.add("home/kitchen/motion", reading(True, unit="bool"))
    buf.add("home/entrance/door", reading(False, unit="bool"))
    buf.add("home/outdoor/temperature", reading(3.1))
    buf.add("home/meter/power", reading(1830, unit="W"))
    buf.add("home/_sim/status", b"online")

    snap = build_snapshot(buf)

    assert set(snap.rooms) == {"kitchen", "entrance"}

    kitchen = snap.rooms["kitchen"]

    assert (kitchen.temperature, kitchen.humidity, kitchen.motion) == (19.4, 48.2, True)
    assert snap.rooms["entrance"].door is False
    assert snap.outdoor_temperature == 3.1
    assert snap.power_w == 1830.0


def test_simulated_time_is_shown_in_lyon_time() -> None:
    buf = FeedBuffer()

    buf.add("home/kitchen/temperature", reading(19.0, ts="2026-12-07T06:30:00.000Z"))

    snap = build_snapshot(buf)

    assert snap.sim_time is not None
    assert snap.sim_time.strftime("%H:%M %A") == "07:30 Monday"


def test_sim_speed_is_estimated_from_timestamps() -> None:
    now = [100.0]
    buf = FeedBuffer(clock=lambda: now[0])

    buf.add("home/kitchen/temperature", reading(19.0, ts="2026-12-07T06:00:00.000Z"))

    now[0] = 102.0

    buf.add("home/kitchen/temperature", reading(19.0, ts="2026-12-07T06:20:00.000Z"))
    assert buf.sim_speed() == 600.0


def test_history_keeps_numeric_points_in_order() -> None:
    buf = FeedBuffer()

    buf.add("home/meter/power", reading(100, ts="2026-12-07T06:00:00.000Z", unit="W"))
    buf.add("home/meter/power", reading(2100, ts="2026-12-07T06:00:30.000Z", unit="W"))
    assert [v for _, v in buf.history("home/meter/power")] == [100.0, 2100.0]
    assert buf.history("home/unknown") == []


def test_helpers() -> None:
    assert pretty_name("living_room") == "Living room"
    assert temperature_color(10) == "#38bdf8"
    assert temperature_color(30) == "#fb923c"
    assert "polyline" in sparkline_svg([(0, 1.0), (1, 2.0)])
    assert "polyline" not in sparkline_svg([(0, 1.0)])
