"""HomeMind web UI (NiceGUI).

Run locally:  uv run homemind-ui     (MQTT_HOST / MQTT_PORT / UI_PORT from env or .env)
"""

from __future__ import annotations

import logging

from nicegui import app, ui

from homemind_ui import theme
from homemind_ui.config import Settings
from homemind_ui.mqtt_feed import MqttFeed
from homemind_ui.tabs import backstage, placeholder

log = logging.getLogger("homemind_ui")

# (tab id, label, icon) — order of the tabs in the header.
TABS = [
    ("house", "House", "home"),
    ("data", "Data", "table_chart"),
    ("backstage", "Behind the scenes", "hub"),
    ("ai", "AI / Alerts", "notifications_active"),
    ("assistant", "Assistant", "forum"),
]
DEFAULT_TAB = "backstage"  # The only functional tab in phase 1.


def build_root(feed: MqttFeed) -> None:
    """Root page: header with tabs, one panel per tab."""
    theme.apply_theme()
    ui.page_title("HomeMind")

    with (
        ui.header()
        .classes("items-center px-6 py-2 gap-6")
        .style(f"background: {theme.SURFACE}; border-bottom: 1px solid {theme.BORDER}")
    ):
        with ui.row().classes("items-center gap-2 no-wrap"):
            ui.icon("cottage", size="28px").classes("text-primary")
            with ui.column().classes("gap-0"):
                ui.label("HomeMind").classes("text-lg font-bold leading-tight")
                ui.label("virtual connected home · applied AI").classes("hm-muted text-xs leading-tight")
        with ui.tabs(value=DEFAULT_TAB).props("dense no-caps indicator-color=primary active-color=primary") as tabs:
            for tab_id, label, icon in TABS:
                ui.tab(tab_id, label=label, icon=icon)

    with ui.tab_panels(tabs, value=DEFAULT_TAB).props("animated=false").classes("w-full bg-transparent"):
        with ui.tab_panel("house").classes("p-6"):
            placeholder.build(
                "home", "House", "Floor plan with live temperature, humidity, presence, heating and alerts."
            )
        with ui.tab_panel("data").classes("p-6"):
            placeholder.build(
                "table_chart", "Data", "Raw measurements stored in TimescaleDB: filters, sorting, CSV export, charts."
            )
        with ui.tab_panel("backstage").classes("p-6 gap-4"):
            backstage.build(feed)
        with ui.tab_panel("ai").classes("p-6"):
            placeholder.build(
                "notifications_active",
                "AI / Alerts",
                "Detected anomalies vs. ground truth, anomaly scores, precision / recall.",
            )
        with ui.tab_panel("assistant").classes("p-6"):
            placeholder.build(
                "forum", "Assistant", "Ask questions about the house in natural language, with every tool call visible."
            )


def run() -> None:
    logging.basicConfig(level=logging.INFO, format="%(asctime)s [%(levelname)s] %(name)s: %(message)s")
    settings = Settings.from_env()

    # One MQTT subscription for the whole process, shared by every browser tab.
    feed = MqttFeed(settings.mqtt_host, settings.mqtt_port, settings.mqtt_topics)
    app.on_startup(feed.start)
    app.on_shutdown(feed.stop)

    ui.run(
        root=lambda: build_root(feed),
        host=settings.ui_host,
        port=settings.ui_port,
        title="HomeMind",
        favicon="🏠",
        dark=True,
        reload=False,
        show=False,
        show_welcome_message=True,
    )


if __name__ in {"__main__", "__mp_main__"}:
    run()
