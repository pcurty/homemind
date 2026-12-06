import json

from homemind_ui.backstage_model import (
    DbStats,
    flow_seconds,
    inject_command,
    inject_targets,
    pipeline_snapshot,
)
from homemind_ui.mqtt_feed import FeedBuffer
from homemind_ui.tabs.backstage import format_value, matches_filter

CATALOG = {
    "heated_rooms": ["living_room", "kitchen"],
    "fault_sensors": ["home/kitchen/temperature", "home/kitchen/motion", "home/meter/power"],
}


def test_inject_targets_depend_on_the_anomaly_type() -> None:
    assert inject_targets("window_open", CATALOG) == ["living_room", "kitchen"]
    assert inject_targets("stuck_sensor", CATALOG) == ["home/kitchen/temperature", "home/meter/power"]
    assert len(inject_targets("silent_sensor", CATALOG)) == 3
    assert inject_targets("intrusion", CATALOG) == []


def test_inject_command_shapes() -> None:
    assert inject_command("window_open", "kitchen", 30) == {
        "cmd": "inject",
        "type": "window_open",
        "room": "kitchen",
        "duration_min": 30.0,
    }
    assert inject_command("silent_sensor", "home/kitchen/temperature", 0) == {
        "cmd": "inject",
        "type": "silent_sensor",
        "sensor": "home/kitchen/temperature",
    }
    assert inject_command("intrusion", None, None) == {"cmd": "inject", "type": "intrusion"}


def test_flow_speed_increases_with_throughput() -> None:
    assert flow_seconds(0) == 2.4
    assert flow_seconds(10) > flow_seconds(100) > flow_seconds(10_000)
    assert flow_seconds(1e9) == 0.25


def test_pipeline_reflects_component_reports() -> None:
    now = [1000.0]
    buf = FeedBuffer(clock=lambda: now[0])
    buf.add(
        "home/_sim/state",
        json.dumps({"wall_ts": 999_900, "speed": 600, "paused": False, "stats": {"published": 1234}}).encode(),
    )
    buf.add(
        "home/_gateway/stats",
        json.dumps({"inserted": 1200, "queue": 3, "rate_in": 110.0, "rate_db": 105.0, "latency_ms": 260.0}).encode(),
    )
    nodes, edges = pipeline_snapshot(buf, DbStats(rows=5000, query_ms=4.2, ok=True), True, now=1000.5)
    by_key = {n.key: n for n in nodes}
    assert by_key["sim"].up and by_key["sim"].lines == ["1 234 msgs", "x600 time"]
    assert by_key["gateway"].lines[0] == "1 200 rows"
    assert by_key["db"].lines == ["5 000 rows", "query 4 ms"]
    assert by_key["ai"].up is None  # Never reported: unknown, not down.
    assert edges[0].bottom == "latency 100 ms"
    assert edges[2].top == "105 rows/s" and edges[2].bottom == "commit 260 ms"
    nodes, edges = pipeline_snapshot(buf, DbStats(), True, now=1010.0)
    assert {n.key: n for n in nodes}["sim"].up is False and edges[0].rate == 0.0


def test_feed_helpers() -> None:
    assert matches_filter("home/kitchen/temperature", "home/+/temperature")
    assert not matches_filter("home/kitchen/motion", "home/+/temperature")
    assert matches_filter("home/kitchen/motion", "KITCHEN")
    assert format_value({"value": 21.4, "unit": "°C"}, "") == "21.4 °C"
    assert format_value({"value": True, "unit": "bool"}, "") == "true"
    assert format_value({"speed": 600}, "{...}") == "{…}"
    assert format_value(None, "online") == "online"


def test_event_topics_keep_every_message() -> None:
    buf = FeedBuffer()
    for i in range(3):
        buf.add("home/_sim/ack", json.dumps({"ok": True, "n": i}).encode())
    buf.add("home/kitchen/temperature", b"{}")
    acks = buf.events("home/_sim/ack")
    assert [m.data["n"] for m in acks] == [0, 1, 2]
    assert [m.data["n"] for m in buf.events("home/_sim/ack", acks[0].seq)] == [1, 2]
    assert buf.events("home/kitchen/temperature") == []
