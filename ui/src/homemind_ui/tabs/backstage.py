""" "Behind the scenes" tab — what really travels on the wire.

Phase 1: live MQTT feed, throughput, per-topic statistics, broker status.
Phase 4 adds the animated pipeline, the simulator internal state, ground truth and the control panel.
"""

from __future__ import annotations

import time
from datetime import datetime
from typing import Any

import paho.mqtt.client as mqtt
from nicegui import ui

from homemind_ui import theme
from homemind_ui.mqtt_feed import FeedMessage, MqttFeed, TopicStats, parse_payload

FEED_ROWS = 150  # Rows displayed in the live table (the buffer keeps more).
REFRESH_S = 0.5

FEED_COLUMNS = [
    {"name": "time", "label": "Received", "field": "time", "align": "left", "classes": "mono hm-muted"},
    {"name": "topic", "label": "Topic", "field": "topic", "align": "left"},
    {"name": "payload", "label": "Payload (JSON)", "field": "payload", "align": "left"},
    {"name": "size", "label": "Bytes", "field": "size", "align": "right", "classes": "mono hm-muted"},
]

TOPIC_COLUMNS = [
    {"name": "topic", "label": "Topic", "field": "topic", "align": "left"},
    {"name": "count", "label": "Msgs", "field": "count", "align": "right", "classes": "mono"},
    {"name": "last", "label": "Last value", "field": "last", "align": "right", "classes": "mono"},
    {"name": "age", "label": "Age", "field": "age", "align": "right", "classes": "mono hm-muted"},
]

_TOPIC_SLOT = r"""
<q-td :props="props">
  <span :class="'hm-topic k-' + props.row.kind">{{ props.value }}</span>
  <q-badge v-if="props.row.retained" color="grey-8" class="q-ml-xs" label="retained" />
</q-td>
"""

_PAYLOAD_SLOT = r"""
<q-td :props="props"><span class="hm-payload" :title="props.value">{{ props.value }}</span></q-td>
"""


def matches_filter(topic: str, query: str) -> bool:
    """MQTT wildcard filter (`home/+/temperature`, `home/kitchen/#`) or plain substring."""
    query = query.strip()
    if not query:
        return True
    if "#" in query or "+" in query:
        try:
            return mqtt.topic_matches_sub(query, topic)
        except ValueError:
            return False
    return query.lower() in topic.lower()


def format_value(data: Any, raw: str) -> str:
    """Short human-readable value for a payload: `21.4 °C`, `true`, or the raw text."""
    if isinstance(data, dict) and "value" in data:
        value = data["value"]
        if isinstance(value, bool):
            text = "true" if value else "false"
        elif isinstance(value, float):
            text = f"{value:.2f}".rstrip("0").rstrip(".")
        else:
            text = str(value)
        unit = data.get("unit", "")
        return f"{text} {unit}" if unit and unit != "bool" else text
    return raw if len(raw) <= 24 else raw[:23] + "…"


def _feed_row(m: FeedMessage) -> dict[str, Any]:
    return {
        "seq": m.seq,
        "time": datetime.fromtimestamp(m.received_at).strftime("%H:%M:%S.%f")[:-3],
        "topic": m.topic,
        "kind": theme.topic_kind(m.topic),
        "payload": m.payload,
        "size": m.size,
        "retained": m.retained,
    }


def _topic_row(s: TopicStats, now: float) -> dict[str, Any]:
    _, data = parse_payload(s.last_payload.encode())
    age = max(0.0, now - s.last_seen)
    return {
        "topic": s.topic,
        "kind": theme.topic_kind(s.topic),
        "count": s.count,
        "last": format_value(data, s.last_payload),
        "age": f"{age:.0f}s" if age < 120 else f"{age / 60:.0f}min",
        "retained": False,
    }


def _kpi(label: str, unit: str = "") -> ui.label:
    with ui.card().classes("hm-card p-4 gap-1 min-w-[170px] flex-1"):
        ui.label(label).classes("hm-kpi-label")
        with ui.row().classes("items-baseline gap-1"):
            value = ui.label("—").classes("hm-kpi")
            if unit:
                ui.label(unit).classes("hm-muted text-sm")
    return value


def _throughput_chart() -> ui.echart:
    return ui.echart(
        {
            "backgroundColor": "transparent",
            "animation": False,
            "grid": {"left": 36, "right": 12, "top": 16, "bottom": 24},
            "tooltip": {
                "trigger": "axis",
                "backgroundColor": theme.SURFACE_2,
                "borderColor": theme.BORDER,
                "textStyle": {"color": theme.TEXT},
            },
            "xAxis": {
                "type": "category",
                "data": [],
                "axisLabel": {"color": theme.MUTED, "interval": 14},
                "axisLine": {"lineStyle": {"color": theme.BORDER}},
                "axisTick": {"show": False},
            },
            "yAxis": {
                "type": "value",
                "minInterval": 1,
                "axisLabel": {"color": theme.MUTED},
                "splitLine": {"lineStyle": {"color": theme.BORDER, "type": "dashed"}},
            },
            "series": [
                {
                    "name": "msg/s",
                    "type": "bar",
                    "data": [],
                    "barCategoryGap": "25%",
                    "itemStyle": {"color": theme.PRIMARY, "borderRadius": [3, 3, 0, 0]},
                }
            ],
        }
    ).classes("w-full h-56")


