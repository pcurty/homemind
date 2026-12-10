# HomeMind

[![CI](https://github.com/OWNER/homemind/actions/workflows/ci.yml/badge.svg)](https://github.com/OWNER/homemind/actions/workflows/ci.yml)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)
![Python 3.12](https://img.shields.io/badge/Python-3.12-3776AB)
![License: MIT](https://img.shields.io/badge/License-MIT-green)

**A virtual but realistic connected home, with applied AI on top.**

Simulated ESP32 sensors written in C++ publish over MQTT exactly like real devices would. A C++ gateway stores
every reading in TimescaleDB. A Python service detects anomalies and grades itself against the simulator's
ground truth. A local LLM answers questions about the house with every tool call visible. A web UI shows
it all, including what happens behind the scenes.

No hardware needed: `docker compose up` and the house starts living.

> Demo video and screenshots: coming soon (`docs/`).

## Features

- **Realistic simulation (C++)**: real Lyon weather from [Open-Meteo](https://open-meteo.com) (synthetic fallback
  offline), a thermal and humidity model per room, electric heating with comfort/night/away setpoints, and an
  occupant with a weekday/weekend routine that shifts every day. Sensors carry realistic noise and resolution.
  The whole-house meter sees the fridge cycles, the oven, the kettle, the TV and the radiators.
- **Hardware-ready device code**: the sensor core (`ISensor`, `ITransport`, JSON encoding) uses only the C++
  standard library, so a simulated sensor can be swapped for a real ESP32 driver without touching the rest.
- **Anomaly scenarios with ground truth**: open window, heating with the window open, intrusion, stuck sensor,
  silent sensor, fridge failure. They are injected at random or on demand, and each one is published as ground
  truth (start, end, room) so the AI can be evaluated.
- **Anomaly detection (Python)**: explainable physical rules plus one Isolation Forest per sensor. It reports
  precision, recall, F1 and detection delay against the ground truth.
- **LLM assistant with tool calling**: it runs on a local model (Ollama) by default, uses read-only tools on the
  data, and shows every tool call and the exact data it returned. The same tools are exposed as an
  **MCP server**.
- **Time control**: x1 / x60 / x600 speed, pause, and a seed to replay the same story.

## The web UI

| Tab | What it shows |
|-----|---------------|
| **House** | Floor plan with live temperature, humidity, presence, heating, door and alarm per room, plus AI alerts. Also the simulated clock, real outdoor weather and whole-house power. |
| **Data** | Raw measurements from TimescaleDB: filters, zoomable history, sortable table, CSV export. |
| **Behind the scenes** | Animated pipeline with each component's live counters and latencies, the simulator's internal state, ground truth on demand, a control panel (speed, pause, seed, anomaly injection) and the live MQTT feed. |
| **AI / Alerts** | Timeline of detections vs ground truth, precision / recall / F1 / delay, anomaly score per sensor, every alert with its explanation. |
| **Assistant** | Chat in English or French. Each answer lists the tools called, their arguments and the data they returned. |

## Architecture

```mermaid
flowchart LR
    subgraph cpp["C++ · IoT side"]
        sim["devices-sim<br/>simulated ESP32 nodes"]
        gw["gateway<br/>MQTT → SQL"]
    end
    subgraph py["Python · AI side"]
        ai["ai<br/>detection · LLM assistant · MCP"]
        ui["ui<br/>NiceGUI, 5 tabs"]
    end
    meteo(["Open-Meteo"]) -.-> sim
    sim -- "home/{room}/{sensor}" --> mqtt[("Mosquitto")]
    mqtt --> gw --> db[("TimescaleDB")]
    mqtt --> ai
    db --> ai
    ai -- "alerts, scores, answers" --> mqtt
    mqtt --> ui
    db --> ui
    llm(["Ollama / any OpenAI-compatible LLM"]) <-.-> ai
```

The C++ and Python sides only talk through **MQTT and the database**. There are no bindings and no direct calls.

| Component | Language | Role |
|-----------|----------|------|
| `devices-sim/` | C++20 | House model, occupant, appliances, weather, anomaly engine; one MQTT node per simulated ESP32 |
| `gateway/` | C++20 | Validates every message and batch-inserts it into TimescaleDB with `COPY`; publishes its own throughput and latency |
| `ai/` | Python | Rules + Isolation Forest, alert lifecycle, self-evaluation; LLM assistant; MCP server |
| `ui/` | Python | NiceGUI web app |
| `infra/` | SQL, conf | Database schema, Mosquitto configuration |

## Quick start

Requirements: Docker with Compose. For the assistant, [Ollama](https://ollama.com) running on the host with a
tool-calling model.

```bash
ollama pull qwen2.5-coder:7b      # or any tool-calling model; set LLM_MODEL accordingly
cp .env.example .env              # SIM_SPEED=600 for a fast demo
docker compose up --build
```

Open <http://localhost:8080>. Try this in **Behind the scenes**: inject *Window open* in the kitchen. The
kitchen turns red in **House**, the alert appears in **AI / Alerts**, then ask the **Assistant**:
*"Why is the kitchen getting cold?"*

The Isolation Forest needs one simulated day of history before it starts scoring, which takes about
2.5 minutes at x600. The rules work from the start.

If the containers cannot reach Ollama, start it with `OLLAMA_HOST=0.0.0.0`. To use a hosted model instead, set
`LLM_BASE_URL`, `LLM_MODEL` and `LLM_API_KEY` in `.env` (any OpenAI-compatible endpoint: OpenAI, or Anthropic's
OpenAI SDK compatibility endpoint).

## How it works

### Simulation

- **Thermal model** (1R1C per room): `dT/dt = (T_out − T)/τ + k·P`. Heat sources are the radiator, people
  (~100 W) and cooking. The ODE is integrated exactly over each step, so it stays stable at x600.
- **Humidity**: the water vapour density relaxes toward the outdoor air. People and cooking add moisture, and
  relative humidity comes from the Magnus formula. An open window speeds up both exchanges.
- **Occupant**: daily plan (sleep, breakfast, work, cooking, evening), shifted by ±30 min each day, with
  unexpected outings. When leaving they arm the alarm; when coming back they disarm it within the entry delay.
- **Sensors**: DHT22-like noise and resolution; motion, heater, door and alarm sensors publish on change plus a
  heartbeat; the electricity meter reports every 30 s.

### Anomaly detection

| Anomaly | How it is detected |
|---------|--------------------|
| Window open / heating with window open | temperature falling faster than −4 °C/h toward the outdoor temperature; the radiator state tells the two apart |
| Intrusion | door or motion while the alarm is armed, not disarmed within the 60 s entry delay |
| Stuck sensor | 12 identical readings in a row (real readings always carry noise) |
| Silent sensor | no reading for 5× the sensor's usual interval |
| Fridge failure | no compressor step (+60 to +170 W) on the whole-house meter for 2 h |
| Anything else | Isolation Forest per sensor: level, 15 and 60 min trends, outdoor gap, heater duty, time of day |

On 3.7 simulated days with random anomalies, the AI detected **15/15 anomalies with no false alarm**, with a
mean delay of 37 simulated minutes. Windows and intrusions are found in 4 to 11 minutes; the fridge takes about
90 minutes by design. These numbers are optimistic: the rules were written knowing the simulator's physics. The
Isolation Forest is the generic part, and the first version, trained on less than a day of data, raised false
alarms every evening until it was made to wait for a full daily cycle.

### Assistant

The LLM never reads the database itself. It can only call five read-only tools (`get_house_status`,
`get_sensor_history`, `get_alerts`, `get_energy_usage`, `get_anomaly_scores`) and every call is shown in the UI.
Small local models get some help:
- tool calls written as JSON text are accepted;
- a first answer given without any tool call is refused;
- `get_sensor_history` also returns the recent trend and the AI alerts of the room.

## Technical choices

- **C++ for devices and ingestion, Python for AI and UI.** This is the split found in real IoT products. The two
  sides only share MQTT topics and SQL tables, which makes each one replaceable.
- **Portable sensor core.** `devices-sim/core` depends on the C++ standard library only and is the code an ESP32
  firmware would reuse. Simulated sensors implement the same `ISensor` interface as a real driver would.
- **Dependencies pinned with CMake FetchContent.** Local and Docker builds are identical and need nothing
  beyond a compiler. Only libcurl and libpq come from the system: TLS stack, CA bundle and security updates.
- **Simulated time everywhere.** Every timestamp is the device's (simulated) clock. Thresholds keep their
  physical meaning (°C/h) at any speed, and the simulator resumes its clock after a restart instead of writing
  overlapping data.
- **Ground truth on separate topics.** The AI subscribes to sensor topics only. Ground truth reaches the
  database for evaluation and never reaches the detectors.
- **TimescaleDB, PostgreSQL-compatible.** The schema creates a hypertable when the extension exists and a plain
  table otherwise, and queries use `date_bin`, so the tests run on stock PostgreSQL.
- **One OpenAI-compatible client.** Switching between Ollama, OpenAI and Claude is three variables in `.env`,
  with no SDK and a single code path.

## MQTT API

| Topic | Direction | Content |
|-------|-----------|---------|
| `home/{room}/{sensor}` | devices → | `{"device_id", "ts", "value", "unit"}`, `ts` = ISO-8601 UTC (simulated time) |
| `home/_sim/cmd` | → simulator | `{"cmd": "speed", "value": 600}`, `pause`, `resume`, `seed`, `clear`, `random_anomalies`, `inject` |
| `home/_sim/ack` | simulator → | result of each command |
| `home/_sim/state` | simulator → | internal state (retained, every second) |
| `home/_truth/events` | simulator → | ground truth: anomaly started / ended |
| `home/_gateway/stats` | gateway → | received, inserted, queue, rates, commit latency |
| `home/_ai/alerts`, `home/_ai/alerts/open` | ai → | alert events, currently open alerts (retained) |
| `home/_ai/scores`, `home/_ai/metrics` | ai → | anomaly score per sensor, evaluation vs ground truth (retained) |
| `home/_assistant/ask`, `home/_assistant/events` | ui ↔ ai | questions; tool calls and answers |

Inject an anomaly from the command line:

```bash
mosquitto_pub -t home/_sim/cmd -m '{"cmd": "inject", "type": "window_open", "room": "kitchen", "duration_min": 30}'
```

## MCP server

The assistant's tools are also available to any MCP client (Claude Desktop, IDEs) over stdio. With the stack
running, add this to the client's configuration:

```json
{
  "mcpServers": {
    "homemind": {
      "command": "uv",
      "args": ["--directory", "/path/to/homemind/ai", "run", "homemind-mcp"],
      "env": {
        "DATABASE_URL": "postgresql://homemind:homemind@localhost:5432/homemind",
        "MQTT_HOST": "localhost"
      }
    }
  }
}
```

## Configuration

Everything is set in `.env` (see `.env.example`). No secret lives in the code.

| Variable | Default | Meaning |
|----------|---------|---------|
| `SIM_SPEED` | `60` | simulated seconds per real second |
| `SIM_SEED` | `42` | same seed + same start = same story |
| `UI_PORT`, `MQTT_PORT`, `POSTGRES_PORT` | `8080`, `1883`, `5432` | ports on the host |
| `POSTGRES_PASSWORD` | `homemind` | database password (demo only) |
| `LLM_BASE_URL` | `http://host.docker.internal:11434/v1` | OpenAI-compatible endpoint |
| `LLM_MODEL` | `qwen2.5-coder:7b` | model name |
| `LLM_API_KEY` | empty | key for hosted models |

The house itself (rooms, thermal parameters, sensors, routine, anomaly rate) is described in
[`devices-sim/config/config.yaml`](devices-sim/config/config.yaml).

## Development

```bash
# C++ (CMake >= 3.24, a C++20 compiler, libcurl and libpq development packages)
cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

# Python (uv); integration tests run when HOMEMIND_TEST_DATABASE_URL points to a database with the schema
cd ai && uv sync && uv run ruff check . && uv run pytest
cd ui && uv sync && uv run ruff check . && uv run pytest
```

CI (GitHub Actions) builds and tests the C++ code, runs ruff and pytest on both Python projects against a
PostgreSQL service, and builds every Docker image.

```
homemind/
├── devices-sim/   C++ simulator: core/ (portable), sim/ (models), app/ (MQTT, config), tests/
├── gateway/       C++ MQTT → TimescaleDB ingestion
├── ai/            Python detection, LLM assistant, MCP server
├── ui/            Python NiceGUI app
├── infra/         SQL schema, Mosquitto configuration
├── demo/          demo recording scripts
└── docs/          screenshots and video
```

## Limitations

- The anomaly rules are tuned on a simulator whose physics they know; real houses are noisier.
- Small local models sometimes misread figures. The traces make that visible.
- Mosquitto and the database have no authentication: this is a local demo, not a deployment.

## Acknowledgements

I used Claude (Anthropic's AI assistant) to help me while building this project.

## License

[MIT](LICENSE)
