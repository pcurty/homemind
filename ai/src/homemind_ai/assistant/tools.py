from __future__ import annotations

import time
from collections.abc import Callable
from datetime import datetime
from typing import Any
from zoneinfo import ZoneInfo

from homemind_ai.db import AiDatabase

TZ = ZoneInfo("Europe/Paris")
BINARY_UNIT = "bool"
MAX_HOURS = 24 * 7

# OpenAI-style function schemas. Descriptions are written for a small local model: short and explicit.
TOOL_SPECS: list[dict[str, Any]] = [
    {
        "name": "get_house_status",
        "description": "Current value of every sensor in every room (temperature, humidity, motion, heater, door, "
        "alarm), outdoor weather and whole-house power, plus the current simulated time.",
        "parameters": {"type": "object", "properties": {}},
    },
    {
        "name": "get_sensor_history",
        "description": "History of one sensor over the last hours: min, max, average, trend per hour and a few "
        "sampled points. Use it to explain why a value changes.",
        "parameters": {
            "type": "object",
            "properties": {
                "room": {
                    "type": "string",
                    "description": "e.g. kitchen, living_room, bedroom, entrance, outdoor, meter",
                },
                "sensor": {"type": "string", "description": "e.g. temperature, humidity, power, motion, heater"},
                "hours": {"type": "number", "description": "how far back to look, default 3"},
            },
            "required": ["room", "sensor"],
        },
    },
    {
        "name": "get_alerts",
        "description": "Anomalies detected by the HomeMind AI (open window, intrusion, faulty sensor, fridge "
        "failure...), with their explanation.",
        "parameters": {
            "type": "object",
            "properties": {
                "hours": {"type": "number", "description": "how far back to look, default 24"},
                "only_open": {"type": "boolean", "description": "only alerts still in progress"},
            },
        },
    },
    {
        "name": "get_energy_usage",
        "description": "Electricity used by the whole house over the last hours: energy in kWh, average and peak "
        "power.",
        "parameters": {
            "type": "object",
            "properties": {"hours": {"type": "number", "description": "default 24"}},
        },
    },
    {
        "name": "get_anomaly_scores",
        "description": "Statistical anomaly score (Isolation Forest, 0.5 = normal, close to 1 = very unusual) of "
        "each sensor right now.",
        "parameters": {"type": "object", "properties": {}},
    },
]

NOW_SQL = "SELECT max(last_seen) AS now FROM sensors"


def local(ts: datetime | None) -> str | None:
    return None if ts is None else ts.astimezone(TZ).strftime("%a %d %b %H:%M")


def _hours(value: Any, default: float) -> float:
    try:
        return min(max(float(value), 0.25), MAX_HOURS)
    except (TypeError, ValueError):
        return default


def _value(value: float | None, unit: str) -> Any:
    if value is None:
        return None
    if unit == BINARY_UNIT:
        return value >= 0.5
    return round(value, 1)


