from __future__ import annotations

from nicegui import ui

from homemind_ui import theme
from homemind_ui.ai_model import AI_LABELS
from homemind_ui.house_state import HouseSnapshot, RoomView, build_snapshot, sparkline_svg, temperature_color
from homemind_ui.mqtt_feed import OPEN_ALERTS_TOPIC, MqttFeed

# Floor plan as CSS grid areas; rooms not listed here are appended below the plan.
PLAN_AREAS = '"living_room living_room kitchen" "living_room living_room entrance" "bedroom bedroom entrance"'
PLAN_ROOMS = ("living_room", "kitchen", "bedroom", "entrance")

_CSS = """
.hm-plan { display: grid; grid-template-columns: 1fr 1fr 1fr; grid-template-rows: 190px 190px 190px;
  gap: 6px; padding: 6px; border-radius: 18px; background: #070b16; border: 2px solid #2a3756; width: 100%; }
.hm-room { position: relative; border-radius: 12px; padding: 14px 16px; overflow: hidden;
  border: 1px solid #24314f; transition: background .6s ease; }
.hm-room-name { font-size: .78rem; letter-spacing: .08em; text-transform: uppercase; color: #a5b4cf; }
.hm-room-temp { font-size: 2.3rem; font-weight: 650; font-variant-numeric: tabular-nums; line-height: 1.1; }
.hm-chip { display: inline-flex; align-items: center; gap: 4px; padding: 2px 9px; border-radius: 999px;
  font-size: .72rem; border: 1px solid #2a3756; color: #8a97b4; }
.hm-chip.on-heat { color: #fb923c; border-color: #fb923c66; background: #fb923c1a; }
.hm-chip.on-motion { color: #34d399; border-color: #34d39966; background: #34d3991a; }
.hm-chip.on-door { color: #facc15; border-color: #facc1566; background: #facc151a; }
.hm-chip.on-alarm { color: #a78bfa; border-color: #a78bfa66; background: #a78bfa1a; }
.hm-chip.on-alert { color: #fecaca; border-color: #f87171; background: #f8717133; font-weight: 600; }
.hm-room.alerting { border-color: #f87171; box-shadow: 0 0 0 2px #f8717155, 0 0 24px #f8717133; }
.hm-alert-banner { border: 1px solid #f87171; background: #f871711a; border-radius: 12px; padding: 8px 14px; }
.hm-chip .material-icons { font-size: 15px; }
.hm-spark { position: absolute; right: 12px; bottom: 10px; opacity: .85; }
.hm-presence { position: absolute; top: 14px; right: 14px; width: 12px; height: 12px; border-radius: 50%;
  background: #1f2a44; }
.hm-presence.on { background: #34d399; box-shadow: 0 0 0 0 rgba(52,211,153,.7); animation: hm-pulse 1.6s infinite; }
.hm-clock { font-size: 2.2rem; font-weight: 650; font-variant-numeric: tabular-nums; }
"""


def _chip(icon: str, text: str, on: bool, kind: str) -> str:
    return f'<span class="hm-chip {"on-" + kind if on else ""}"><i class="material-icons">{icon}</i>{text}</span>'


def _humidity(value: float | None, suffix: str = "") -> str:
    if value is None:
        return ""

    return (
        '<span class="inline-flex items-center gap-1"><i class="material-icons" style="font-size:15px">water_drop</i>'
        f"{value:.0f} %{suffix}</span>"
    )


class RoomTile:
    """One room of the floor plan; created once, then updated in place."""

    def __init__(self, room_id: str, area: bool) -> None:
        self.room_id = room_id
        style = f"grid-area: {room_id}" if area else "min-height: 170px"

        with ui.element("div").classes("hm-room").style(style) as self.box:
            self.presence = ui.element("div").classes("hm-presence")
            self.name = ui.label(room_id.replace("_", " ")).classes("hm-room-name")
            self.temp = ui.label("—").classes("hm-room-temp")
            self.humidity = ui.html("", sanitize=False).classes("hm-muted text-sm")
            self.chips = ui.html("", sanitize=False).classes("mt-2 flex gap-2 flex-wrap")
            self.spark = ui.html("", sanitize=False).classes("hm-spark")

    def update(self, room: RoomView | None, alerts: list[dict] | None = None) -> None:
        if room is None:
            return

        alerts = alerts or []

        self.box.classes(add="alerting" if alerts else "", remove="" if alerts else "alerting")

        color = temperature_color(room.temperature)

        self.box.style(f"background: linear-gradient(160deg, {color}2e 0%, #121a2e 70%)")
        self.temp.set_text(f"{room.temperature:.1f} °C" if room.temperature is not None else "—")
        self.temp.style(f"color: {color}")
        self.humidity.set_content(_humidity(room.humidity))
        self.presence.classes(add="on" if room.motion else "", remove="" if room.motion else "on")

        chips = [_chip("warning", AI_LABELS.get(a["type"], a["type"]), True, "alert") for a in alerts]

        if room.heater is not None:
            chips.append(
                _chip("local_fire_department", "heating" if room.heater else "heater off", room.heater, "heat")
            )

        if room.motion is not None:
            chips.append(_chip("directions_walk", "motion" if room.motion else "no motion", room.motion, "motion"))

        if room.door is not None:
            chips.append(_chip("door_front", "door open" if room.door else "door closed", room.door, "door"))

        if room.alarm is not None:
            chips.append(_chip("shield", "alarm armed" if room.alarm else "alarm off", room.alarm, "alarm"))

        self.chips.set_content("".join(chips))
        self.spark.set_content(sparkline_svg(room.temperature_history[-120:], 150, 34, color))


