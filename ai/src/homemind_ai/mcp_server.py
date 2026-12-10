"""HomeMind MCP server: the chat assistant's read-only tools for any MCP client (Claude Desktop, IDEs...).

Run with `uv run homemind-mcp` (stdio). Needs DATABASE_URL, and MQTT_HOST/MQTT_PORT for the anomaly scores.
"""

from __future__ import annotations

import contextlib
import json
import threading
from typing import Any

import paho.mqtt.client as mqtt
from mcp.server.mcpserver import MCPServer

from homemind_ai.assistant.tools import TOOL_SPECS, HomeTools
from homemind_ai.config import Settings
from homemind_ai.db import AiDatabase

INSTRUCTIONS = (
    "Read-only access to a simulated but realistic connected home in Lyon. All times are the house's local "
    "simulated time. Use get_house_status first, then the other tools to explain what happens."
)


def read_retained(host: str, port: int, topic: str, timeout_s: float = 2.0) -> dict[str, Any] | None:
    """Last retained JSON message of a topic, or None if the broker or the message is unavailable."""

    received: dict[str, Any] = {}
    done = threading.Event()

    def on_message(_c: mqtt.Client, _u: Any, msg: mqtt.MQTTMessage) -> None:
        with contextlib.suppress(ValueError):
            received["data"] = json.loads(msg.payload)
        done.set()

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, protocol=mqtt.MQTTv311)
    client.on_connect = lambda c, *_: c.subscribe(topic)
    client.on_message = on_message

    try:
        client.connect(host, port, keepalive=10)
    except OSError:
        return None

    client.loop_start()
    done.wait(timeout_s)
    client.loop_stop()
    client.disconnect()

    return received.get("data")


def _description(name: str) -> str:
    return next(t["description"] for t in TOOL_SPECS if t["name"] == name)


def build_server(tools: HomeTools) -> MCPServer:
    server = MCPServer(name="homemind", instructions=INSTRUCTIONS)

    @server.tool(description=_description("get_house_status"))
    def get_house_status() -> dict[str, Any]:
        return tools.get_house_status()

    @server.tool(description=_description("get_sensor_history"))
    def get_sensor_history(room: str, sensor: str, hours: float = 3) -> dict[str, Any]:
        return tools.get_sensor_history(room, sensor, hours)

    @server.tool(description=_description("get_alerts"))
    def get_alerts(hours: float = 24, only_open: bool = False) -> dict[str, Any]:
        return tools.get_alerts(hours, only_open)

    @server.tool(description=_description("get_energy_usage"))
    def get_energy_usage(hours: float = 24) -> dict[str, Any]:
        return tools.get_energy_usage(hours)

    @server.tool(description=_description("get_anomaly_scores"))
    def get_anomaly_scores() -> dict[str, Any]:
        return tools.get_anomaly_scores()

    return server


def main() -> None:
    settings = Settings.from_env()
    tools = HomeTools(
        AiDatabase(settings.database_url),
        lambda: read_retained(settings.mqtt_host, settings.mqtt_port, "home/_ai/scores"),
    )

    build_server(tools).run("stdio")
