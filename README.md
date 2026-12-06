# HomeMind

**A virtual but realistic connected home, with applied AI on top.**
Simulated ESP32-like sensors (C++) publish over MQTT, a gateway stores everything in TimescaleDB,
Python services detect anomalies and answer questions about the house, and a web UI shows it all —
including what happens behind the scenes.

> 🚧 Work in progress — phase 1 of 8. The full README (architecture, technical choices, demo) comes in phase 7.

## Quick start

```bash
cp .env.example .env
docker compose up --build
```

Open <http://localhost:8080> → **Behind the scenes** shows the live MQTT traffic.

Watch the raw messages from the host: `mosquitto_sub -h localhost -t 'home/#' -v`.

## Architecture

```
[C++] devices-sim ──MQTT──> Mosquitto ──> [C++] gateway ──> TimescaleDB
                               │                                │
                               └──────> [Python] ai (anomalies, LLM, MCP) <──┘
                                                │
                                    [Python] ui NiceGUI (5 tabs)
```

C++ and Python only talk through MQTT and the database.

## MQTT contract

Topic `home/{room}/{sensor}`, payload:

```json
{"device_id": "esp32-kitchen-01", "ts": "2026-12-06T08:15:00.000Z", "value": 19.3, "unit": "°C"}
```

## Development

```bash
# C++ (CMake >= 3.24, C++20 compiler; dependencies are fetched automatically)
cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

# Python UI
cd ui && uv sync && uv run pytest && uv run ruff check . && uv run homemind-ui
```

## Acknowledgements

I used Claude (Anthropic's AI assistant) to help me while building this project.

## License

MIT (added in phase 7).