def build(feed: MqttFeed) -> None:
    """Builds the tab content inside the current container."""
    buffer = feed.buffer
    state = {"paused": False, "filter": "", "last_seq": -1, "last_filter": None}

    # --- KPIs -------------------------------------------------------------------------------------
    with ui.row().classes("w-full gap-4 flex-wrap"):
        kpi_rate = _kpi("Throughput", "msg/s")
        kpi_bw = _kpi("Bandwidth", "kB/s")
        kpi_total = _kpi("Messages received")
        kpi_topics = _kpi("Active topics")
        with ui.card().classes("hm-card p-4 gap-1 min-w-[220px] flex-1"):
            ui.label("Broker").classes("hm-kpi-label")
            with ui.row().classes("items-center gap-2 no-wrap"):
                broker_dot = ui.html('<span class="hm-dot down"></span>', sanitize=False)
                broker_label = ui.label(feed.endpoint).classes("mono text-base")
            broker_status = ui.label("connecting…").classes("hm-muted text-xs")

    # --- Throughput chart + topics -----------------------------------------------------------------
    with ui.row().classes("w-full gap-4 no-wrap max-lg:flex-wrap"):
        with ui.card().classes("hm-card p-4 flex-[3] min-w-[320px]"):
            with ui.row().classes("w-full items-center justify-between"):
                ui.label("Messages per second — last 60 s").classes("hm-section-title")
                ui.label("devices-sim → Mosquitto → UI").classes("hm-muted text-xs mono")
            chart = _throughput_chart()
        with ui.card().classes("hm-card p-4 flex-[2] min-w-[320px]"):
            ui.label("Topics").classes("hm-section-title")
            topics_table = ui.table(
                columns=TOPIC_COLUMNS, rows=[], row_key="topic", pagination=0, pagination_controls=False
            )
            topics_table.classes("hm-table w-full h-56").props("dense flat virtual-scroll")
            topics_table.add_slot("body-cell-topic", _TOPIC_SLOT)

    # --- Live feed ---------------------------------------------------------------------------------
    with ui.card().classes("hm-card p-4 w-full gap-3"):
        with ui.row().classes("w-full items-center gap-3"):
            ui.html('<span class="hm-dot live"></span>', sanitize=False)
            ui.label("Live MQTT feed").classes("hm-section-title")
            ui.label(f"subscribed to {', '.join(feed.topics)}").classes("hm-muted text-xs mono")
            ui.space()
            ui.input(
                placeholder="filter: kitchen, home/+/motion…", on_change=lambda e: state.update(filter=e.value or "")
            ).props("dense outlined clearable dark").classes("w-72 mono")
            ui.switch("Pause", on_change=lambda e: state.update(paused=e.value)).props("dense color=warning")
            ui.button(icon="delete_sweep", on_click=lambda: (buffer.clear(), state.update(last_seq=-1))).props(
                "flat round dense"
            ).tooltip("Clear the feed")
        feed_table = ui.table(columns=FEED_COLUMNS, rows=[], row_key="seq", pagination=0, pagination_controls=False)
        feed_table.classes("hm-table w-full").props("dense flat").style("max-height: 520px")
        feed_table.add_slot("body-cell-topic", _TOPIC_SLOT)
        feed_table.add_slot("body-cell-payload", _PAYLOAD_SLOT)

    # --- Periodic refresh --------------------------------------------------------------------------
    def refresh() -> None:
        now = time.time()
        rate, bw = buffer.rate(5)
        kpi_rate.set_text(f"{rate:.1f}")
        kpi_bw.set_text(f"{bw / 1000:.2f}")
        kpi_total.set_text(f"{buffer.total_messages:,}".replace(",", " "))
        topics = buffer.topics()
        kpi_topics.set_text(str(len(topics)))

        broker_dot.set_content(f'<span class="hm-dot {"live" if feed.connected else "down"}"></span>')
        broker_label.set_text(feed.endpoint)
        broker_status.set_text("connected" if feed.connected else f"disconnected — {feed.last_error or 'retrying'}")

        series = buffer.throughput(60)
        chart.options["xAxis"]["data"] = [datetime.fromtimestamp(s).strftime("%H:%M:%S") for s, _, _ in series]
        chart.options["series"][0]["data"] = [m for _, m, _ in series]
        chart.update()

        topics_table.update_rows([_topic_row(s, now) for s in topics])

        if state["paused"]:
            return
        latest = buffer.latest(buffer.capacity)
        top_seq = latest[0].seq if latest else 0
        if top_seq == state["last_seq"] and state["filter"] == state["last_filter"]:
            return
        state["last_seq"], state["last_filter"] = top_seq, state["filter"]
        rows = [_feed_row(m) for m in latest if matches_filter(m.topic, state["filter"])][:FEED_ROWS]
        feed_table.update_rows(rows)

    ui.timer(REFRESH_S, refresh)