class HomeTools:
    """Read-only tools shared by the chat assistant and the MCP server. Every fact comes from the database
    (simulated time, Lyon) or from the AI's latest scores: the LLM can describe the house, never invent it."""

    def __init__(self, db: AiDatabase, scores: Callable[[], dict[str, Any] | None] = lambda: None) -> None:
        self.db = db
        self.scores = scores
        self.handlers: dict[str, Callable[..., dict[str, Any]]] = {
            "get_house_status": self.get_house_status,
            "get_sensor_history": self.get_sensor_history,
            "get_alerts": self.get_alerts,
            "get_energy_usage": self.get_energy_usage,
            "get_anomaly_scores": self.get_anomaly_scores,
        }

    def call(self, name: str, arguments: dict[str, Any] | None) -> dict[str, Any]:
        """Runs a tool; errors come back as data so that the model can correct itself."""
        handler = self.handlers.get(name)
        if handler is None:
            return {"error": f"unknown tool '{name}'", "available": list(self.handlers)}
        try:
            return handler(**(arguments or {}))
        except TypeError as exc:
            return {"error": f"bad arguments for {name}: {exc}"}

    def _rows(self, sql: str, params: dict[str, Any] | None = None) -> list[dict[str, Any]]:
        rows = self.db.query(sql, params)
        if rows is None:
            raise ConnectionError("database unavailable")
        return rows

    def _now(self) -> datetime:
        rows = self._rows(NOW_SQL)
        if not rows or rows[0]["now"] is None:
            raise LookupError("no sensor data yet")
        return rows[0]["now"]

    def _guard(self, fn: Callable[[], dict[str, Any]]) -> dict[str, Any]:
        try:
            return fn()
        except (ConnectionError, LookupError) as exc:
            return {"error": str(exc)}

    def get_house_status(self) -> dict[str, Any]:
        def run() -> dict[str, Any]:
            now = self._now()
            rows = self._rows(
                "SELECT DISTINCT ON (room, sensor) room, sensor, ts, value, unit FROM readings "
                "WHERE ts > %(now)s - interval '2 hours' ORDER BY room, sensor, ts DESC",
                {"now": now},
            )
            rooms: dict[str, dict[str, Any]] = {}
            for r in rows:
                unit = "" if r["unit"] == BINARY_UNIT else f" {r['unit']}"
                value = _value(r["value"], r["unit"])
                rooms.setdefault(r["room"], {})[r["sensor"]] = value if isinstance(value, bool) else f"{value}{unit}"
                stale_min = (now - r["ts"]).total_seconds() / 60
                if stale_min > 15:
                    rooms[r["room"]][f"{r['sensor']}_last_update"] = f"{stale_min:.0f} min ago"
            return {"simulated_time": local(now), "rooms": rooms}

        return self._guard(run)

    def get_sensor_history(self, room: str, sensor: str, hours: Any = 3) -> dict[str, Any]:
        def run() -> dict[str, Any]:
            known = self._rows("SELECT room, sensor, unit FROM sensors")
            match = next((k for k in known if k["room"] == room and k["sensor"] == sensor), None)
            if match is None:
                return {
                    "error": f"no sensor {room}/{sensor}",
                    "available": sorted(f"{k['room']}/{k['sensor']}" for k in known),
                }
            now, h = self._now(), _hours(hours, 3)
            params = {"room": room, "sensor": sensor, "now": now, "h": h, "bucket": max(60, int(h * 3600 / 12))}
            stats = self._rows(
                "SELECT count(*) AS n, min(value) AS lo, max(value) AS hi, avg(value) AS mean, "
                "(array_agg(value ORDER BY ts))[1] AS first, (array_agg(value ORDER BY ts DESC))[1] AS last, "
                "min(ts) AS t0, max(ts) AS t1 FROM readings WHERE room = %(room)s AND sensor = %(sensor)s "
                "AND ts > %(now)s - make_interval(secs => %(h)s * 3600)",
                params,
            )[0]
            if not stats["n"]:
                return {"room": room, "sensor": sensor, "error": f"no reading in the last {h:g} h"}
            points = self._rows(
                "SELECT date_bin(make_interval(secs => %(bucket)s), ts, TIMESTAMPTZ '2000-01-01') AS t, "
                "avg(value) AS v FROM readings WHERE room = %(room)s AND sensor = %(sensor)s "
                "AND ts > %(now)s - make_interval(secs => %(h)s * 3600) GROUP BY 1 ORDER BY 1",
                params,
            )
            unit = match["unit"]
            span_h = max((stats["t1"] - stats["t0"]).total_seconds() / 3600, 1e-9)
            out: dict[str, Any] = {
                "room": room,
                "sensor": sensor,
                "unit": unit,
                "period": f"last {h:g} h until {local(now)}",
                "last_reading": local(stats["t1"]),
                "readings": stats["n"],
            }
            if unit == BINARY_UNIT:
                out["share_of_time_on"] = f"{stats['mean'] * 100:.0f} %"
                out["now"] = _value(stats["last"], unit)
            else:
                out |= {
                    "min": round(stats["lo"], 1),
                    "max": round(stats["hi"], 1),
                    "mean": round(stats["mean"], 1),
                    "first": round(stats["first"], 1),
                    "last": round(stats["last"], 1),
                    "trend_per_hour": round((stats["last"] - stats["first"]) / span_h, 2),
                    "recent_trend_per_hour_last_30_min": self._recent_trend(room, sensor, now),
                    "points": [[local(p["t"])[:3] + local(p["t"])[-6:], round(p["v"], 1)] for p in points],
                }
            # Small models rarely chain tools: give the AI's verdict on this room together with the data.
            alerts = self._rows(
                "SELECT type, message, end_ts FROM alerts WHERE room = %(room)s "
                "AND (end_ts IS NULL OR end_ts > %(now)s - make_interval(secs => %(h)s * 3600)) "
                "ORDER BY COALESCE(detected_ts, start_ts) DESC LIMIT 3",
                params,
            )
            out["ai_alerts_in_this_room"] = [
                {
                    "type": a["type"],
                    "status": "in progress" if a["end_ts"] is None else "ended",
                    "explanation": a["message"],
                }
                for a in alerts
            ] or "none"
            return out

        return self._guard(run)

    def _recent_trend(self, room: str, sensor: str, now: datetime) -> float | None:
        rows = self._rows(
            "SELECT (array_agg(value ORDER BY ts))[1] AS first, (array_agg(value ORDER BY ts DESC))[1] AS last, "
            "min(ts) AS t0, max(ts) AS t1 FROM readings WHERE room = %(room)s AND sensor = %(sensor)s "
            "AND ts > %(now)s - interval '30 minutes'",
            {"room": room, "sensor": sensor, "now": now},
        )
        r = rows[0] if rows else None
        if not r or r["t0"] is None or r["t1"] == r["t0"]:
            return None
        return round((r["last"] - r["first"]) / ((r["t1"] - r["t0"]).total_seconds() / 3600), 2)

    def get_alerts(self, hours: Any = 24, only_open: Any = False) -> dict[str, Any]:
        def run() -> dict[str, Any]:
            now, h = self._now(), _hours(hours, 24)
            rows = self._rows(
                "SELECT type, room, sensor, start_ts, COALESCE(detected_ts, start_ts) AS detected_ts, end_ts, "
                "score, message FROM alerts WHERE (end_ts IS NULL OR end_ts > %(now)s - make_interval(secs => "
                "%(h)s * 3600)) ORDER BY detected_ts DESC LIMIT 12",
                {"now": now, "h": h},
            )
            alerts = [
                {
                    "type": r["type"],
                    "where": "/".join(x for x in (r["room"], r["sensor"]) if x),
                    "since": local(r["start_ts"]),
                    "detected": local(r["detected_ts"]),
                    "status": "in progress" if r["end_ts"] is None else f"ended {local(r['end_ts'])}",
                    "explanation": r["message"],
                }
                for r in rows
                if not (only_open in (True, "true") and r["end_ts"] is not None)
            ]
            return {"simulated_time": local(now), "alerts": alerts or "no alert in this period"}

        return self._guard(run)

    def get_energy_usage(self, hours: Any = 24) -> dict[str, Any]:
        def run() -> dict[str, Any]:
            now, h = self._now(), _hours(hours, 24)
            r = self._rows(
                "SELECT avg(value) AS mean, max(value) AS peak, (array_agg(ts ORDER BY value DESC))[1] AS peak_at, "
                "min(ts) AS t0, max(ts) AS t1 FROM readings WHERE room = 'meter' AND sensor = 'power' "
                "AND ts > %(now)s - make_interval(secs => %(h)s * 3600)",
                {"now": now, "h": h},
            )[0]
            if r["mean"] is None:
                return {"error": "no power reading in this period"}
            covered_h = (r["t1"] - r["t0"]).total_seconds() / 3600
            return {
                "period": f"last {covered_h:.1f} h until {local(now)}",
                "energy_kwh": round(r["mean"] * covered_h / 1000, 2),
                "average_w": round(r["mean"]),
                "peak_w": round(r["peak"]),
                "peak_at": local(r["peak_at"]),
            }

        return self._guard(run)

    def get_anomaly_scores(self) -> dict[str, Any]:
        data = self.scores()
        if not data or not data.get("scores"):
            return {"error": "the statistical model is not trained yet (it needs one simulated day of data)"}
        thresholds = data.get("thresholds", {})
        return {
            "scores": {
                k: {"score": v, "threshold": thresholds.get(k), "unusual": v >= thresholds.get(k, 1.0)}
                for k, v in sorted(data["scores"].items())
            },
        }


def timed_call(tools: HomeTools, name: str, arguments: dict[str, Any]) -> tuple[dict[str, Any], float]:
    t0 = time.perf_counter()
    result = tools.call(name, arguments)
    return result, (time.perf_counter() - t0) * 1000
