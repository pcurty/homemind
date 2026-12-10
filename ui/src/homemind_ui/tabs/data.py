from __future__ import annotations

import csv
import io
from datetime import UTC, datetime, timedelta
from typing import Any

from nicegui import ui

from homemind_ui import theme
from homemind_ui.db import EXPORT_LIMIT, TABLE_LIMIT, Database, bucket_seconds, count_sql, readings_sql, series_sql
from homemind_ui.house_state import HOUSE_TZ

PERIODS = {"Last hour": 1, "Last 6 h": 6, "Last 24 h": 24, "Last 3 days": 72, "Last 7 days": 168, "Last 30 days": 720}
ROOM_COLORS = ["#38bdf8", "#fb923c", "#34d399", "#a78bfa", "#f472b6", "#facc15", "#22d3ee", "#f87171"]

TABLE_COLUMNS = [
    {"name": "ts", "label": "Time (simulated, Lyon)", "field": "ts", "align": "left", "sortable": True},
    {"name": "room", "label": "Room", "field": "room", "align": "left", "sortable": True},
    {"name": "sensor", "label": "Sensor", "field": "sensor", "align": "left", "sortable": True},
    {"name": "value", "label": "Value", "field": "value", "align": "right", "sortable": True, "classes": "mono"},
    {"name": "unit", "label": "Unit", "field": "unit", "align": "left", "classes": "hm-muted"},
    {"name": "device_id", "label": "Device", "field": "device_id", "align": "left", "classes": "mono hm-muted"},
]


def local(ts: datetime) -> str:
    return ts.astimezone(HOUSE_TZ).strftime("%Y-%m-%d %H:%M:%S")


def table_row(row: dict[str, Any], index: int) -> dict[str, Any]:
    value = row["value"]

    if row["unit"] == "bool":
        shown: Any = "true" if value else "false"
    else:
        shown = round(value, 2) if value is not None else None

    return {
        "id": index,
        "ts": local(row["ts"]),
        "room": row["room"],
        "sensor": row["sensor"],
        "value": shown,
        "unit": "" if row["unit"] == "bool" else row["unit"],
        "device_id": row["device_id"],
    }


def rows_to_csv(rows: list[dict[str, Any]]) -> str:
    """CSV with UTC ISO timestamps (unambiguous for tools such as pandas or Excel)."""

    out = io.StringIO()
    writer = csv.writer(out)

    writer.writerow(["ts_utc", "room", "sensor", "device_id", "value", "unit"])
    for r in rows:
        ts = r["ts"].astimezone(UTC).strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"

        writer.writerow([ts, r["room"], r["sensor"], r["device_id"], r["value"], r["unit"]])

    return out.getvalue()


def chart_options(series: list[dict[str, Any]], unit: str, binary: bool) -> dict[str, Any]:
    return {
        "backgroundColor": "transparent",
        "animation": False,
        "color": ROOM_COLORS,
        "grid": {"left": 50, "right": 20, "top": 36, "bottom": 70},
        "legend": {"top": 0, "textStyle": {"color": theme.TEXT}},
        "tooltip": {
            "trigger": "axis",
            "backgroundColor": theme.SURFACE_2,
            "borderColor": theme.BORDER,
            "textStyle": {"color": theme.TEXT},
        },
        "xAxis": {
            "type": "time",
            "axisLabel": {"color": theme.MUTED},
            "axisLine": {"lineStyle": {"color": theme.BORDER}},
        },
        "yAxis": {
            "type": "value",
            "name": unit,
            "scale": not binary,
            "max": 1 if binary else None,
            "nameTextStyle": {"color": theme.MUTED},
            "axisLabel": {"color": theme.MUTED},
            "splitLine": {"lineStyle": {"color": theme.BORDER, "type": "dashed"}},
        },
        "dataZoom": [
            {"type": "inside"},
            {
                "type": "slider",
                "height": 22,
                "bottom": 18,
                "borderColor": theme.BORDER,
                "textStyle": {"color": theme.MUTED},
            },
        ],
        "series": series,
    }


