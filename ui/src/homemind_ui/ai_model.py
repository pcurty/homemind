from __future__ import annotations

from datetime import datetime
from typing import Any

from homemind_ui.backstage_model import ANOMALY_LABELS

AI_LABELS = {**ANOMALY_LABELS, "unusual_behaviour": "Unusual behaviour (Isolation Forest)"}
TRUTH_COLOR = "#f472b6"
TP_COLOR = "#34d399"
FP_COLOR = "#f87171"

TRUTH_SQL = (
    "SELECT id, type, room, sensor, start_ts, end_ts FROM truth_events "
    "WHERE start_ts <= %(end)s AND COALESCE(end_ts, %(end)s) >= %(start)s ORDER BY start_ts"
)
ALERTS_SQL = (
    "SELECT id, type, room, sensor, start_ts, COALESCE(detected_ts, start_ts) AS detected_ts, end_ts, score, message "
    "FROM alerts WHERE start_ts <= %(end)s AND COALESCE(end_ts, %(end)s) >= %(start)s ORDER BY detected_ts DESC"
)


def ms(ts: datetime) -> int:
    return int(ts.timestamp() * 1000)


def lanes_for(truths: list[dict[str, Any]], alerts: list[dict[str, Any]]) -> list[str]:
    """Two lanes per room (ground truth above the AI), rooms sorted, empty rooms omitted."""

    rooms = sorted({r["room"] or "house" for r in truths} | {a["room"] or "house" for a in alerts})
    lanes = []

    for room in rooms:
        lanes += [f"{room} · AI", f"{room} · truth"]

    return lanes


def timeline_options(
    truths: list[dict[str, Any]], alerts: list[dict[str, Any]], false_ids: set[str], end: datetime
) -> dict[str, Any]:
    """ECharts options: `lines` segments on a time axis, one lane per room and source; triangles mark detections."""

    lanes = lanes_for(truths, alerts)
    index = {name: i for i, name in enumerate(lanes)}
    end_ms = ms(end)

    def segment(row: dict[str, Any], lane: str, start_key: str = "start_ts") -> dict[str, Any]:
        t0 = ms(row[start_key])
        t1 = ms(row["end_ts"]) if row.get("end_ts") else end_ms
        label = AI_LABELS.get(row["type"], row["type"])
        where = row["room"] or ""

        if row.get("sensor"):
            where += f"/{row['sensor']}"

        return {"coords": [[t0, index[lane]], [max(t1, t0 + 60_000), index[lane]]], "name": f"{label} · {where}"}

    truth_data = [segment(t, f"{t['room'] or 'house'} · truth") for t in truths]
    tp = [segment(a, f"{a['room'] or 'house'} · AI") for a in alerts if a["id"] not in false_ids]
    fp = [segment(a, f"{a['room'] or 'house'} · AI") for a in alerts if a["id"] in false_ids]
    marks = [
        {
            "value": [ms(a["detected_ts"]), index[f"{a['room'] or 'house'} · AI"]],
            "name": f"detected: {AI_LABELS.get(a['type'], a['type'])}",
        }
        for a in alerts
    ]

    def lines(name: str, color: str, data: list[dict[str, Any]]) -> dict[str, Any]:
        return {
            "name": name,
            "type": "lines",
            "coordinateSystem": "cartesian2d",
            "data": data,
            "z": 2,
            "lineStyle": {"color": color, "width": 12, "opacity": 0.9, "cap": "round"},
        }

    return {
        "backgroundColor": "transparent",
        "animation": False,
        "grid": {"left": 130, "right": 24, "top": 30, "bottom": 70},
        "legend": {
            "top": 0,
            "textStyle": {"color": "#e6ebf5"},
            "data": ["Ground truth", "AI alert (correct)", "AI alert (false)", "Detection instant"],
        },
        "tooltip": {
            "trigger": "item",
            "backgroundColor": "#18223a",
            "borderColor": "#24314f",
            "textStyle": {"color": "#e6ebf5"},
        },
        "xAxis": {
            "type": "time",
            "axisLabel": {"color": "#8a97b4"},
            "axisLine": {"lineStyle": {"color": "#24314f"}},
            "splitLine": {"show": True, "lineStyle": {"color": "#1b2540"}},
        },
        "yAxis": {
            "type": "category",
            "data": lanes,
            "axisLabel": {"color": "#a5b4cf"},
            "axisLine": {"lineStyle": {"color": "#24314f"}},
            "splitArea": {"show": True, "areaStyle": {"color": ["#121a2e", "#0f1627"]}},
        },
        "dataZoom": [
            {"type": "inside"},
            {"type": "slider", "height": 22, "bottom": 16, "borderColor": "#24314f", "textStyle": {"color": "#8a97b4"}},
        ],
        "series": [
            lines("Ground truth", TRUTH_COLOR, truth_data),
            lines("AI alert (correct)", TP_COLOR, tp),
            lines("AI alert (false)", FP_COLOR, fp),
            {
                "name": "Detection instant",
                "type": "scatter",
                "symbol": "triangle",
                "symbolSize": 11,
                "z": 3,
                "itemStyle": {"color": "#facc15"},
                "data": marks,
            },
        ],
    }


def score_bars(scores: dict[str, float], thresholds: dict[str, float]) -> dict[str, Any]:
    keys = sorted(scores)
    data = []

    for k in keys:
        s, th = scores[k], thresholds.get(k, 0.7)
        color = FP_COLOR if s >= th else ("#fbbf24" if s >= th - 0.05 else "#38bdf8")

        data.append({"value": s, "itemStyle": {"color": color, "borderRadius": [0, 4, 4, 0]}})

    return {
        "backgroundColor": "transparent",
        "animation": False,
        "grid": {"left": 150, "right": 40, "top": 10, "bottom": 24},
        "tooltip": {
            "trigger": "axis",
            "backgroundColor": "#18223a",
            "borderColor": "#24314f",
            "textStyle": {"color": "#e6ebf5"},
        },
        "xAxis": {
            "type": "value",
            "min": 0.3,
            "max": 1.0,
            "axisLabel": {"color": "#8a97b4"},
            "splitLine": {"lineStyle": {"color": "#24314f", "type": "dashed"}},
        },
        "yAxis": {"type": "category", "data": [k.replace("_", " ") for k in keys], "axisLabel": {"color": "#a5b4cf"}},
        "series": [
            {
                "type": "bar",
                "data": data,
                "barWidth": 12,
                "label": {"show": True, "position": "right", "color": "#e6ebf5", "formatter": "{c}"},
            }
        ],
    }


def pct(value: float | None) -> str:
    return "—" if value is None else f"{value * 100:.0f} %"