def _card(title: str) -> ui.column:
    card = ui.card().classes("hm-card p-4 gap-1 flex-1 min-w-[220px]")

    with card:
        ui.label(title).classes("hm-kpi-label")

    return card


def build(feed: MqttFeed) -> None:
    ui.add_css(_CSS)

    buffer = feed.buffer

    with ui.row().classes("w-full gap-4 flex-wrap"):
        with _card("Simulated time · Lyon"):
            clock = ui.label("—").classes("hm-clock")
            day = ui.label("waiting for sensors…").classes("hm-muted text-sm")
        with _card("Outdoor"):
            with ui.row().classes("items-end justify-between w-full no-wrap"):
                with ui.column().classes("gap-0"):
                    outdoor = ui.label("—").classes("hm-kpi")
                    outdoor_rh = ui.html("", sanitize=False).classes("hm-muted text-sm")

                outdoor_spark = ui.html("", sanitize=False)
        with _card("Electricity (whole house)"):
            with ui.row().classes("items-end justify-between w-full no-wrap"):
                with ui.column().classes("gap-0"):
                    power = ui.label("—").classes("hm-kpi")

                    ui.label("Linky meter via ESP32").classes("hm-muted text-sm")

                power_spark = ui.html("", sanitize=False)
        with _card("Occupancy"):
            occupancy = ui.label("—").classes("hm-kpi")
            occupancy_note = ui.label("").classes("hm-muted text-sm")

    banner = ui.html("", sanitize=False).classes("w-full")

    with ui.card().classes("hm-card p-4 w-full gap-3"):
        with ui.row().classes("w-full items-center"):
            ui.label("Floor plan").classes("hm-section-title")
            ui.space()
            ui.label("live sensor values · tile colour = temperature").classes("hm-muted text-xs")
        with ui.element("div").classes("hm-plan").style(f"grid-template-areas: {PLAN_AREAS}"):
            tiles = {room_id: RoomTile(room_id, True) for room_id in PLAN_ROOMS}

        extra = ui.row().classes("w-full gap-4")

    def refresh() -> None:
        snap: HouseSnapshot = build_snapshot(buffer)
        when = snap.sim_time

        if when is not None:
            clock.set_text(when.strftime("%H:%M"))

            speed = f" · x{snap.speed:.0f}" if snap.speed else ""

            day.set_text(when.strftime("%A %d %B %Y") + speed)

        if snap.outdoor_temperature is not None:
            outdoor.set_text(f"{snap.outdoor_temperature:.1f} °C")
            outdoor.style(f"color: {temperature_color(snap.outdoor_temperature + 10)}")

        if snap.outdoor_humidity is not None:
            outdoor_rh.set_content(_humidity(snap.outdoor_humidity, " RH"))

        outdoor_spark.set_content(sparkline_svg(snap.outdoor_history[-120:], 120, 40, theme.PRIMARY))
        if snap.power_w is not None:
            power.set_text(f"{snap.power_w:,.0f} W".replace(",", " "))

        power_spark.set_content(sparkline_svg(snap.power_history[-120:], 120, 40, "#c084fc"))

        occupied = [r.name for r in snap.rooms.values() if r.motion]

        occupancy.set_text("presence" if occupied else "no motion")
        occupancy.style(f"color: {theme.POSITIVE if occupied else theme.MUTED}")
        occupancy_note.set_text(", ".join(occupied) if occupied else "nobody detected right now")

        open_alerts = buffer.last_data(OPEN_ALERTS_TOPIC)
        open_alerts = open_alerts if isinstance(open_alerts, list) else []
        by_room: dict[str, list[dict]] = {}

        for a in open_alerts:
            by_room.setdefault(a.get("room") or "", []).append(a)

        for room_id, room in snap.rooms.items():
            if room_id not in tiles:
                with extra:
                    tiles[room_id] = RoomTile(room_id, False)

            tiles[room_id].update(room, by_room.get(room_id))

        banner.set_content(
            '<div class="hm-alert-banner"><b style="color:#fca5a5">AI alerts</b> · '
            + " · ".join(
                f"{AI_LABELS.get(a['type'], a['type'])} ({(a.get('room') or '').replace('_', ' ')})"
                for a in open_alerts
            )
            + "</div>"
            if open_alerts
            else ""
        )

    ui.timer(1.0, refresh)
