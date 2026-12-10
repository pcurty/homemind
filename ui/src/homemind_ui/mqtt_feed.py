from __future__ import annotations

import json
import logging
import threading
import time
from collections import deque
from collections.abc import Callable
from dataclasses import dataclass, field
from datetime import datetime
from typing import Any

import paho.mqtt.client as mqtt

log = logging.getLogger(__name__)

HISTORY_POINTS = 240
# Topics whose every message matters (not just the last one): kept in their own bounded logs.
EVENT_TOPICS = ("home/_truth/events", "home/_sim/ack", "home/_ai/alerts", "home/_assistant/events")
OPEN_ALERTS_TOPIC = "home/_ai/alerts/open"
EVENT_LOG_SIZE = 300


@dataclass(frozen=True, slots=True)
class FeedMessage:
    """One MQTT message as received by the UI."""

    seq: int  # Monotonic sequence number, used for incremental UI updates.
    received_at: float  # Unix time (s) of reception, real time.
    topic: str
    payload: str  # Raw payload decoded as UTF-8 (replacement chars if not text).
    retained: bool = False
    data: Any = None

    @property
    def size(self) -> int:
        return len(self.payload.encode())


@dataclass(slots=True)
class TopicStats:
    topic: str
    count: int = 0
    last_payload: str = ""
    last_seen: float = 0.0
    last_data: Any = None
    history: deque[tuple[int, float]] = field(default_factory=lambda: deque(maxlen=HISTORY_POINTS))


@dataclass(slots=True)
class _Second:
    second: int
    messages: int = 0
    bytes: int = 0


def parse_payload(raw: bytes) -> tuple[str, Any]:
    """Decodes a payload; returns (text, parsed JSON or None)."""

    text = raw.decode("utf-8", errors="replace")

    try:
        return text, json.loads(text)
    except ValueError:
        return text, None


def parse_ts_ms(ts: str) -> int | None:
    """ISO-8601 UTC timestamp of a reading -> Unix epoch in ms (None if invalid)."""
    try:
        return int(datetime.fromisoformat(ts).timestamp() * 1000)
    except (TypeError, ValueError):
        return None


def reading_point(data: Any) -> tuple[int, float] | None:
    """(simulated ts in ms, numeric value) for a sensor reading payload; booleans become 0/1."""
    if not isinstance(data, dict) or "ts" not in data or "value" not in data:
        return None

    value = data["value"]

    if not isinstance(value, int | float):
        return None

    ts = parse_ts_ms(data["ts"])

    return None if ts is None else (ts, float(value))


@dataclass
class FeedBuffer:
    """Thread-safe store of the most recent messages and live statistics."""

    capacity: int = 500
    history_seconds: int = 120
    clock: Callable[[], float] = time.time

    _messages: deque[FeedMessage] = field(init=False)
    _seconds: deque[_Second] = field(init=False)
    _topics: dict[str, TopicStats] = field(init=False, default_factory=dict)
    _lock: threading.Lock = field(init=False, default_factory=threading.Lock)
    _seq: int = field(init=False, default=0)
    _sim_clock: deque[tuple[float, int]] = field(init=False, default_factory=lambda: deque(maxlen=64))
    total_messages: int = field(init=False, default=0)
    total_bytes: int = field(init=False, default=0)
    latest_sim_ms: int | None = field(init=False, default=None)
    _events: dict[str, deque[FeedMessage]] = field(init=False)

    def __post_init__(self) -> None:
        self._messages = deque(maxlen=self.capacity)
        self._seconds = deque(maxlen=self.history_seconds + 1)
        self._events = {topic: deque(maxlen=EVENT_LOG_SIZE) for topic in EVENT_TOPICS}

    def add(self, topic: str, raw: bytes, retained: bool = False) -> FeedMessage:
        text, data = parse_payload(raw)
        point = reading_point(data)
        now = self.clock()

        with self._lock:
            self._seq += 1

            msg = FeedMessage(self._seq, now, topic, text, retained, data)

            self._messages.append(msg)
            if topic in self._events:
                self._events[topic].append(msg)

            self.total_messages += 1
            self.total_bytes += len(raw)

            stats = self._topics.get(topic)

            if stats is None:
                stats = self._topics[topic] = TopicStats(topic)

            stats.count += 1

            stats.last_payload = text
            stats.last_seen = now
            stats.last_data = data

            if point is not None:
                stats.history.append(point)
                if self.latest_sim_ms is None or point[0] > self.latest_sim_ms:
                    self.latest_sim_ms = point[0]

                    self._sim_clock.append((now, point[0]))

            sec = int(now)

            if not self._seconds or self._seconds[-1].second != sec:
                self._seconds.append(_Second(sec))

            self._seconds[-1].messages += 1
            self._seconds[-1].bytes += len(raw)

        return msg

    def since(self, seq: int) -> list[FeedMessage]:
        """Messages newer than `seq` (oldest first)."""
        with self._lock:
            return [m for m in self._messages if m.seq > seq]

    def latest(self, n: int) -> list[FeedMessage]:
        """The `n` most recent messages (newest first)."""
        with self._lock:
            items = list(self._messages)[-n:] if n > 0 else []
        items.reverse()

        return items

    def topics(self) -> list[TopicStats]:
        with self._lock:
            return sorted(
                (TopicStats(t.topic, t.count, t.last_payload, t.last_seen, t.last_data) for t in self._topics.values()),
                key=lambda s: s.topic,
            )

    def last_data(self, topic: str) -> Any:
        with self._lock:
            stats = self._topics.get(topic)

            return None if stats is None else stats.last_data

    def history(self, topic: str) -> list[tuple[int, float]]:
        """Recent (simulated ts ms, value) points of a sensor topic, oldest first."""
        with self._lock:
            stats = self._topics.get(topic)

            return [] if stats is None else list(stats.history)

    def events(self, topic: str, since_seq: int = 0) -> list[FeedMessage]:
        """Logged messages of an event topic newer than `since_seq`, oldest first."""
        with self._lock:
            log_ = self._events.get(topic)

            return [] if log_ is None else [m for m in log_ if m.seq > since_seq]

    def sim_speed(self) -> float | None:
        """Observed simulated seconds per real second, from the readings' timestamps."""
        with self._lock:
            if len(self._sim_clock) < 2:
                return None

            (w0, s0), (w1, s1) = self._sim_clock[0], self._sim_clock[-1]
        if w1 - w0 < 1.0:
            return None

        return (s1 - s0) / 1000.0 / (w1 - w0)

    def throughput(self, seconds: int = 60) -> list[tuple[int, int, int]]:
        """(unix_second, messages, bytes) for each of the last `seconds` *completed* seconds, zero-filled."""

        current = int(self.clock())

        with self._lock:
            by_second = {s.second: s for s in self._seconds}

        out = []

        for sec in range(current - seconds, current):
            s = by_second.get(sec)

            out.append((sec, s.messages if s else 0, s.bytes if s else 0))

        return out

    def rate(self, window: int = 5) -> tuple[float, float]:
        """Average (messages/s, bytes/s) over the last `window` completed seconds."""

        series = self.throughput(window)

        if not series:
            return 0.0, 0.0

        return (sum(m for _, m, _ in series) / window, sum(b for _, _, b in series) / window)

    def clear(self) -> None:
        with self._lock:
            self._messages.clear()
            self._topics.clear()


