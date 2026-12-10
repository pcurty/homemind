# HomeMind

[![CI](https://github.com/pcurty/homemind/actions/workflows/ci.yml/badge.svg)](https://github.com/pcurty/homemind/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![Python 3.12](https://img.shields.io/badge/Python-3.12-3776AB?logo=python&logoColor=white)
![MQTT](https://img.shields.io/badge/MQTT-Mosquitto-660066?logo=eclipsemosquitto&logoColor=white)
![TimescaleDB](https://img.shields.io/badge/TimescaleDB-PostgreSQL-FDB515?logo=postgresql&logoColor=white)
![scikit-learn](https://img.shields.io/badge/scikit--learn-Isolation%20Forest-F7931E?logo=scikitlearn&logoColor=white)
![Ollama](https://img.shields.io/badge/LLM-Ollama-000000?logo=ollama&logoColor=white)
![NiceGUI](https://img.shields.io/badge/UI-NiceGUI-5898D4)
![Docker Compose](https://img.shields.io/badge/Docker-Compose-2496ED?logo=docker&logoColor=white)

HomeMind is a simulated connected home with an anomaly detection layer and a chat assistant on top. Simulated
ESP32 sensors publish over MQTT, a gateway stores the readings in TimescaleDB, a Python service looks for
anomalies, and a web UI shows the house, the raw data and what happens between the components.

I built it to work on applied AI for IoT without owning any hardware. The hard part of that kind of project is
usually the data: real sensors are slow to deploy, and you never know exactly when something went wrong. Here
the simulator produces realistic data at up to 600 times real speed, and every anomaly it injects is also
published as ground truth. That makes it possible to measure how well the detection works instead of guessing.

![HomeMind demo](docs/demo.gif)

A kitchen window is left open at x600 speed: the temperature drops, the AI raises an alert, and the assistant
explains why the kitchen is getting cold. Full video: [docs/demo.mp4](docs/demo.mp4).

| House | Behind the scenes |
|-------|-------------------|
| ![House tab](docs/screenshots/house.png) | ![Behind the scenes tab](docs/screenshots/behind-the-scenes.png) |
| **AI / Alerts** | **Assistant** |
| ![AI / Alerts tab](docs/screenshots/ai-alerts.png) | ![Assistant tab](docs/screenshots/assistant.png) |
| **Data** | |
| ![Data tab](docs/screenshots/data.png) | |

## Architecture

```mermaid
flowchart LR
    sim["devices-sim (C++)"] -- MQTT --> broker[("Mosquitto")]
    broker --> gw["gateway (C++)"] --> db[("TimescaleDB")]
    broker --> ai["ai (Python)"]
    db --> ai
    ai -- alerts, scores, answers --> broker
    broker --> ui["ui (Python)"]
    db --> ui
    ai <-.-> llm(["Ollama"])
```

| Component | Role |
|-----------|------|
| `devices-sim/` | Simulates the house (thermal and humidity model, occupant routine, appliances, real weather) and one MQTT client per simulated ESP32. Also injects anomalies and publishes the ground truth. |
| `gateway/` | Subscribes to the sensor topics, validates each message and writes the readings to the database in batches. |
| `ai/` | Anomaly detection (rules and Isolation Forest), evaluation against the ground truth, the chat assistant and an MCP server. |
| `ui/` | NiceGUI web app with five tabs: House, Data, Behind the scenes, AI / Alerts, Assistant. |
| `infra/` | Mosquitto configuration and the SQL schema. |

The C++ and Python parts never call each other. They only share MQTT topics and database tables, so each side
can be replaced without touching the other.

## How it works

The simplest way to describe the system is to follow one kitchen temperature reading.

The simulator advances the house model in fixed 10-second steps of simulated time. The kitchen temperature comes
from a single-node thermal model: heat leaks toward the outdoor temperature, which comes from Open-Meteo for Lyon,
and the radiator, people and cooking add heat. Every 60 simulated seconds the kitchen sensor reads that value,
adds Gaussian noise, rounds it to 0.1 °C and publishes it on `home/kitchen/temperature`:

```json
{"device_id": "esp32-kitchen-01", "ts": "2026-12-07T18:15:00.000Z", "value": 19.4, "unit": "°C"}
```

The timestamp is simulated time. The sensor code only depends on two small interfaces, `ISensor` and
`ITransport`, written with the C++ standard library alone, so a real ESP32 driver could produce the same message.

The gateway receives the message, checks its topic and fields, and puts it in a bounded queue. A writer thread
sends the queue to PostgreSQL with `COPY` every 500 ms or every 2000 rows, whichever comes first.

The `ai` service receives the same message directly from the broker. Twice per real second it runs its rules
on the recent history. If the kitchen cools faster than 4 °C per hour toward the outdoor temperature, it opens an
alert, `window_open` or `heating_window_open` depending on the radiator state. The alert is written to the
database and published on `home/_ai/alerts`, and the UI shows it on the floor plan.

When someone asks the assistant "Why is the kitchen getting cold?", the UI publishes the question on
`home/_assistant/ask`. The `ai` service sends it to the language model together with five read-only tools. The
model calls `get_sensor_history` for the kitchen. The tool returns the recent trend and the open alerts of that
room, and the model writes its answer from that data. Each tool call and its result are published on
`home/_assistant/events` and shown under the answer in the UI.

## Technical choices

**C++ for the devices and the gateway, Python for AI and the UI.** This mirrors how such products are often
split: firmware and ingestion in a compiled language, data work in Python. The cost is two toolchains and two
test setups. I kept the boundary strict (MQTT and SQL only) so that it stays cheap.

**MQTT with Mosquitto.** It is what ESP32 devices actually speak, it is light, and publish/subscribe lets the
gateway, the AI and the UI consume the same stream independently. HTTP polling would have coupled the
components; Kafka would have been far heavier than a single house needs. Sensors publish with QoS 0, so a
reading can be lost when a client is down, which is acceptable for periodic measurements. Ground-truth events
use QoS 1 because the evaluation depends on every one of them.

**TimescaleDB.** It is PostgreSQL, so readings, alerts and ground truth live in one SQL database and can be
joined. InfluxDB was the obvious alternative but would have meant a second query language for the non-time-series
tables. The schema creates a hypertable only when the extension exists and the queries use `date_bin` rather than
`time_bucket`, so everything also runs on plain PostgreSQL, which is what the tests use.

**Rules plus Isolation Forest for detection.** Each anomaly type has a rule based on the physics of the house, so
every alert comes with an explanation a person can check. One Isolation Forest per analog sensor covers what the
rules do not anticipate. With a few days of data, deep models would be hard to train and to explain. The
downside is that the rules are tuned to this simulator.

**Ollama with qwen2.5-coder:7b.** A local model costs nothing per question, keeps the data on the machine and
runs on a consumer GPU (the model weighs about 4.7 GB). A hosted model such as Claude or GPT would reason better,
but needs an API key and sends the data outside. The 7B model has weaknesses that I worked around in the code:
- it often writes tool calls as JSON text instead of structured calls, so the agent accepts both;
- it sometimes answers without calling any tool, so such a first answer is rejected and the model is asked again;
- it rarely chains several tools, so `get_sensor_history` also returns the room's alerts.

It is the only model I tested. The client talks to any OpenAI-compatible endpoint, so switching models or
providers means changing `LLM_BASE_URL`, `LLM_MODEL` and `LLM_API_KEY` in `.env`. I did not use a provider SDK
or an agent framework: the client and the tool loop fit in about 230 lines and are easier to debug that way.

**NiceGUI for the UI.** It lets the whole interface stay in Python and pushes updates to the browser over a
websocket, which suits a live dashboard. A React front end would give more control at the price of a second
language and an API layer. NiceGUI runs as a single process, which is fine for a local demo.

**Docker Compose.** One command starts the six services in the right order with health checks. The C++ images
are multi-stage builds that compile and run the unit tests before producing a small runtime image. Kubernetes
would add nothing for one machine.

**CMake FetchContent for C++ dependencies.** Dependencies are pinned in `cmake/Dependencies.cmake` and built from
source, so a local build and a Docker build are identical. vcpkg or Conan would have added a tool to install.
Only libcurl and libpq come from the system, for their TLS stack and security updates.

## Installation and running

### With Docker

Requirements: Docker with Compose, and Ollama on the host if you want the assistant.

```bash
ollama pull qwen2.5-coder:7b
cp .env.example .env
docker compose up --build
```

The UI is at http://localhost:8080. Set `SIM_SPEED=600` in `.env` to run ten simulated minutes per second.
The containers reach Ollama through `host.docker.internal`; if they cannot, start Ollama with
`OLLAMA_HOST=0.0.0.0`.

To try the detection, open "Behind the scenes", inject "Window open" in the kitchen, then watch the House and
AI / Alerts tabs and ask the assistant why the kitchen is getting cold. The Isolation Forest needs one simulated
day of history before it scores anything (about 2.5 minutes at x600); the rules work immediately.

You can also inject an anomaly from the command line:

```bash
mosquitto_pub -t home/_sim/cmd -m '{"cmd": "inject", "type": "window_open", "room": "kitchen", "duration_min": 30}'
```

### Without Docker

Requirements on Ubuntu 24.04: `build-essential cmake ninja-build git libcurl4-openssl-dev libpq-dev`, a
Mosquitto broker on port 1883, a PostgreSQL server on port 5432 with a `homemind` user (password `homemind`) and
a `homemind` database, and [uv](https://docs.astral.sh/uv/).

```bash
psql "postgresql://homemind:homemind@localhost:5432/homemind" -f infra/sql/init.sql

cmake -S . -B build -G Ninja
cmake --build build

./build/devices-sim/devices-sim devices-sim/config/config.yaml
./build/gateway/gateway
cd ai && uv run homemind-ai
cd ui && uv run homemind-ui
```

Each service runs in its own terminal. The Python services read `.env` if present; for a local run set
`LLM_BASE_URL=http://localhost:11434/v1`, because the default in `.env.example` targets Docker.

### MCP server

The assistant's tools are also exposed as an MCP server over stdio, for clients such as Claude Desktop:

```json
{
  "mcpServers": {
    "homemind": {
      "command": "uv",
      "args": ["--directory", "/path/to/homemind/ai", "run", "homemind-mcp"],
      "env": {"DATABASE_URL": "postgresql://homemind:homemind@localhost:5432/homemind", "MQTT_HOST": "localhost"}
    }
  }
}
```

### Recording the demo

`demo/record_demo.py` drives the UI with Playwright, records it in 1920x1080 and edits the result with ffmpeg
(title card, subtitles, end card). It writes `docs/demo.mp4`, `docs/demo.gif` and the screenshots above. The whole
stack must be running, and the LLM loaded so that the first answer is not delayed by the model start-up.

```bash
cd demo
uv run playwright install --with-deps chromium
uv run python record_demo.py --url http://localhost:8080 --github-url github.com/<user>/homemind
```

## Tests

```bash
cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build
cd ai && uv run pytest && uv run ruff check .
cd ui && uv run pytest && uv run ruff check .
```

The C++ tests use GoogleTest and cover the sensor core, the physical models, the routine, the anomaly engine and
the gateway's message parsing. The Python tests cover the detectors, the evaluation, the assistant loop with a
fake model, and the UI's data helpers. A few integration tests also run real SQL queries; they are skipped unless
`HOMEMIND_TEST_DATABASE_URL` points to a database where `infra/sql/init.sql` has been applied.

GitHub Actions runs the C++ build and tests, ruff and pytest for both Python projects against a PostgreSQL
service, and `docker compose build`.

## Limitations and next steps

The detection results are optimistic. Over 3.7 simulated days with random anomalies, the AI found all 15
injected anomalies with no false alarm. But the rules were written knowing how the simulator behaves, and a real
house is noisier. Testing on a public dataset of real homes would give more honest numbers.

The language model is small. It sometimes misreads a figure or draws a conclusion the data does not support.
The visible tool calls make these mistakes easy to spot, but not less frequent.

Some delays are structural. The fridge failure is only visible after two hours without a compressor cycle on the
meter. The Isolation Forest needs a full simulated day before it starts.

The Docker setup is built in CI but not run end to end there. A smoke test that starts the stack and checks that
readings reach the database would close that gap.

The database has no retention or compression policy, so it grows by about 110 rows per real second at x600. The
schema is applied only when the database volume is first created; a schema change currently requires
`docker compose down -v`.

Mosquitto and PostgreSQL run without authentication or TLS. This is fine on a local machine and nowhere else.

The sensor core is written to be portable, but no ESP32 firmware exists yet.

## Development

Most of the code was written with Claude Code (Anthropic). I defined the project goals, directed the work and
reviewed the result, and I am working through each technical decision documented here.

## License

MIT, see [LICENSE](LICENSE).