def build(db: Database) -> None:
    busy = {"refresh": False}

    with ui.card().classes("hm-card p-4 w-full"):
        with ui.row().classes("w-full items-center gap-3 flex-wrap"):
            rooms = (
                ui.select([], multiple=True, label="Rooms (all)", clearable=True)
                .props("dense outlined use-chips dark")
                .classes("min-w-[220px]")
            )
            sensors = (
                ui.select([], multiple=True, label="Sensors (all)", clearable=True)
                .props("dense outlined use-chips dark")
                .classes("min-w-[220px]")
            )
            period = (
                ui.select(list(PERIODS), value="Last 24 h", label="Period (simulated time)")
                .props("dense outlined dark")
                .classes("w-48")
            )

            ui.button("Refresh", icon="refresh", on_click=lambda: refresh()).props("unelevated")

            auto = ui.switch("Auto-refresh", value=True).props("dense")

            ui.space()
            ui.button("Export CSV", icon="download", on_click=lambda: export()).props("outline")

        status = ui.label("connecting to the database…").classes("hm-muted text-xs mono mt-1")

    with ui.card().classes("hm-card p-4 w-full gap-2"):
        with ui.row().classes("w-full items-center"):
            ui.label("History").classes("hm-section-title")
            ui.space()

            chart_sensor = (
                ui.select([], label="Chart sensor", on_change=lambda: refresh())
                .props("dense outlined dark")
                .classes("w-52")
            )

        chart = ui.echart(chart_options([], "", False)).classes("w-full h-96")
        chart_note = ui.label("").classes("hm-muted text-xs")

    with ui.card().classes("hm-card p-4 w-full gap-2"):
        with ui.row().classes("w-full items-center"):
            ui.label("Raw measurements").classes("hm-section-title")
            ui.space()

            table_note = ui.label("").classes("hm-muted text-xs")

        table = ui.table(columns=TABLE_COLUMNS, rows=[], row_key="id", pagination=20)

        table.classes("hm-table w-full").props("dense flat")

    catalog_units: dict[str, str] = {}

    async def load_catalog() -> None:
        catalog = await db.catalog()
        room_ids = sorted({c["room"] for c in catalog})
        sensor_ids = sorted({c["sensor"] for c in catalog})

        catalog_units.update({c["sensor"]: c["unit"] for c in catalog})
        rooms.set_options(room_ids, value=[r for r in rooms.value or [] if r in room_ids])
        sensors.set_options(sensor_ids, value=[s for s in sensors.value or [] if s in sensor_ids])
        if sensor_ids and chart_sensor.value not in sensor_ids:
            chart_sensor.set_options(sensor_ids, value="temperature" if "temperature" in sensor_ids else sensor_ids[0])
        else:
            chart_sensor.set_options(sensor_ids, value=chart_sensor.value)

    async def time_window() -> tuple[datetime, datetime] | None:
        end = await db.sim_now()

        if end is None:
            return None

        return end - timedelta(hours=PERIODS[period.value]), end

    async def refresh() -> None:
        if busy["refresh"]:
            return

        busy["refresh"] = True

        try:
            await load_catalog()

            window = await time_window()

            if window is None:
                status.set_text(db.last_error or "no data yet — is the gateway running?")

                return

            start, end = window
            selected_rooms, selected_sensors = rooms.value or [], sensors.value or []

            sql, params = readings_sql(selected_rooms, selected_sensors, TABLE_LIMIT)
            rows = await db.fetch(sql, {**params, "start": start, "end": end}) or []
            sql, params = count_sql(selected_rooms, selected_sensors)
            total = await db.fetch(sql, {**params, "start": start, "end": end})
            n = total[0]["n"] if total else 0

            table.update_rows([table_row(r, i) for i, r in enumerate(rows)])
            table_note.set_text(f"latest {len(rows):,} of {n:,} matching rows".replace(",", " "))
            status.set_text(f"simulated now: {local(end)} · window {local(start)} → {local(end)}")

            sensor = chart_sensor.value

            if sensor:
                unit = catalog_units.get(sensor, "")
                binary = unit == "bool"
                bucket = bucket_seconds(end - start)
                sql, params = series_sql(selected_rooms, sensor, binary)
                points = await db.fetch(sql, {**params, "start": start, "end": end, "bucket": bucket}) or []
                by_room: dict[str, list[list[Any]]] = {}

                for p in points:
                    by_room.setdefault(p["room"], []).append([int(p["t"].timestamp() * 1000), p["v"]])

                series = [
                    {
                        "name": room,
                        "type": "line",
                        "showSymbol": False,
                        "step": "end" if binary else False,
                        "areaStyle": {"opacity": 0.15} if binary else None,
                        "lineStyle": {"width": 1.6},
                        "data": data,
                    }
                    for room, data in sorted(by_room.items())
                ]

                chart.options.clear()
                chart.options.update(chart_options(series, unit, binary))
                chart.update()
                chart_note.set_text(
                    f"{sensor} · one point per {bucket} s of simulated time "
                    f"({'max' if binary else 'mean'} per bucket) · drag or scroll to zoom"
                )
        finally:
            busy["refresh"] = False

    async def export() -> None:
        window = await time_window()

        if window is None:
            ui.notify("No data to export", type="warning")

            return

        start, end = window
        sql, params = readings_sql(rooms.value or [], sensors.value or [], EXPORT_LIMIT)
        rows = await db.fetch(sql, {**params, "start": start, "end": end})

        if rows is None:
            ui.notify(f"Export failed: {db.last_error}", type="negative")

            return

        name = f"homemind_{end.astimezone(HOUSE_TZ):%Y%m%d_%H%M}.csv"

        ui.download.content(rows_to_csv(rows), name, "text/csv")
        ui.notify(f"{len(rows):,} rows exported".replace(",", " "), type="positive")

    for element in (rooms, sensors, period):
        element.on_value_change(lambda: refresh())

    ui.timer(0.2, refresh, once=True)
    ui.timer(5.0, lambda: refresh() if auto.value else None)