class MqttFeed:
    """Background paho subscriber feeding a FeedBuffer; pages only read the buffer, so the UI never blocks."""

    def __init__(self, host: str, port: int, topics: tuple[str, ...], buffer: FeedBuffer | None = None) -> None:
        self.host = host
        self.port = port
        self.topics = topics
        self.buffer = buffer or FeedBuffer()
        self.connected = False
        self.last_error: str | None = None
        self._client = mqtt.Client(
            mqtt.CallbackAPIVersion.VERSION2,
            client_id=f"homemind-ui-{int(time.time()) % 100000}",
            protocol=mqtt.MQTTv311,
        )
        self._client.on_connect = self._on_connect
        self._client.on_disconnect = self._on_disconnect
        self._client.on_message = self._on_message

        self._client.reconnect_delay_set(min_delay=1, max_delay=10)

    @property
    def endpoint(self) -> str:
        return f"{self.host}:{self.port}"

    def start(self) -> None:
        """Connects asynchronously; paho retries in its network thread until the broker is up."""
        log.info("connecting to MQTT broker %s", self.endpoint)
        self._client.connect_async(self.host, self.port, keepalive=30)
        self._client.loop_start()

    def stop(self) -> None:
        self._client.disconnect()
        self._client.loop_stop()

    def publish(self, topic: str, payload: dict[str, Any] | str, retain: bool = False) -> bool:
        """Publishes a JSON object (or a raw string). Returns False when not connected."""
        if not self.connected:
            return False

        body = payload if isinstance(payload, str) else json.dumps(payload)

        return self._client.publish(topic, body, qos=1, retain=retain).rc == mqtt.MQTT_ERR_SUCCESS

    # paho callbacks run in paho's network thread, not in the NiceGUI event loop.
    def _on_connect(self, client: mqtt.Client, _userdata: Any, _flags: Any, reason_code: Any, _props: Any) -> None:
        if reason_code.is_failure:
            self.last_error = str(reason_code)

            log.warning("MQTT connection refused: %s", reason_code)

            return

        self.connected = True
        self.last_error = None

        for topic in self.topics:
            client.subscribe(topic, qos=0)

        log.info("MQTT connected to %s, subscribed to %s", self.endpoint, ", ".join(self.topics))

    def _on_disconnect(self, _client: mqtt.Client, _userdata: Any, _flags: Any, reason_code: Any, _props: Any) -> None:
        self.connected = False

        if reason_code.is_failure:
            self.last_error = str(reason_code)

            log.warning("MQTT disconnected: %s", reason_code)

    def _on_message(self, _client: mqtt.Client, _userdata: Any, msg: mqtt.MQTTMessage) -> None:
        self.buffer.add(msg.topic, msg.payload, retained=bool(msg.retain))
