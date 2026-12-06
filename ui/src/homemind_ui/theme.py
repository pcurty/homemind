"""Dark theme shared by every tab: palette, fonts and a few utility CSS classes."""

from __future__ import annotations

from nicegui import ui

# Palette (kept in one place so charts and CSS stay consistent).
BG = "#0b1020"
SURFACE = "#121a2e"
SURFACE_2 = "#18223a"
BORDER = "#24314f"
TEXT = "#e6ebf5"
MUTED = "#8a97b4"
PRIMARY = "#38bdf8"  # sky
ACCENT = "#a78bfa"  # violet
POSITIVE = "#34d399"
WARNING = "#fbbf24"
NEGATIVE = "#f87171"

# Colour of a topic family in the live feed (by last topic segment or simulator prefix).
TOPIC_KINDS = {
    "temperature": "#fb923c",
    "humidity": "#22d3ee",
    "motion": "#34d399",
    "heater": "#f87171",
    "door": "#facc15",
    "power": "#c084fc",
    "sim": ACCENT,
    "truth": "#f472b6",
    "other": MUTED,
}

_CSS = f"""
:root {{
  --hm-bg: {BG}; --hm-surface: {SURFACE}; --hm-surface-2: {SURFACE_2}; --hm-border: {BORDER};
  --hm-text: {TEXT}; --hm-muted: {MUTED}; --hm-primary: {PRIMARY};
}}
body, .q-page, .nicegui-content {{ background: var(--hm-bg) !important; color: var(--hm-text); }}
body {{ font-family: 'Inter', system-ui, -apple-system, 'Segoe UI', sans-serif; }}
.mono {{ font-family: 'JetBrains Mono', ui-monospace, 'SFMono-Regular', Menlo, monospace; }}
.hm-card {{
  background: var(--hm-surface) !important; border: 1px solid var(--hm-border);
  border-radius: 14px; box-shadow: none !important;
}}
.hm-muted {{ color: var(--hm-muted); }}
.hm-kpi {{ font-size: 1.9rem; font-weight: 650; line-height: 1.1; font-variant-numeric: tabular-nums; }}
.hm-kpi-label {{ font-size: .72rem; letter-spacing: .08em; text-transform: uppercase; color: var(--hm-muted); }}
.hm-section-title {{ font-size: .95rem; font-weight: 600; letter-spacing: .01em; }}
.hm-dot {{ width: 9px; height: 9px; border-radius: 50%; display: inline-block; }}
.hm-dot.live {{ background: {POSITIVE}; box-shadow: 0 0 0 0 {POSITIVE}; animation: hm-pulse 1.6s infinite; }}
.hm-dot.down {{ background: {NEGATIVE}; }}
@keyframes hm-pulse {{
  0% {{ box-shadow: 0 0 0 0 rgba(52,211,153,.6); }}
  70% {{ box-shadow: 0 0 0 8px rgba(52,211,153,0); }}
  100% {{ box-shadow: 0 0 0 0 rgba(52,211,153,0); }}
}}
.hm-table {{ background: transparent !important; color: var(--hm-text) !important; }}
.hm-table thead tr th {{
  color: var(--hm-muted) !important; font-size: .7rem; text-transform: uppercase; letter-spacing: .06em;
  background: var(--hm-surface) !important; position: sticky; top: 0; z-index: 1;
}}
.hm-table tbody td {{ font-size: .8rem; border-color: var(--hm-border) !important; }}
.hm-table tbody tr:hover td {{ background: var(--hm-surface-2) !important; }}
.hm-topic {{
  font-family: 'JetBrains Mono', ui-monospace, monospace; font-size: .78rem; padding: 1px 8px;
  border-radius: 999px; border: 1px solid currentColor; white-space: nowrap;
}}
.hm-payload {{
  font-family: 'JetBrains Mono', ui-monospace, monospace; font-size: .76rem; color: #c7d2fe;
  white-space: nowrap; overflow: hidden; text-overflow: ellipsis; max-width: 640px; display: inline-block;
}}
.hm-flash {{ animation: hm-flash .8s ease-out; }}
@keyframes hm-flash {{ from {{ background: rgba(56,189,248,.18); }} to {{ background: transparent; }} }}
.q-tab {{ text-transform: none !important; }}
.q-tab__label {{ font-weight: 550; }}
"""

_TOPIC_CSS = "\n".join(f".hm-topic.k-{kind} {{ color: {color}; }}" for kind, color in TOPIC_KINDS.items())


def apply_theme() -> None:
    """Must be called inside a page builder."""
    ui.dark_mode(True)
    ui.colors(
        primary=PRIMARY,
        secondary=ACCENT,
        accent=ACCENT,
        positive=POSITIVE,
        negative=NEGATIVE,
        warning=WARNING,
        dark=SURFACE,
        dark_page=BG,
    )
    ui.add_head_html(
        '<link rel="preconnect" href="https://fonts.googleapis.com">'
        '<link href="https://fonts.googleapis.com/css2?family=Inter:wght@400;500;600;700'
        '&family=JetBrains+Mono:wght@400;500&display=swap" rel="stylesheet">'
    )
    ui.add_css(_CSS + _TOPIC_CSS)


def topic_kind(topic: str) -> str:
    """Classifies a topic for colouring: sensor type, simulator or ground truth."""
    parts = topic.split("/")
    if len(parts) > 1 and parts[1] == "_sim":
        return "sim"
    if len(parts) > 1 and parts[1] == "_truth":
        return "truth"
    last = parts[-1]
    return last if last in TOPIC_KINDS else "other"
