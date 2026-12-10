from __future__ import annotations

import json
import logging
from typing import Any

import psycopg
from psycopg.rows import dict_row

from homemind_ai.alerts import Alert

log = logging.getLogger(__name__)


def _ms(column: str) -> str:
    return f"(extract(epoch from {column}) * 1000)::bigint"


class AiDatabase:
    """Synchronous access used by the detection loop. Every call degrades to None when the database is down."""

    def __init__(self, url: str) -> None:
        self.url = url
        self._conn: psycopg.Connection | None = None
        self.connected = False

    def _execute(self, sql: str, params: dict[str, Any] | None = None, fetch: bool = False) -> list[dict] | None:
        try:
            if self._conn is None or self._conn.closed:
                self._conn = psycopg.connect(self.url, autocommit=True, connect_timeout=5, row_factory=dict_row)

            with self._conn.cursor() as cur:
                cur.execute(sql, params or {})

                rows = cur.fetchall() if fetch else []

            self.connected = True

            return rows
        except psycopg.Error as exc:
            # Log every failed query, but a down database only once until it comes back.
            if self.connected or not isinstance(exc, psycopg.OperationalError):
                log.warning("database error: %s", exc)

            self.connected = False

            if self._conn is not None and not self._conn.closed:
                self._conn.close()

            self._conn = None

            return None

    def query(self, sql: str, params: dict[str, Any] | None = None) -> list[dict[str, Any]] | None:
        """Read-only query for the assistant tools; None when the database is unavailable."""

        return self._execute(sql, params, fetch=True)

    def load_history(self, hours: float) -> list[dict[str, Any]]:
        """Recent readings (simulated time), so that the model can be trained right after a restart."""

        sql = (
            f"SELECT room, sensor, {_ms('ts')} AS ts, value FROM readings "
            "WHERE ts >= (SELECT max(last_seen) FROM sensors) - make_interval(secs => %(h)s * 3600) ORDER BY ts"
        )

        return self._execute(sql, {"h": hours}, fetch=True) or []

    def close_dangling_alerts(self, now_ms: int) -> None:
        """Alerts left open by a previous run cannot be followed anymore: close them at the current instant."""
        self._execute(
            "UPDATE alerts SET end_ts = GREATEST(start_ts, to_timestamp(%(now)s / 1000.0)), updated_at = now(), "
            'details = details || \'{"closed_by": "restart"}\'::jsonb WHERE end_ts IS NULL',
            {"now": now_ms},
        )

    def upsert_alert(self, alert: Alert) -> None:
        self._execute(
            "INSERT INTO alerts (id, type, room, sensor, start_ts, detected_ts, end_ts, score, message, details) "
            "VALUES (%(id)s, %(type)s, %(room)s, %(sensor)s, to_timestamp(%(start)s / 1000.0), "
            "to_timestamp(%(detected)s / 1000.0), to_timestamp(%(end)s / 1000.0), %(score)s, %(message)s, "
            "%(details)s::jsonb) "
            "ON CONFLICT (id) DO UPDATE SET end_ts = EXCLUDED.end_ts, score = EXCLUDED.score, "
            "message = EXCLUDED.message, details = EXCLUDED.details, updated_at = now()",
            {
                "id": alert.id,
                "type": alert.type,
                "room": alert.room,
                "sensor": alert.sensor,
                "start": alert.start_ms,
                "detected": alert.detected_ms,
                "end": alert.end_ms,
                "score": alert.score,
                "message": alert.message,
                "details": json.dumps(alert.evidence, default=str),
            },
        )

    def evaluation_data(self, since_ms: int) -> tuple[list[dict], list[dict]] | None:
        truths = self._execute(
            f"SELECT id, type, room, sensor, {_ms('start_ts')} AS start_ms, {_ms('end_ts')} AS end_ms "
            "FROM truth_events WHERE start_ts >= to_timestamp(%(since)s / 1000.0) ORDER BY start_ts",
            {"since": since_ms},
            fetch=True,
        )
        alerts = self._execute(
            f"SELECT id, type, room, sensor, {_ms('start_ts')} AS start_ms, "
            f"{_ms('COALESCE(detected_ts, start_ts)')} AS detected_ms, {_ms('end_ts')} AS end_ms "
            "FROM alerts WHERE COALESCE(detected_ts, start_ts) >= to_timestamp(%(since)s / 1000.0) "
            "ORDER BY start_ts",
            {"since": since_ms},
            fetch=True,
        )

        if truths is None or alerts is None:
            return None

        return truths, alerts
