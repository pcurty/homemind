from __future__ import annotations

import time
from datetime import UTC, datetime
from typing import Any, ClassVar

import paho.mqtt.client as mqtt
from nicegui import ui

from homemind_ui import theme
from homemind_ui.backstage_model import (
    ACK_TOPIC,
    ANOMALY_LABELS,
    CMD_TOPIC,
    STATE_TOPIC,
    TRUTH_TOPIC,
    DbStats,
    flow_seconds,
    inject_command,
    inject_targets,
    pipeline_snapshot,
)
from homemind_ui.db import Database
from homemind_ui.house_state import HOUSE_TZ
from homemind_ui.mqtt_feed import FeedMessage, MqttFeed, TopicStats, parse_payload

FEED_ROWS = 150  # Rows displayed in the live table (the buffer keeps more).
REFRESH_S = 1.0
DB_REFRESH_S = 10.0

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

_CSS = """
.hm-pipe { display: flex; align-items: stretch; width: 100%; overflow-x: auto; padding: 4px 0; }
.hm-node { flex: 0 0 172px; background: #18223a; border: 1px solid #24314f; border-radius: 14px; padding: 12px 14px;
  transition: border-color .4s, opacity .4s; }
.hm-node.up { border-color: #34d39980; box-shadow: 0 0 0 1px #34d39922 inset; }
.hm-node.down { opacity: .5; border-style: dashed; }
.hm-node-title { font-weight: 650; font-size: .95rem; }
.hm-tech { display: inline-block; width: fit-content; font-size: .66rem; padding: 1px 7px; border-radius: 999px;
  border: 1px solid currentColor; }
.hm-tech.cpp { color: #fb923c; } .hm-tech.py { color: #38bdf8; } .hm-tech.infra { color: #a5b4cf; }
.hm-node-line { font-family: 'JetBrains Mono', monospace; font-size: .74rem; color: #a5b4cf; }
.hm-edge { flex: 1 1 70px; min-width: 70px; display: flex; flex-direction: column; justify-content: center;
  align-items: center; gap: 5px; padding: 0 6px; }
.hm-edge-label { font-family: 'JetBrains Mono', monospace; font-size: .68rem; color: #8a97b4; white-space: nowrap; }
.hm-flow { position: relative; width: 100%; height: 4px; border-radius: 2px;
  background: repeating-linear-gradient(90deg, #38bdf8 0 9px, transparent 9px 18px); background-size: 18px 4px;
  animation: hm-flow 1s linear infinite; }
.hm-flow::after { content: ''; position: absolute; right: -2px; top: -4px; border-left: 8px solid #38bdf8;
  border-top: 6px solid transparent; border-bottom: 6px solid transparent; }
.hm-flow.idle { background: #24314f; animation: none; }
.hm-flow.idle::after { border-left-color: #24314f; }
@keyframes hm-flow { from { background-position: 0 0; } to { background-position: 18px 0; } }
.hm-state-table { width: 100%; border-collapse: collapse; font-size: .8rem; }
.hm-state-table th { text-align: left; font-weight: 500; color: #8a97b4; font-size: .68rem; text-transform: uppercase;
  letter-spacing: .06em; padding: 4px 6px; border-bottom: 1px solid #24314f; }
.hm-state-table td { padding: 5px 6px; border-bottom: 1px solid #1b2540; font-variant-numeric: tabular-nums; }
.hm-truth { border: 1px dashed #f472b6aa; border-radius: 12px; padding: 10px 12px; background: #f472b60d; }
.hm-pill { display: inline-block; padding: 1px 8px; border-radius: 999px; font-size: .72rem; margin: 2px 4px 2px 0;
  border: 1px solid #2a3756; color: #8a97b4; }
.hm-pill.on { color: #34d399; border-color: #34d39966; background: #34d3991a; }
.hm-pill.bad { color: #f87171; border-color: #f8717166; background: #f871711a; }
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

    if isinstance(data, dict):
        return "{…}"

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


def _sim_time(iso: str | None) -> str:
    if not iso:
        return "—"

    return datetime.fromisoformat(iso).astimezone(HOUSE_TZ).strftime("%a %d %b %H:%M")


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
    ).classes("w-full h-52")


class Pipeline:
    """Animated diagram devices-sim → Mosquitto → gateway → TimescaleDB → ai → ui, updated in place."""

    TECH_CLASS: ClassVar[dict[str, str]] = {"C++": "cpp", "Python": "py", "Python · NiceGUI": "py"}

    def __init__(self) -> None:
        self.nodes: dict[str, tuple[ui.element, list[ui.label]]] = {}
        self.edges: list[tuple[ui.element, ui.label, ui.label]] = []
        self.container = ui.element("div").classes("hm-pipe")

    def update(self, nodes: list, edges: list) -> None:
        if not self.nodes:
            with self.container:
                for i, n in enumerate(nodes):
                    with ui.element("div").classes("hm-node") as box:
                        with ui.row().classes("items-center gap-2 no-wrap"):
                            ui.icon(n.icon, size="20px").classes("text-primary")
                            ui.label(n.title).classes("hm-node-title")
                        ui.label(n.tech).classes(f"hm-tech {self.TECH_CLASS.get(n.tech, 'infra')} mt-1")

                        lines = [ui.label("").classes("hm-node-line mt-1") for _ in n.lines]

                    self.nodes[n.key] = (box, lines)

                    if i < len(edges):
                        with ui.element("div").classes("hm-edge"):
                            top = ui.label("").classes("hm-edge-label")
                            flow = ui.element("div").classes("hm-flow idle")
                            bottom = ui.label("").classes("hm-edge-label")
                        self.edges.append((flow, top, bottom))

        for n in nodes:
            box, lines = self.nodes[n.key]

            box.classes(remove="up down", add="up" if n.up else ("down" if n.up is False else ""))
            for label, text in zip(lines, n.lines, strict=False):
                label.set_text(text)

        for (flow, top, bottom), e in zip(self.edges, edges, strict=False):
            top.set_text(e.top)
            bottom.set_text(e.bottom)
            if e.rate > 0:
                flow.classes(remove="idle").style(f"animation-duration: {flow_seconds(e.rate)}s")
            else:
                flow.classes(add="idle")


def build(feed: MqttFeed, db: Database) -> None:
    ui.add_css(_CSS)

    buffer = feed.buffer
    page = {
        "sim_paused": False,
        "feed_paused": False,
        "filter": "",
        "last_seq": -1,
        "last_filter": None,
        "reveal": False,
        "sent_at": 0.0,
        "ack_seq": max((m.seq for m in buffer.events(ACK_TOPIC)), default=0),
        "catalog": {},
        "syncing": False,
    }
    db_stats = DbStats()
    db_next = {"at": 0.0}

    def send(command: dict[str, Any]) -> None:
        if feed.publish(CMD_TOPIC, command):
            page["sent_at"] = time.time()
        else:
            ui.notify("Not connected to the broker", type="negative")

    # --- Pipeline ----------------------------------------------------------------------------------
    with ui.card().classes("hm-card p-4 w-full gap-2"):
        with ui.row().classes("w-full items-center"):
            ui.label("Data pipeline").classes("hm-section-title")
            ui.space()
            ui.label("each component reports its own counters over MQTT · dashes move with the throughput").classes(
                "hm-muted text-xs"
            )

        pipeline = Pipeline()

    # --- Control panel + simulator state ------------------------------------------------------------
    with ui.row().classes("w-full gap-4 no-wrap max-lg:flex-wrap items-stretch"):
        with ui.card().classes("hm-card p-4 flex-[2] min-w-[340px] gap-3"):
            ui.label("Control panel").classes("hm-section-title")
            with ui.row().classes("items-center gap-2"):
                ui.label("Speed").classes("hm-muted text-sm w-20")

                speed_buttons = {
                    s: ui.button(f"x{s}", on_click=lambda s=s: send({"cmd": "speed", "value": s}))
                    .props("dense outline")
                    .classes("px-3")
                    for s in (1, 60, 600)
                }
                pause_btn = ui.button(
                    "Pause", icon="pause", on_click=lambda: send({"cmd": "resume" if page["sim_paused"] else "pause"})
                ).props("dense flat color=warning")
            with ui.row().classes("items-center gap-2"):
                ui.label("Seed").classes("hm-muted text-sm w-20")

                seed_input = ui.number(value=42, format="%d", min=0).props("dense outlined dark").classes("w-28")

                ui.button(
                    "Restart world",
                    icon="restart_alt",
                    on_click=lambda: send({"cmd": "seed", "value": int(seed_input.value or 0)}),
                ).props("dense flat")

            random_switch = ui.switch(
                "Random anomalies",
                on_change=lambda e: (
                    None if page["syncing"] else send({"cmd": "random_anomalies", "value": bool(e.value)})
                ),
            ).props("dense")

            ui.separator().classes("opacity-30")
            ui.label("Inject an anomaly").classes("hm-muted text-sm")
            with ui.row().classes("items-center gap-2 flex-wrap"):
                anomaly = (
                    ui.select(ANOMALY_LABELS, value="window_open", label="Type")
                    .props("dense outlined dark")
                    .classes("w-56")
                )
                target = ui.select([], label="Target").props("dense outlined dark").classes("w-64")
                duration = (
                    ui.number(label="Minutes (0 = auto)", value=0, min=0, max=1440)
                    .props("dense outlined dark")
                    .classes("w-36")
                )
            with ui.row().classes("gap-2"):
                ui.button(
                    "Inject",
                    icon="bolt",
                    on_click=lambda: send(inject_command(anomaly.value, target.value, duration.value)),
                ).props("unelevated color=negative")
                ui.button("End all anomalies", icon="healing", on_click=lambda: send({"cmd": "clear"})).props("flat")

        with ui.card().classes("hm-card p-4 flex-[3] min-w-[380px] gap-2"):
            with ui.row().classes("w-full items-center"):
                ui.label("Simulator internal state").classes("hm-section-title")
                ui.space()
                ui.switch("Reveal ground truth", on_change=lambda e: page.update(reveal=e.value)).props(
                    "dense color=pink"
                )

            state_header = ui.html("", sanitize=False).classes("text-sm")
            state_table = ui.html("", sanitize=False).classes("w-full")
            truth_box = ui.html("", sanitize=False).classes("w-full")

    def update_targets() -> None:
        options = inject_targets(anomaly.value, page["catalog"])

        target.set_options(
            options, value=target.value if target.value in options else (options[0] if options else None)
        )
        target.set_visibility(bool(options))

    anomaly.on_value_change(update_targets)

    # --- KPIs, throughput, topics ------------------------------------------------------------------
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

    with ui.row().classes("w-full gap-4 no-wrap max-lg:flex-wrap"):
        with ui.card().classes("hm-card p-4 flex-[3] min-w-[320px]"):
            with ui.row().classes("w-full items-center justify-between"):
                ui.label("Messages per second — last 60 s").classes("hm-section-title")
                ui.label("all topics seen by the UI").classes("hm-muted text-xs mono")

            chart = _throughput_chart()
        with ui.card().classes("hm-card p-4 flex-[2] min-w-[320px]"):
            ui.label("Topics").classes("hm-section-title")

            topics_table = ui.table(
                columns=TOPIC_COLUMNS, rows=[], row_key="topic", pagination=0, pagination_controls=False
            )

            topics_table.classes("hm-table w-full h-52").props("dense flat virtual-scroll")
            topics_table.add_slot("body-cell-topic", _TOPIC_SLOT)

    # --- Live feed ---------------------------------------------------------------------------------
    with ui.card().classes("hm-card p-4 w-full gap-3"):
        with ui.row().classes("w-full items-center gap-3"):
            ui.html('<span class="hm-dot live"></span>', sanitize=False)
            ui.label("Live MQTT feed").classes("hm-section-title")
            ui.label(f"subscribed to {', '.join(feed.topics)}").classes("hm-muted text-xs mono")
            ui.space()
            ui.input(
                placeholder="filter: kitchen, home/+/motion…", on_change=lambda e: page.update(filter=e.value or "")
            ).props("dense outlined clearable dark").classes("w-72 mono")
            ui.switch("Pause", on_change=lambda e: page.update(feed_paused=e.value)).props("dense color=warning")
            ui.button(icon="delete_sweep", on_click=lambda: (buffer.clear(), page.update(last_seq=-1))).props(
                "flat round dense"
            ).tooltip("Clear the feed")

        feed_table = ui.table(columns=FEED_COLUMNS, rows=[], row_key="seq", pagination=0, pagination_controls=False)

        feed_table.classes("hm-table w-full").props("dense flat").style("max-height: 480px")
        feed_table.add_slot("body-cell-topic", _TOPIC_SLOT)
        feed_table.add_slot("body-cell-payload", _PAYLOAD_SLOT)

    def render_state(state: dict[str, Any]) -> None:
        occ = state.get("occupant", {})
        app = state.get("appliances", {})
        reveal = page["reveal"]
        where = occ.get("room") or "outside"
        pills = "".join(
            f'<span class="hm-pill {"on" if app.get(k) else ""}">{k}</span>'
            for k in ("fridge", "oven", "hob", "kettle", "tv", "lights")
        )

        state_header.set_content(
            f'<div class="mb-1"><b>{_sim_time(state.get("sim_ts"))}</b> · seed {state.get("seed", "—")} · '
            f'weather <span class="mono">{state.get("weather_source", "—")}</span> · '
            f"{state.get('power_w', 0):.0f} W</div>"
            f'<div class="mb-1">Occupant: <b>{occ.get("activity", "—").replace("_", " ")}</b> '
            f"({occ.get('phase', '—')}, {where}{', asleep' if occ.get('asleep') else ''}) · "
            f"alarm <b>{'armed' if state.get('alarm_armed') else 'off'}</b> · "
            f"door <b>{'open' if state.get('door_open') else 'closed'}</b></div><div>{pills}</div>"
        )

        rows = "".join(
            f"<tr><td>{r['id'].replace('_', ' ')}</td><td>{r['temperature_c']:.2f} °C</td>"
            f"<td>{r['setpoint_c']:.1f} °C</td><td>{'<b style=color:#fb923c>on</b>' if r['heater_on'] else 'off'}</td>"
            f"<td>{r['humidity_pct']:.0f} %</td>"
            f"<td>{('<b style=color:#f472b6>open</b>' if r['window_open'] else 'closed') if reveal else '—'}</td></tr>"
            for r in state.get("rooms", [])
        )

        state_table.set_content(
            '<table class="hm-state-table"><tr><th>Room</th><th>True temp.</th><th>Setpoint</th><th>Heater</th>'
            f"<th>Humidity</th><th>Window</th></tr>{rows}</table>"
        )
        if not reveal:
            truth_box.set_content(
                '<div class="hm-muted text-xs mt-1">Ground truth hidden: the AI never sees it either. '
                "Reveal it to compare with the detections.</div>"
            )

            return

        active = state.get("anomalies", [])
        items = (
            "".join(
                f'<div class="mono text-xs">● <b>{ANOMALY_LABELS.get(a["type"], a["type"])}</b> · '
                f"{a.get('room') or ''}{'/' + a['sensor'] if a.get('sensor') else ''} · "
                f"since {_sim_time(a.get('start')) if a.get('start') else 'pending'}</div>"
                for a in active
            )
            or '<div class="hm-muted text-xs">no anomaly in progress</div>'
        )
        intruder = state.get("intruder", {})
        extra = ""

        if intruder.get("active"):
            extra += f'<div class="text-xs" style="color:#f87171">intruder in {intruder.get("room")}</div>'

        if app.get("fridge_failed"):
            extra += '<div class="text-xs" style="color:#f87171">fridge compressor dead</div>'

        recent = "".join(
            f'<div class="mono text-xs hm-muted">{_sim_time(e.data.get("end") or e.data.get("start"))} · '
            f"{e.data.get('status')} · {ANOMALY_LABELS.get(e.data.get('type'), e.data.get('type'))} · "
            f"{e.data.get('room') or ''}</div>"
            for e in reversed(buffer.events(TRUTH_TOPIC)[-6:])
            if isinstance(e.data, dict)
        )

        truth_box.set_content(
            f'<div class="hm-truth mt-1"><div class="text-xs" style="color:#f472b6">GROUND TRUTH · '
            f"random anomalies {'on' if state.get('random_anomalies') else 'off'}</div>{items}{extra}"
            f'<div class="mt-2">{recent}</div></div>'
        )

    async def refresh() -> None:
        now = time.time()

        if now >= db_next["at"]:
            db_next["at"] = now + DB_REFRESH_S
            t0 = time.perf_counter()
            rows = await db.row_count()
            db_stats.rows, db_stats.ok = rows, rows is not None
            db_stats.query_ms = (time.perf_counter() - t0) * 1000 if rows is not None else None

        nodes, edges = pipeline_snapshot(buffer, db_stats, feed.connected, now)

        pipeline.update(nodes, edges)

        state = buffer.last_data(STATE_TOPIC)

        if isinstance(state, dict):
            page["sim_paused"] = bool(state.get("paused"))

            pause_btn.set_text("Resume" if page["sim_paused"] else "Pause")
            pause_btn.props(f"icon={'play_arrow' if page['sim_paused'] else 'pause'}")
            for s, button in speed_buttons.items():
                button.props(remove="outline unelevated", add="unelevated" if state.get("speed") == s else "outline")

            page["syncing"] = True

            random_switch.set_value(bool(state.get("random_anomalies")))

            page["syncing"] = False

            if state.get("catalog") != page["catalog"]:
                page["catalog"] = state.get("catalog", {})

                update_targets()

            render_state(state)

        for ack in buffer.events(ACK_TOPIC, page["ack_seq"]):
            page["ack_seq"] = ack.seq

            if isinstance(ack.data, dict) and ack.received_at - page["sent_at"] < 10:
                ui.notify(ack.data.get("message", ""), type="positive" if ack.data.get("ok") else "negative")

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
        chart.options["xAxis"]["data"] = [
            datetime.fromtimestamp(s, tz=UTC).astimezone().strftime("%H:%M:%S") for s, _, _ in series
        ]
        chart.options["series"][0]["data"] = [m for _, m, _ in series]

        chart.update()
        topics_table.update_rows([_topic_row(s, now) for s in topics])

        if page["feed_paused"]:
            return

        latest = buffer.latest(buffer.capacity)
        top_seq = latest[0].seq if latest else 0

        if top_seq == page["last_seq"] and page["filter"] == page["last_filter"]:
            return

        page["last_seq"], page["last_filter"] = top_seq, page["filter"]
        rows = [_feed_row(m) for m in latest if matches_filter(m.topic, page["filter"])][:FEED_ROWS]

        feed_table.update_rows(rows)

    ui.timer(REFRESH_S, refresh)
