"""Live MQTT feed shared by every browser tab of the UI.

Two layers:

* :class:`FeedBuffer` — pure, thread-safe data structure (ring buffer of recent messages, per-topic
  statistics, per-second throughput). No network: unit-testable with an injected clock.
* :class:`MqttFeed` — subscribes with paho-mqtt (network thread) and feeds the buffer. The NiceGUI
  pages only *read* the buffer from timers, so the UI never blocks on MQTT.
"""

from __future__ import annotations

import json
import logging
import threading
import time
from collections import deque
from collections.abc import Callable
from dataclasses import dataclass, field
from typing import Any

import paho.mqtt.client as mqtt

log = logging.getLogger(__name__)


@dataclass(frozen=True, slots=True)
class FeedMessage:
    """One MQTT message as received by the UI."""

    seq: int  # Monotonic sequence number, used for incremental UI updates.
    received_at: float  # Unix time (s) of reception, real time.
    topic: str
    payload: str  # Raw payload decoded as UTF-8 (replacement chars if not text).
    retained: bool = False
    data: Any = None  # Parsed JSON payload, or None if the payload is not JSON.

    @property
    def size(self) -> int:
        return len(self.payload.encode())


@dataclass(slots=True)
class TopicStats:
    topic: str
    count: int = 0
    last_payload: str = ""
    last_seen: float = 0.0


@dataclass(slots=True)
class _Second:
    """Messages and bytes received during one wall-clock second."""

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
    total_messages: int = field(init=False, default=0)
    total_bytes: int = field(init=False, default=0)

    def __post_init__(self) -> None:
        self._messages = deque(maxlen=self.capacity)
        self._seconds = deque(maxlen=self.history_seconds + 1)

    def add(self, topic: str, raw: bytes, retained: bool = False) -> FeedMessage:
        text, data = parse_payload(raw)
        now = self.clock()
        with self._lock:
            self._seq += 1
            msg = FeedMessage(self._seq, now, topic, text, retained, data)
            self._messages.append(msg)
            self.total_messages += 1
            self.total_bytes += len(raw)

            stats = self._topics.get(topic)
            if stats is None:
                stats = self._topics[topic] = TopicStats(topic)
            stats.count += 1
            stats.last_payload = text
            stats.last_seen = now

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
                (TopicStats(t.topic, t.count, t.last_payload, t.last_seen) for t in self._topics.values()),
                key=lambda s: s.topic,
            )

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
    """Background MQTT subscriber feeding a :class:`FeedBuffer`."""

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

    # --- paho callbacks (network thread) ---------------------------------------------------------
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
