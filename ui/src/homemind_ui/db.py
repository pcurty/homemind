from __future__ import annotations

import logging
from collections.abc import Sequence
from datetime import datetime, timedelta
from typing import Any

from psycopg.rows import dict_row
from psycopg_pool import AsyncConnectionPool

log = logging.getLogger(__name__)

# Table queries never need more: the CSV export has its own, larger limit.
TABLE_LIMIT = 1000
EXPORT_LIMIT = 200_000
MAX_CHART_POINTS = 600


def _filters(rooms: Sequence[str], sensors: Sequence[str]) -> tuple[str, dict[str, Any]]:
    clauses, params = ["ts >= %(start)s", "ts <= %(end)s"], {}

    if rooms:
        clauses.append("room = ANY(%(rooms)s)")

        params["rooms"] = list(rooms)

    if sensors:
        clauses.append("sensor = ANY(%(sensors)s)")

        params["sensors"] = list(sensors)

    return " AND ".join(clauses), params


def readings_sql(rooms: Sequence[str], sensors: Sequence[str], limit: int) -> tuple[str, dict[str, Any]]:
    where, params = _filters(rooms, sensors)
    params["limit"] = limit
    sql = (
        f"SELECT ts, room, sensor, device_id, value, unit FROM readings WHERE {where} ORDER BY ts DESC LIMIT %(limit)s"
    )

    return sql, params


def count_sql(rooms: Sequence[str], sensors: Sequence[str]) -> tuple[str, dict[str, Any]]:
    where, params = _filters(rooms, sensors)

    return f"SELECT count(*) AS n FROM readings WHERE {where}", params


def bucket_seconds(span: timedelta, max_points: int = MAX_CHART_POINTS, minimum: int = 30) -> int:
    """Aggregation step that keeps a chart under `max_points` per series (never finer than the sensor period)."""

    return max(minimum, int(span.total_seconds() // max_points) + 1)


def series_sql(rooms: Sequence[str], sensor: str, binary: bool) -> tuple[str, dict[str, Any]]:
    """Downsampled series per room with date_bin (plain PostgreSQL, so it also runs without TimescaleDB).

    Binary sensors keep the maximum of each bucket: a short motion or door event must stay visible.
    """

    where, params = _filters(rooms, [sensor])
    agg = "max(value)" if binary else "avg(value)"
    sql = (
        "SELECT date_bin(make_interval(secs => %(bucket)s), ts, TIMESTAMPTZ '2000-01-01') AS t, room, "
        f"{agg} AS v FROM readings WHERE {where} GROUP BY 1, 2 ORDER BY 1"
    )

    return sql, params


class Database:
    """Small async wrapper around a psycopg connection pool; failures are reported, never raised to the UI."""

    def __init__(self, url: str) -> None:
        self.url = url
        self.pool = AsyncConnectionPool(url, min_size=1, max_size=4, open=False, kwargs={"autocommit": True})
        self.last_error: str | None = None
        self._approximate: bool | None = None

    async def open(self) -> None:
        await self.pool.open(wait=False)

    async def close(self) -> None:
        await self.pool.close()

    async def fetch(self, sql: str, params: dict[str, Any] | None = None) -> list[dict[str, Any]] | None:
        """Rows as dicts, or None if the database is unavailable (the error is kept in `last_error`)."""
        try:
            async with self.pool.connection(timeout=5) as conn, conn.cursor(row_factory=dict_row) as cur:
                await cur.execute(sql, params or {})

                rows = await cur.fetchall()

            self.last_error = None

            return rows
        except Exception as exc:  # The UI must keep running whatever happens to the database.
            self.last_error = f"{type(exc).__name__}: {exc}"

            log.warning("database query failed: %s", self.last_error)

            return None

    async def sim_now(self) -> datetime | None:
        """Latest simulated instant known to the database (from the series catalogue, not a table scan)."""

        rows = await self.fetch("SELECT max(last_seen) AS t FROM sensors")

        return rows[0]["t"] if rows else None

    async def row_count(self) -> int | None:
        """Rows in `readings`: TimescaleDB's fast estimate on a hypertable, an exact count otherwise."""
        if self._approximate is not False:
            rows = await self.fetch("SELECT approximate_row_count('readings') AS n")
            self._approximate = rows is not None

            if rows is not None:
                return int(rows[0]["n"])

        rows = await self.fetch("SELECT count(*) AS n FROM readings")

        return int(rows[0]["n"]) if rows else None

    async def catalog(self) -> list[dict[str, Any]]:
        return await self.fetch("SELECT room, sensor, unit, device_id, last_seen FROM sensors ORDER BY 1, 2") or []
