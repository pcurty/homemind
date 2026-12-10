from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any

from homemind_ai.detectors import Detection
from homemind_ai.store import MINUTE_MS


@dataclass
class Alert:
    id: str
    type: str
    room: str
    sensor: str | None
    start_ms: int
    detected_ms: int
    score: float
    message: str
    evidence: dict[str, Any] = field(default_factory=dict)
    end_ms: int | None = None
    last_seen_ms: int = 0

    @property
    def key(self) -> tuple[str, str, str | None]:
        return self.type, self.room, self.sensor


class AlertManager:
    """Turns per-cycle detections into alerts with a lifecycle (opened once, closed after a quiet period)."""

    def __init__(self, close_after_ms: int = 15 * MINUTE_MS) -> None:
        self.close_after_ms = close_after_ms
        self.open: dict[tuple[str, str, str | None], Alert] = {}
        self._counter = 0

    def update(self, detections: list[Detection], now: int) -> list[tuple[str, Alert]]:
        events: list[tuple[str, Alert]] = []

        for d in detections:
            key = (d.type, d.room, d.sensor)
            alert = self.open.get(key)

            if alert is None:
                self._counter += 1

                alert = Alert(
                    f"al-{now // 1000}-{self._counter}",
                    d.type,
                    d.room,
                    d.sensor,
                    min(d.start_ms, now),
                    now,
                    d.score,
                    d.message,
                    dict(d.evidence),
                    last_seen_ms=now,
                )
                self.open[key] = alert

                events.append(("opened", alert))
            else:
                alert.last_seen_ms = now
                alert.score = max(alert.score, d.score)
                alert.message = d.message
                alert.evidence = dict(d.evidence)

        for key, alert in list(self.open.items()):
            if now - alert.last_seen_ms > self.close_after_ms:
                alert.end_ms = alert.last_seen_ms

                del self.open[key]
                events.append(("closed", alert))

        return events

    def rooms_with_open_alerts(self) -> set[str]:
        return {a.room for a in self.open.values() if a.type != "unusual_behaviour"}
