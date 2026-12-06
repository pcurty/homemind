"""Placeholder content for tabs implemented in later phases."""

from __future__ import annotations

from nicegui import ui


def build(icon: str, title: str, description: str) -> None:
    with ui.card().classes("hm-card w-full p-10 items-center gap-3"):
        ui.icon(icon, size="48px").classes("text-primary opacity-80")
        ui.label(title).classes("text-xl font-semibold")
        ui.label(description).classes("hm-muted text-center max-w-xl")
