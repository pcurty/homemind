import asyncio
import os
from datetime import UTC, datetime, timedelta

import pytest

from homemind_ui.db import Database, bucket_seconds, count_sql, readings_sql, series_sql
from homemind_ui.tabs.data import rows_to_csv, table_row

TS = datetime(2026, 12, 7, 6, 30, 0, 250000, tzinfo=UTC)


def test_filters_are_only_added_when_selected() -> None:
    sql, params = readings_sql([], [], 100)

    assert "ANY" not in sql and params == {"limit": 100}

    sql, params = readings_sql(["kitchen"], ["temperature", "humidity"], 10)

    assert "room = ANY(%(rooms)s)" in sql and "sensor = ANY(%(sensors)s)" in sql
    assert params["rooms"] == ["kitchen"] and params["sensors"] == ["temperature", "humidity"]
    assert "count(*)" in count_sql(["kitchen"], [])[0]


def test_series_uses_max_for_binary_sensors() -> None:
    assert "max(value)" in series_sql([], "motion", binary=True)[0]
    assert "avg(value)" in series_sql([], "temperature", binary=False)[0]
    assert "date_bin" in series_sql([], "temperature", binary=False)[0]


def test_bucket_keeps_charts_small() -> None:
    assert bucket_seconds(timedelta(hours=1)) == 30
    assert timedelta(days=7).total_seconds() / bucket_seconds(timedelta(days=7)) <= 600


def test_table_row_formats_values_in_lyon_time() -> None:
    row = {
        "ts": TS,
        "room": "kitchen",
        "sensor": "motion",
        "device_id": "esp32-kitchen-01",
        "value": 1.0,
        "unit": "bool",
    }
    shown = table_row(row, 0)

    assert shown["ts"] == "2026-12-07 07:30:00"
    assert shown["value"] == "true" and shown["unit"] == ""
    assert table_row({**row, "value": 19.456, "unit": "°C"}, 1)["value"] == 19.46


def test_csv_export_uses_utc_iso_timestamps() -> None:
    csv_text = rows_to_csv(
        [{"ts": TS, "room": "kitchen", "sensor": "temperature", "device_id": "d", "value": 19.4, "unit": "°C"}]
    )
    lines = csv_text.strip().splitlines()

    assert lines[0] == "ts_utc,room,sensor,device_id,value,unit"
    assert lines[1] == "2026-12-07T06:30:00.250Z,kitchen,temperature,d,19.4,°C"


@pytest.mark.skipif("HOMEMIND_TEST_DATABASE_URL" not in os.environ, reason="needs a database with the HomeMind schema")
def test_queries_run_against_a_real_database() -> None:
    async def scenario() -> None:
        db = Database(os.environ["HOMEMIND_TEST_DATABASE_URL"])

        await db.open()
        try:
            end = await db.sim_now() or TS
            sql, params = readings_sql([], [], 5)
            rows = await db.fetch(sql, {**params, "start": end - timedelta(days=1), "end": end})

            assert rows is not None

            sql, params = series_sql([], "temperature", binary=False)
            points = await db.fetch(sql, {**params, "start": end - timedelta(days=1), "end": end, "bucket": 300})

            assert points is not None
        finally:
            await db.close()

    asyncio.run(scenario())
