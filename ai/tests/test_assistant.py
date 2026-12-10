import asyncio
import json
import os
from typing import Any

import pytest

from homemind_ai.assistant.agent import Assistant, structured_tool_calls, text_tool_calls
from homemind_ai.assistant.llm import ChatClient, LlmConfig, LlmError
from homemind_ai.assistant.tools import TOOL_SPECS, HomeTools
from homemind_ai.db import AiDatabase
from homemind_ai.mcp_server import build_server

NAMES = {t["name"] for t in TOOL_SPECS}


class FakeTools(HomeTools):
    def __init__(self) -> None:
        super().__init__(
            db=None,
            scores=lambda: {"scores": {"kitchen/temperature": 0.81}, "thresholds": {"kitchen/temperature": 0.7}},
        )

        self.calls: list[tuple[str, dict]] = []

    def call(self, name: str, arguments: dict[str, Any] | None) -> dict[str, Any]:
        self.calls.append((name, arguments or {}))
        if name == "get_anomaly_scores":
            return self.get_anomaly_scores()

        return {"room": "kitchen", "trend_per_hour": -11.8, "last": 14.2}


class ScriptedClient:
    def __init__(self, replies: list[dict[str, Any]]) -> None:
        self.replies = replies
        self.requests: list[list[dict[str, Any]]] = []

    def complete(self, messages: list[dict[str, Any]], tools: list[dict[str, Any]]) -> dict[str, Any]:
        self.requests.append(list(messages))

        return self.replies.pop(0)


def test_text_tool_calls_accepts_the_formats_small_models_produce() -> None:
    call = '{"name": "get_sensor_history", "arguments": {"room": "kitchen", "sensor": "temperature"}}'

    assert text_tool_calls(call, NAMES) == [
        {"name": "get_sensor_history", "arguments": {"room": "kitchen", "sensor": "temperature"}}
    ]
    assert len(text_tool_calls(f"```json\n[{call}, {call}]\n```", NAMES)) == 2
    assert len(text_tool_calls(f"{call}\n{call}", NAMES)) == 2
    assert text_tool_calls('{"name": "rm_rf", "arguments": {}}', NAMES) == []
    assert text_tool_calls("The kitchen is cold because the window is open.", NAMES) == []


def test_structured_tool_calls_decode_string_arguments() -> None:
    msg = {"tool_calls": [{"id": "c1", "function": {"name": "get_alerts", "arguments": '{"hours": 6}'}}]}

    assert structured_tool_calls(msg) == [{"id": "c1", "name": "get_alerts", "arguments": {"hours": 6}}]


def test_agent_runs_tools_then_answers_with_a_trace() -> None:
    tools = FakeTools()
    client = ScriptedClient(
        [
            {
                "role": "assistant",
                "content": "",
                "tool_calls": [
                    {
                        "id": "c1",
                        "type": "function",
                        "function": {
                            "name": "get_sensor_history",
                            "arguments": '{"room":"kitchen","sensor":"temperature"}',
                        },
                    }
                ],
            },
            {"role": "assistant", "content": "The kitchen loses 11.8 °C/h: a window is open."},
        ]
    )
    seen = []
    result = Assistant(tools, client).ask("Why is the kitchen getting cold?", on_tool=seen.append)

    assert result.answer.startswith("The kitchen loses 11.8")
    assert [t.name for t in result.trace] == ["get_sensor_history"] and seen == result.trace

    tool_message = client.requests[1][-1]

    assert tool_message["role"] == "tool" and json.loads(tool_message["content"])["trend_per_hour"] == -11.8


def test_agent_supports_tool_calls_written_as_text() -> None:
    tools = FakeTools()
    client = ScriptedClient(
        [
            {"role": "assistant", "content": '{"name": "get_anomaly_scores", "arguments": {}}'},
            {"role": "assistant", "content": "Kitchen temperature is unusual (0.81)."},
        ]
    )
    result = Assistant(tools, client).ask("Anything unusual?")

    assert result.trace[0].result["scores"]["kitchen/temperature"]["unusual"] is True
    assert client.requests[1][-1]["content"].startswith("Result of get_anomaly_scores:")


def test_agent_stops_a_model_that_repeats_itself() -> None:
    same = {"role": "assistant", "content": '{"name": "get_house_status", "arguments": {}}'}
    client = ScriptedClient([same, same, {"role": "assistant", "content": "All rooms are fine."}])
    result = Assistant(FakeTools(), client).ask("How is the house?")

    assert result.answer == "All rooms are fine." and len(result.trace) == 1


def test_unreachable_llm_raises_a_readable_error() -> None:
    client = ChatClient(LlmConfig(base_url="http://127.0.0.1:9/v1", timeout_s=2))

    with pytest.raises(LlmError, match="cannot reach the LLM"):
        client.complete([{"role": "user", "content": "hi"}], [])


def test_mcp_server_exposes_the_same_tools() -> None:
    server = build_server(FakeTools())
    listed = asyncio.run(server.list_tools())

    assert {t.name for t in listed} == NAMES


@pytest.mark.skipif("HOMEMIND_TEST_DATABASE_URL" not in os.environ, reason="needs a database with data")
def test_tools_against_a_real_database() -> None:
    tools = HomeTools(AiDatabase(os.environ["HOMEMIND_TEST_DATABASE_URL"]))
    status = tools.get_house_status()

    assert "rooms" in status or "error" in status

    history = tools.get_sensor_history("kitchen", "temperature", 3)

    assert "unit" in history or "error" in history
    assert "available" in tools.get_sensor_history("garage", "temperature")
    assert "alerts" in tools.get_alerts() or "error" in tools.get_alerts()
    assert tools.call("nope", {})["error"].startswith("unknown tool")


def test_agent_refuses_an_ungrounded_first_answer() -> None:
    tools = FakeTools()
    client = ScriptedClient(
        [
            {"role": "assistant", "content": "It is cold because it is winter (12 °C)."},
            {
                "role": "assistant",
                "content": '{"name": "get_sensor_history", "arguments": {"room": "kitchen", "sensor": "temperature"}}',
            },
            {"role": "assistant", "content": "The kitchen loses 11.8 °C/h."},
        ]
    )
    result = Assistant(tools, client).ask("Why is the kitchen getting cold?")

    assert result.answer == "The kitchen loses 11.8 °C/h." and len(result.trace) == 1
    assert "without calling any tool" in client.requests[1][-1]["content"]
