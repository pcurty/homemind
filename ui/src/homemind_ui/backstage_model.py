from __future__ import annotations

import math
import time
from dataclasses import dataclass, field
from typing import Any

from homemind_ui.mqtt_feed import FeedBuffer

PREFIX = "home"
STATE_TOPIC = f"{PREFIX}/_sim/state"
CMD_TOPIC = f"{PREFIX}/_sim/cmd"
ACK_TOPIC = f"{PREFIX}/_sim/ack"
TRUTH_TOPIC = f"{PREFIX}/_truth/events"
GATEWAY_STATS = f"{PREFIX}/_gateway/stats"
AI_STATS = f"{PREFIX}/_ai/stats"
STALE_AFTER_S = 5.0

ANOMALY_LABELS = {
    "window_open": "Window open",
    "heating_window_open": "Heating with window open",
    "intrusion": "Intrusion",
    "stuck_sensor": "Stuck sensor",
    "silent_sensor": "Silent sensor",
    "fridge_failure": "Fridge failure",
}
ANALOG_SUFFIXES = ("/temperature", "/humidity", "/power")


def inject_targets(anomaly: str, catalog: dict[str, Any]) -> list[str]:
    """Valid targets of an anomaly type, from the catalogue the simulator publishes in its state."""
    if anomaly in {"window_open", "heating_window_open"}:
        return list(catalog.get("heated_rooms", []))

    sensors = [s for s in catalog.get("fault_sensors", []) if isinstance(s, str)]

    if anomaly == "stuck_sensor":
        return [s for s in sensors if s.endswith(ANALOG_SUFFIXES)]

    if anomaly == "silent_sensor":
        return sensors

    return []


def inject_command(anomaly: str, target: str | None, duration_min: float | None) -> dict[str, Any]:
    cmd: dict[str, Any] = {"cmd": "inject", "type": anomaly}

    if target and target.startswith(f"{PREFIX}/"):
        cmd["sensor"] = target
    elif target:
        cmd["room"] = target

    if duration_min:
        cmd["duration_min"] = float(duration_min)

    return cmd


def flow_seconds(rate: float) -> float:
    """Animation period of a pipeline edge: faster flow for higher throughput (log scale), clamped."""

    return round(min(2.4, max(0.25, 2.4 - math.log10(rate + 1.0) * 0.9)), 2)


@dataclass
class NodeView:
    key: str
    title: str
    tech: str
    icon: str
    up: bool | None
    lines: list[str] = field(default_factory=list)


@dataclass
class EdgeView:
    rate: float
    top: str
    bottom: str


@dataclass
class DbStats:
    rows: int | None = None
    query_ms: float | None = None
    ok: bool | None = None


def _fresh(buffer: FeedBuffer, topic: str, now: float) -> tuple[Any, bool]:
    stats = {s.topic: s for s in buffer.topics()}.get(topic)

    if stats is None:
        return None, False

    return stats.last_data, now - stats.last_seen < STALE_AFTER_S


def _n(value: Any) -> str:
    return f"{int(value):,}".replace(",", " ") if isinstance(value, int | float) else "—"


def pipeline_snapshot(
    buffer: FeedBuffer, db: DbStats, mqtt_connected: bool, now: float | None = None
) -> tuple[list[NodeView], list[EdgeView]]:
    """Nodes and edges of the animated pipeline, from what each component publishes about itself."""

    now = time.time() if now is None else now
    state, sim_up = _fresh(buffer, STATE_TOPIC, now)
    gw, gw_up = _fresh(buffer, GATEWAY_STATS, now)
    ai, ai_up = _fresh(buffer, AI_STATS, now)
    state = state if isinstance(state, dict) else {}
    gw = gw if isinstance(gw, dict) else {}
    ai = ai if isinstance(ai, dict) else {}
    rate, bandwidth = buffer.rate(5)

    sim_latency = "—"

    if state.get("wall_ts"):
        latest = next((t for t in buffer.topics() if t.topic == STATE_TOPIC), None)

        if latest is not None:
            sim_latency = f"{max(0.0, latest.last_seen * 1000 - state['wall_ts']):.0f} ms"

    speed = state.get("speed")
    nodes = [
        NodeView(
            "sim",
            "devices-sim",
            "C++",
            "sensors",
            sim_up if state else None,
            [
                f"{_n(state.get('stats', {}).get('published'))} msgs",
                ("paused" if state.get("paused") else f"x{speed:g} time") if speed else "—",
            ],
        ),
        NodeView(
            "mqtt",
            "Mosquitto",
            "MQTT broker",
            "hub",
            mqtt_connected,
            [f"{rate:.0f} msg/s", f"{bandwidth / 1000:.1f} kB/s"],
        ),
        NodeView(
            "gateway",
            "gateway",
            "C++",
            "input",
            gw_up if gw else None,
            [f"{_n(gw.get('inserted'))} rows", f"queue {_n(gw.get('queue'))}"],
        ),
        NodeView(
            "db",
            "TimescaleDB",
            "PostgreSQL",
            "storage",
            db.ok,
            [f"{_n(db.rows)} rows", f"query {db.query_ms:.0f} ms" if db.query_ms is not None else "—"],
        ),
        NodeView(
            "ai",
            "ai",
            "Python",
            "psychology",
            ai_up if ai else None,
            [f"{_n(ai.get('alerts_open'))} open alerts", f"{_n(ai.get('processed'))} analysed"],
        ),
        NodeView(
            "ui", "ui", "Python · NiceGUI", "monitor", True, [f"{_n(buffer.total_messages)} msgs seen", "refresh 1 Hz"]
        ),
    ]
    edges = [
        EdgeView(rate if sim_up else 0.0, f"{rate:.0f} msg/s", f"latency {sim_latency}"),
        EdgeView(float(gw.get("rate_in", 0.0)) if gw_up else 0.0, f"{gw.get('rate_in', 0):.0f} msg/s", "QoS 0"),
        EdgeView(
            float(gw.get("rate_db", 0.0)) if gw_up else 0.0,
            f"{gw.get('rate_db', 0):.0f} rows/s",
            f"commit {gw.get('latency_ms', 0):.0f} ms" if gw else "—",
        ),
        EdgeView(
            float(ai.get("rate", 0.0)) if ai_up else 0.0,
            f"{ai.get('rate', 0):.0f} msg/s" if ai else "—",
            f"cycle {ai.get('cycle_ms', 0):.0f} ms" if ai else "—",
        ),
        EdgeView(1.0 if ai_up else 0.0, "alerts", "MQTT + SQL"),
    ]

    return nodes, edges
