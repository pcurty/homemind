# HomeMind

**A virtual but realistic connected home, with applied AI on top.**
Simulated ESP32-like sensors (C++) publish over MQTT, a gateway stores everything in TimescaleDB,
Python services detect anomalies and answer questions about the house, and a web UI shows it all —
including what happens behind the scenes.

> 🚧 Work in progress — phases 1-5 of 8 done. The full README (architecture, technical choices, demo) comes in phase 7.

## Quick start

```bash
cp .env.example .env
docker compose up --build
```

Open <http://localhost:8080>:

| Tab | What it shows |
|-----|---------------|
| House | floor plan with live temperature, humidity, presence, heating, door/alarm and AI alerts; simulated clock; real Lyon weather |
| Data | raw measurements from TimescaleDB: filters, zoomable history, sortable table, CSV export |
| Behind the scenes | animated pipeline with live counters, simulator internal state, ground truth on demand, control panel (speed, pause, seed, anomaly injection), live MQTT feed |
| AI / Alerts | detections vs ground truth timeline, precision / recall / delay, anomaly score per sensor |

Set `SIM_SPEED=600` in `.env` to watch ten simulated minutes per second.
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

Control the simulator by publishing to `home/_sim/cmd`, e.g.
`{"cmd": "inject", "type": "window_open", "room": "kitchen", "duration_min": 30}` or `{"cmd": "speed", "value": 600}`.

## Development

```bash
# C++ (CMake >= 3.24, C++20 compiler; dependencies are fetched automatically)
cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

# Python services
cd ai && uv sync && uv run pytest && uv run ruff check . && uv run homemind-ai
cd ui && uv sync && uv run pytest && uv run ruff check . && uv run homemind-ui
```

## Acknowledgements

I used Claude (Anthropic's AI assistant) to help me while building this project.

## License

MIT (added in phase 7).
