from __future__ import annotations

import json
import re
import time
from collections.abc import Callable
from dataclasses import dataclass, field
from typing import Any

from homemind_ai.assistant.llm import ChatClient
from homemind_ai.assistant.tools import TOOL_SPECS, HomeTools, timed_call

SYSTEM_PROMPT = """You are HomeMind, the assistant of a connected home in Lyon, France (a realistic simulation).
Rules:
- ALWAYS call at least one tool before answering. Get every fact from the tools; never invent a value, a time
  or an event.
- Times are the house's local simulated time. "Now" is the simulated_time returned by the tools.
- To explain a change ("why is it cold?"), look at the sensor history of the room AND at the AI alerts.
- Answer in the user's language, in 2 to 5 sentences, quoting the figures you relied on.
- Rooms: living_room, kitchen, bedroom, entrance. Other locations: outdoor, meter (whole-house power)."""

MAX_ROUNDS = 5
NUDGE = (
    "You answered without calling any tool, so the answer is not grounded. Call the relevant tools now "
    "(for example get_house_status, get_sensor_history, get_alerts), then answer."
)
JSON_BLOCK = re.compile(r"^```(?:json)?\s*(.*?)\s*```$", re.S)


@dataclass
class ToolTrace:
    name: str
    arguments: dict[str, Any]
    result: dict[str, Any]
    duration_ms: float


@dataclass
class AssistantAnswer:
    answer: str
    trace: list[ToolTrace] = field(default_factory=list)
    rounds: int = 0
    duration_ms: float = 0.0


def text_tool_calls(content: str | None, names: set[str]) -> list[dict[str, Any]]:
    """Tool calls written as JSON text instead of structured `tool_calls`.

    Several small local models (e.g. qwen2.5-coder) answer `{"name": ..., "arguments": {...}}` in the message
    content; accepting it keeps them usable without a bigger model.
    """
    if not content:
        return []

    text = content.strip()

    if m := JSON_BLOCK.match(text):
        text = m.group(1)

    items: list[Any] = []
    decoder, pos = json.JSONDecoder(), 0

    # Models also emit several objects one after the other (one per line) instead of a JSON list.
    while pos < len(text):
        while pos < len(text) and text[pos] in " \t\r\n,":
            pos += 1

        if pos >= len(text):
            break

        try:
            data, pos = decoder.raw_decode(text, pos)
        except ValueError:
            return []

        items.extend(data if isinstance(data, list) else [data])

    calls = []

    for item in items:
        if isinstance(item, dict) and item.get("name") in names:
            args = item.get("arguments", item.get("parameters", {}))

            calls.append({"name": item["name"], "arguments": args if isinstance(args, dict) else {}})

    return calls


def structured_tool_calls(message: dict[str, Any]) -> list[dict[str, Any]]:
    calls = []

    for call in message.get("tool_calls") or []:
        fn = call.get("function", {})
        args = fn.get("arguments") or {}

        if isinstance(args, str):
            try:
                args = json.loads(args) if args.strip() else {}
            except ValueError:
                args = {}

        calls.append({"id": call.get("id"), "name": fn.get("name", ""), "arguments": args})

    return calls


class Assistant:
    """Tool-calling loop: the model asks for tools, we run them, until it writes a plain answer."""

    def __init__(self, tools: HomeTools, client: ChatClient) -> None:
        self.tools = tools
        self.client = client

    def ask(
        self,
        question: str,
        history: list[dict[str, str]] | None = None,
        on_tool: Callable[[ToolTrace], None] | None = None,
    ) -> AssistantAnswer:
        t0 = time.perf_counter()
        names = {t["name"] for t in TOOL_SPECS}
        messages: list[dict[str, Any]] = [{"role": "system", "content": SYSTEM_PROMPT}]

        for turn in (history or [])[-6:]:
            if turn.get("role") in {"user", "assistant"} and turn.get("content"):
                messages.append({"role": turn["role"], "content": str(turn["content"])[:1500]})

        messages.append({"role": "user", "content": question})

        result = AssistantAnswer("")
        seen: set[str] = set()

        for result.rounds in range(1, MAX_ROUNDS + 1):
            message = self.client.complete(messages, TOOL_SPECS)
            calls = structured_tool_calls(message)
            from_text = not calls

            if from_text:
                calls = text_tool_calls(message.get("content"), names)

            # A model repeating the exact same calls is stuck: make it answer with what it has.
            signature = json.dumps(calls, sort_keys=True, default=str)

            if not calls and not result.trace and result.rounds == 1:
                # Small local models sometimes answer from imagination: refuse once and ask for tools.
                messages += [
                    {"role": "assistant", "content": message.get("content") or ""},
                    {"role": "user", "content": NUDGE},
                ]
                continue

            if not calls or signature in seen:
                result.answer = (message.get("content") or "").strip() if not calls else ""

                break

            seen.add(signature)
            if from_text:
                messages.append({"role": "assistant", "content": message.get("content") or ""})
            else:
                messages.append(
                    {
                        "role": "assistant",
                        "content": message.get("content") or "",
                        "tool_calls": message.get("tool_calls"),
                    }
                )

            for i, call in enumerate(calls):
                output, ms = timed_call(self.tools, call["name"], call["arguments"])
                trace = ToolTrace(call["name"], call["arguments"], output, round(ms, 1))

                result.trace.append(trace)
                if on_tool:
                    on_tool(trace)

                content = json.dumps(output, ensure_ascii=False, separators=(",", ":"), default=str)

                if from_text:
                    messages.append({"role": "user", "content": f"Result of {call['name']}: {content}"})
                else:
                    messages.append({"role": "tool", "tool_call_id": call.get("id") or f"call_{i}", "content": content})

        if not result.answer:
            messages.append({"role": "user", "content": "Now answer the question with the data above, without tools."})

            result.answer = (self.client.complete(messages, []).get("content") or "").strip()

        result.duration_ms = round((time.perf_counter() - t0) * 1000, 1)

        return result
