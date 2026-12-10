from __future__ import annotations

import asyncio
import json
import re
import time
import uuid
from typing import Any

from nicegui import ui

from homemind_ui.mqtt_feed import MqttFeed

ASK_TOPIC = "home/_assistant/ask"
EVENTS_TOPIC = "home/_assistant/events"
TIMEOUT_S = 240.0  # A local model may need to load into memory on the first question.
MAX_RESULT_CHARS = 2500
SUGGESTIONS = [
    "Why is the kitchen getting cold?",
    "Is anything unusual happening right now?",
    "How much electricity did the house use in the last 24 hours?",
    "Which room is the warmest?",
]

_CSS = """
.hm-chat { max-width: 980px; width: 100%; margin: 0 auto; }
.hm-chat .q-message-text { background: #18223a !important; color: #e6ebf5 !important; border-radius: 14px; }
.hm-chat .q-message-text-content, .hm-chat .q-message-text-content * { color: #e6ebf5 !important; }
.hm-chat .q-message-text--sent { background: #1e3a5f !important; }
.hm-chat .q-message-text::before { display: none; }
.hm-chat .q-message-name { color: #8a97b4; }
.hm-trace { border: 1px solid #24314f; border-radius: 10px; background: #0f1627; }
.hm-trace .q-expansion-item__container > .q-item { min-height: 36px; }
.hm-call-name { font-family: 'JetBrains Mono', monospace; color: #38bdf8; font-size: .82rem; }
.hm-suggest { border: 1px solid #2a3756 !important; color: #a5b4cf !important; text-transform: none !important; }
"""


def history_for(turns: list[dict[str, str]]) -> list[dict[str, str]]:
    """Last exchanges sent with a question, so that follow-ups ("and the bedroom?") keep their context."""

    return turns[-6:]


SCALAR_ARRAY = re.compile(r"\[\s*((?:[^\[\]{}\s][^\[\]{}]*?)?)\s*\]", re.S)


def pretty(data: Any) -> str:
    """Indented JSON with arrays of scalars kept on one line, so time series stay readable."""

    text = json.dumps(data, ensure_ascii=False, indent=2, default=str)
    text = SCALAR_ARRAY.sub(lambda m: "[" + re.sub(r"\s*\n\s*", " ", m.group(1)).strip() + "]", text)

    return text if len(text) <= MAX_RESULT_CHARS else text[:MAX_RESULT_CHARS] + "\n… (truncated)"


def build(feed: MqttFeed) -> None:
    ui.add_css(_CSS)

    buffer = feed.buffer
    turns: list[dict[str, str]] = []
    state = {"busy": False}

    with ui.column().classes("hm-chat gap-3"):
        with ui.card().classes("hm-card p-4 w-full gap-1"):
            ui.label("Ask the house").classes("hm-section-title")
            ui.label(
                "A language model answers using read-only tools on the database and the AI's results. Every tool "
                "call, its arguments and the exact data returned are shown under each answer: nothing is hidden, "
                "and the model has no other source of facts."
            ).classes("hm-muted text-sm")

        messages = ui.column().classes("w-full gap-2")

        with ui.row().classes("w-full gap-2 flex-wrap"):
            for s in SUGGESTIONS:
                ui.button(s, on_click=lambda s=s: ask(s)).props("outline dense no-caps rounded").classes("hm-suggest")
        with ui.row().classes("w-full items-center gap-2 no-wrap"):
            question = (
                ui.input(placeholder="Ask anything about the house (English or French)…")
                .props("outlined dense dark clearable")
                .classes("flex-1")
                .on("keydown.enter", lambda: ask(None))
            )
            send = ui.button(icon="send", on_click=lambda: ask(None)).props("unelevated round")

    async def ask(text: str | None) -> None:
        text = (text or question.value or "").strip()

        if not text or state["busy"]:
            return

        if not feed.connected:
            ui.notify("Not connected to the broker", type="negative")

            return

        state["busy"] = True

        send.props("loading")
        question.set_value("")

        rid = uuid.uuid4().hex[:12]
        since = max((m.seq for m in buffer.events(EVENTS_TOPIC)), default=0)

        with messages:
            ui.chat_message(text, name="You", sent=True).classes("w-full")
            with ui.chat_message(name="HomeMind", sent=False).classes("w-full"):
                with ui.row().classes("items-center gap-2") as thinking:
                    ui.spinner("dots", size="md", color="primary")

                    status = ui.label("thinking…").classes("hm-muted text-sm")

                answer_box = ui.markdown("").classes("text-sm")
                trace = ui.expansion("Tool calls (0)", icon="build", value=True).classes("hm-trace w-full mt-2")
        feed.publish(ASK_TOPIC, {"id": rid, "question": text, "history": history_for(turns)})

        calls = 0
        started = time.time()

        try:
            while time.time() - started < TIMEOUT_S:
                await asyncio.sleep(0.3)
                for event in buffer.events(EVENTS_TOPIC, since):
                    since = event.seq
                    data = event.data if isinstance(event.data, dict) else {}

                    if data.get("id") != rid:
                        continue

                    if data.get("kind") == "tool":
                        calls += 1
                        trace.set_text(f"Tool calls ({calls})")
                        status.set_text(f"called {data.get('name')}…")
                        with trace:
                            with ui.column().classes("w-full gap-1 px-2 pb-2"):
                                ui.label(
                                    f"{calls}. {data.get('name')}  ·  {data.get('duration_ms', 0):.0f} ms"
                                ).classes("hm-call-name")
                                ui.label("arguments").classes("hm-muted text-xs")
                                ui.code(pretty(data.get("arguments", {})), language="json").classes("w-full text-xs")
                                ui.label("data returned").classes("hm-muted text-xs")
                                ui.code(pretty(data.get("result", {})), language="json").classes("w-full text-xs")
                    elif data.get("kind") in {"answer", "error"}:
                        thinking.delete()
                        if data["kind"] == "error":
                            answer_box.set_content(f"**The assistant is unavailable.** `{data.get('error')}`")
                        else:
                            answer = data.get("answer") or "(empty answer)"

                            answer_box.set_content(answer)
                            turns.extend([{"role": "user", "content": text}, {"role": "assistant", "content": answer}])

                            seconds = data.get("duration_ms", 0) / 1000

                            trace.set_text(f"Tool calls ({calls}) · {data.get('model')} · {seconds:.1f} s")

                        trace.set_value(False)

                        return

            thinking.delete()
            answer_box.set_content("**No answer.** Is the `ai` service running and the LLM reachable?")
        finally:
            state["busy"] = False

            send.props(remove="loading")
