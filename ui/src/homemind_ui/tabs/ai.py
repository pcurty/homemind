from __future__ import annotations

import time
from datetime import UTC, datetime, timedelta
from typing import Any

from nicegui import ui

from homemind_ui.ai_model import AI_LABELS, ALERTS_SQL, TRUTH_SQL, pct, score_bars, timeline_options
from homemind_ui.db import Database
from homemind_ui.house_state import HOUSE_TZ
from homemind_ui.mqtt_feed import MqttFeed

PERIODS = {"Last 6 h": 6, "Last 24 h": 24, "Last 3 days": 72, "Last 7 days": 168}
METRICS_TOPIC = "home/_ai/metrics"
SCORES_TOPIC = "home/_ai/scores"
STATS_TOPIC = "home/_ai/stats"

TYPE_COLUMNS = [
    {"name": "type", "label": "Anomaly type", "field": "type", "align": "left"},
    {"name": "truth", "label": "Injected", "field": "truth", "align": "right"},
    {"name": "detected", "label": "Detected", "field": "detected", "align": "right"},
    {"name": "alerts", "label": "Alerts", "field": "alerts", "align": "right"},
    {"name": "true_alerts", "label": "Correct alerts", "field": "true_alerts", "align": "right"},
    {"name": "delay", "label": "Mean delay", "field": "delay", "align": "right", "classes": "mono"},
]
ALERT_COLUMNS = [
    {"name": "detected", "label": "Detected (sim.)", "field": "detected", "align": "left", "classes": "mono"},
    {"name": "type", "label": "Type", "field": "type", "align": "left"},
    {"name": "where", "label": "Where", "field": "where", "align": "left"},
    {"name": "score", "label": "Score", "field": "score", "align": "right", "classes": "mono"},
    {"name": "verdict", "label": "Vs truth", "field": "verdict", "align": "left"},
    {"name": "message", "label": "Explanation", "field": "message", "align": "left"},
]
_VERDICT_SLOT = r"""
<q-td :props="props">
  <q-badge :color="props.value === 'correct' ? 'positive' : (props.value === 'false alarm' ? 'negative' : 'grey-7')"
           :label="props.value" />
</q-td>
"""
_MESSAGE_SLOT = (
    r"""<q-td :props="props"><div style="white-space: normal; max-width: 620px">{{ props.value }}</div></q-td>"""
)


def _metric(label: str, hint: str) -> tuple[ui.label, ui.label]:
    with ui.card().classes("hm-card p-4 gap-1 flex-1 min-w-[160px]"):
        ui.label(label).classes("hm-kpi-label")

        value = ui.label("—").classes("hm-kpi")
        note = ui.label(hint).classes("hm-muted text-xs")

    return value, note


