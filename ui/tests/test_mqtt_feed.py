"""Unit tests of the live feed buffer and of the formatting helpers (no broker needed)."""

from __future__ import annotations

import threading

import pytest

from homemind_ui.mqtt_feed import FeedBuffer, parse_payload
from homemind_ui.tabs.backstage import format_value, matches_filter
from homemind_ui.theme import topic_kind


class FakeClock:
    def __init__(self, t: float = 1_000.0) -> None:
        self.t = t

    def __call__(self) -> float:
        return self.t


PAYLOAD = b'{"device_id":"esp32-kitchen-01","ts":"2026-12-06T08:00:00.000Z","value":21.4,"unit":"\xc2\xb0C"}'


def test_parse_payload_json_and_text() -> None:
    text, data = parse_payload(PAYLOAD)
    assert data["value"] == 21.4 and data["unit"] == "°C"
    assert text.startswith("{")
    assert parse_payload(b"online") == ("online", None)
    assert parse_payload(b"\xff")[1] is None  # Not UTF-8: replaced, not crashing.


def test_buffer_keeps_most_recent_messages() -> None:
    buf = FeedBuffer(capacity=3, clock=FakeClock())
    for i in range(5):
        buf.add(f"home/r{i}/temperature", PAYLOAD)
    latest = buf.latest(10)
    assert [m.seq for m in latest] == [5, 4, 3]  # Newest first, capacity respected.
    assert buf.total_messages == 5
    assert [m.seq for m in buf.since(3)] == [4, 5]


def test_topic_statistics() -> None:
    buf = FeedBuffer(clock=FakeClock())
    buf.add("home/kitchen/temperature", PAYLOAD)
    buf.add("home/kitchen/temperature", PAYLOAD)
    buf.add("home/_sim/status", b"online", retained=True)
    stats = {s.topic: s for s in buf.topics()}
    assert stats["home/kitchen/temperature"].count == 2
    assert stats["home/_sim/status"].last_payload == "online"
    assert buf.latest(1)[0].retained


def test_throughput_counts_completed_seconds_only() -> None:
    clock = FakeClock(100.2)
    buf = FeedBuffer(clock=clock)
    for _ in range(4):
        buf.add("a", b"1234")  # second 100
    clock.t = 101.5
    buf.add("a", b"12")  # second 101
    clock.t = 102.1  # current (incomplete) second = 102
    series = buf.throughput(3)
    assert series == [(99, 0, 0), (100, 4, 16), (101, 1, 2)]
    msgs, bytes_ = buf.rate(2)
    assert msgs == pytest.approx(2.5)
    assert bytes_ == pytest.approx(9.0)


def test_buffer_is_thread_safe() -> None:
    buf = FeedBuffer(capacity=10_000)

    def writer() -> None:
        for _ in range(1_000):
            buf.add("home/x/temperature", PAYLOAD)

    threads = [threading.Thread(target=writer) for _ in range(8)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert buf.total_messages == 8_000
    assert len({m.seq for m in buf.since(0)}) == 8_000


@pytest.mark.parametrize(
    ("topic", "query", "expected"),
    [
        ("home/kitchen/temperature", "", True),
        ("home/kitchen/temperature", "KITCHEN", True),
        ("home/kitchen/temperature", "home/+/temperature", True),
        ("home/kitchen/motion", "home/+/temperature", False),
        ("home/kitchen/motion", "home/kitchen/#", True),
        ("home/bedroom/motion", "home/kitchen/#", False),
    ],
)
def test_matches_filter(topic: str, query: str, expected: bool) -> None:
    assert matches_filter(topic, query) is expected


def test_format_value() -> None:
    assert format_value({"value": 21.4, "unit": "°C"}, "") == "21.4 °C"
    assert format_value({"value": 20.0, "unit": "°C"}, "") == "20 °C"
    assert format_value({"value": True, "unit": "bool"}, "") == "true"
    assert format_value(None, "online") == "online"


def test_topic_kind() -> None:
    assert topic_kind("home/kitchen/temperature") == "temperature"
    assert topic_kind("home/_sim/status") == "sim"
    assert topic_kind("home/_truth/events") == "truth"
    assert topic_kind("home/kitchen/unknown") == "other"