def build(feed: MqttFeed, db: Database) -> None:
    buffer = feed.buffer
    busy = {"timeline": False}

    with ui.row().classes("w-full gap-4 flex-wrap"):
        precision, precision_note = _metric("Precision", "alerts that matched a real anomaly")
        recall, recall_note = _metric("Recall", "anomalies detected by at least one alert")
        f1, _ = _metric("F1 score", "harmonic mean")
        delay, _ = _metric("Mean detection delay", "simulated minutes after the start")
        accuracy, _ = _metric("Classification", "detections with the exact anomaly type")

    status = ui.label("waiting for the AI service…").classes("hm-muted text-xs mono")

    with ui.card().classes("hm-card p-4 w-full gap-2"):
        with ui.row().classes("w-full items-center"):
            ui.label("Detections vs ground truth").classes("hm-section-title")
            ui.space()

            period = (
                ui.select(
                    list(PERIODS),
                    value="Last 24 h",
                    label="Period (simulated time)",
                    on_change=lambda: refresh_timeline(),
                )
                .props("dense outlined dark")
                .classes("w-48")
            )

        timeline = ui.echart(timeline_options([], [], set(), datetime.now(UTC))).classes("w-full h-[420px]")

        ui.label(
            "Pink = injected anomaly (ground truth, never seen by the AI) · green = AI alert matching it · "
            "red = false alarm · yellow triangle = instant of detection. Drag or scroll to zoom."
        ).classes("hm-muted text-xs")

    with ui.row().classes("w-full gap-4 no-wrap max-lg:flex-wrap items-stretch"):
        with ui.card().classes("hm-card p-4 flex-[2] min-w-[340px] gap-1"):
            ui.label("Anomaly score per sensor (Isolation Forest)").classes("hm-section-title")

            model_note = ui.label("model not trained yet (needs one simulated day of history)").classes(
                "hm-muted text-xs"
            )
            scores_chart = ui.echart(score_bars({}, {})).classes("w-full h-72")

            ui.label(
                "0.5 ≈ ordinary behaviour, → 1 = isolated in few random splits. Red = above the sensor's "
                "learned threshold."
            ).classes("hm-muted text-xs")
        with ui.card().classes("hm-card p-4 flex-[3] min-w-[380px] gap-1"):
            ui.label("Results per anomaly type").classes("hm-section-title")

            type_table = (
                ui.table(columns=TYPE_COLUMNS, rows=[], row_key="type", pagination=0, pagination_controls=False)
                .classes("hm-table w-full")
                .props("dense flat")
            )

    with ui.card().classes("hm-card p-4 w-full gap-2"):
        ui.label("Alerts").classes("hm-section-title")

        alerts_table = ui.table(columns=ALERT_COLUMNS, rows=[], row_key="id", pagination=10)

        alerts_table.classes("hm-table w-full").props("dense flat")
        alerts_table.add_slot("body-cell-verdict", _VERDICT_SLOT)
        alerts_table.add_slot("body-cell-message", _MESSAGE_SLOT)

    def refresh_live() -> None:
        metrics = buffer.last_data(METRICS_TOPIC)

        if isinstance(metrics, dict):
            precision.set_text(pct(metrics.get("precision")))
            precision_note.set_text(
                f"{metrics.get('tp_alerts', 0)} correct / "
                f"{metrics.get('tp_alerts', 0) + metrics.get('fp_alerts', 0)} alerts"
            )
            recall.set_text(pct(metrics.get("recall")))
            recall_note.set_text(
                f"{metrics.get('detected_truth', 0)} detected / "
                f"{metrics.get('detected_truth', 0) + metrics.get('missed_truth', 0)} anomalies"
            )
            f1.set_text(pct(metrics.get("f1")))

            d = metrics.get("mean_delay_min")

            delay.set_text("—" if d is None else f"{d:.0f} min")
            accuracy.set_text(pct(metrics.get("classification_accuracy")))

            rows = []

            for t, v in metrics.get("per_type", {}).items():
                md = v.get("mean_delay_min")

                rows.append(
                    {
                        "type": AI_LABELS.get(t, t),
                        "truth": v["truth"],
                        "detected": v["detected"],
                        "alerts": v["alerts"],
                        "true_alerts": v["true_alerts"],
                        "delay": "—" if md is None else f"{md:.0f} min",
                    }
                )

            type_table.update_rows(rows)

        stats = next((s for s in buffer.topics() if s.topic == STATS_TOPIC), None)
        alive = stats is not None and time.time() - stats.last_seen < 5
        window = metrics.get("window_h") if isinstance(metrics, dict) else None

        status.set_text(
            ("AI service online" if alive else "AI service offline")
            + (
                f" · evaluated over the last {window / 24:.0f} simulated days, at {metrics.get('computed_at', '')}"
                if window
                else ""
            )
        )

        scores = buffer.last_data(SCORES_TOPIC)

        if isinstance(scores, dict) and scores.get("scores"):
            scores_chart.options.clear()
            scores_chart.options.update(score_bars(scores["scores"], scores.get("thresholds", {})))
            scores_chart.update()

            model = scores.get("model", {})

            model_note.set_text(
                f"{len(model.get('sensors', {}))} models · retrained every 6 simulated hours · "
                f"last training {model.get('trained_at') or '—'}"
            )

    async def refresh_timeline() -> None:
        if busy["timeline"]:
            return

        busy["timeline"] = True

        try:
            end = await db.sim_now()

            if end is None:
                return

            params = {"start": end - timedelta(hours=PERIODS[period.value]), "end": end}
            truths = await db.fetch(TRUTH_SQL, params) or []
            alerts = await db.fetch(ALERTS_SQL, params) or []
            metrics = buffer.last_data(METRICS_TOPIC)
            false_ids = set(metrics.get("false_alerts", [])) if isinstance(metrics, dict) else set()

            timeline.options.clear()
            timeline.options.update(timeline_options(truths, alerts, false_ids, end))
            timeline.update()
            alerts_table.update_rows([_alert_row(a, false_ids, metrics) for a in alerts])
        finally:
            busy["timeline"] = False

    ui.timer(1.0, refresh_live)
    ui.timer(0.3, refresh_timeline, once=True)
    ui.timer(5.0, refresh_timeline)


def _alert_row(a: dict[str, Any], false_ids: set[str], metrics: Any) -> dict[str, Any]:
    evaluated = isinstance(metrics, dict) and any(a["id"] in ids for ids in metrics.get("matches", {}).values())
    verdict = "false alarm" if a["id"] in false_ids else ("correct" if evaluated else "pending")
    where = (a["room"] or "").replace("_", " ") + (f" / {a['sensor']}" if a.get("sensor") else "")

    return {
        "id": a["id"],
        "detected": a["detected_ts"].astimezone(HOUSE_TZ).strftime("%a %H:%M"),
        "type": AI_LABELS.get(a["type"], a["type"]),
        "where": where,
        "score": f"{a['score']:.2f}" if a.get("score") is not None else "—",
        "verdict": verdict,
        "message": a.get("message") or "",
    }
