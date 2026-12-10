"""HomeMind AI service: subscribes to the sensor topics, detects anomalies, publishes and stores alerts.

Published topics: home/_ai/alerts (events), home/_ai/alerts/open (retained list), home/_ai/scores,
home/_ai/stats, home/_ai/metrics (retained), home/_ai/status (retained, LWT).
Chat assistant: questions on home/_assistant/ask, tool calls and answers on home/_assistant/events.
"""

from __future__ import annotations

import json
import logging
import signal
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from typing import Any

import paho.mqtt.client as mqtt

from homemind_ai.alerts import Alert, AlertManager
from homemind_ai.assistant.agent import Assistant, ToolTrace
from homemind_ai.assistant.llm import ChatClient, LlmError
from homemind_ai.assistant.tools import HomeTools
from homemind_ai.config import Settings
from homemind_ai.db import AiDatabase
from homemind_ai.detectors import run_rules
from homemind_ai.evaluation import evaluate
from homemind_ai.model import AnomalyModel
from homemind_ai.store import HOUR_MS, SensorStore

log = logging.getLogger("homemind_ai")
PREFIX = "home"


def iso(ms: int | None) -> str | None:
    if ms is None:
        return None

    return time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(ms / 1000)) + f".{ms % 1000:03d}Z"


def alert_payload(event: str, a: Alert) -> dict[str, Any]:
    return {
        "event": event,
        "id": a.id,
        "type": a.type,
        "room": a.room,
        "sensor": a.sensor,
        "start": iso(a.start_ms),
        "detected": iso(a.detected_ms),
        "end": iso(a.end_ms),
        "score": round(a.score, 3),
        "message": a.message,
        "evidence": a.evidence,
    }


class Service:
    def __init__(self, settings: Settings) -> None:
        self.settings = settings
        self.store = SensorStore(PREFIX)
        self.db = AiDatabase(settings.database_url)
        self.alerts = AlertManager()
        self.model = AnomalyModel()
        self.stop = threading.Event()
        self.connected = False
        self.cycle_ms = 0.0
        self.alerts_total = 0
        self.last_metrics: dict[str, Any] | None = None
        self._dangling_closed = False
        self.latest_scores: dict[str, Any] | None = None
        self.assistant = Assistant(HomeTools(self.db_for_tools(), lambda: self.latest_scores), ChatClient(settings.llm))
        # One question at a time: a local model answers faster sequentially than in parallel.
        self.chat_pool = ThreadPoolExecutor(max_workers=1, thread_name_prefix="assistant")
        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="homemind-ai", protocol=mqtt.MQTTv311)

        self.client.will_set(f"{PREFIX}/_ai/status", "offline", qos=1, retain=True)

        self.client.on_connect = self._on_connect
        self.client.on_disconnect = self._on_disconnect
        self.client.on_message = self._on_message

        self.client.reconnect_delay_set(1, 10)

    def db_for_tools(self) -> AiDatabase:
        # Separate connection: the detection loop and the assistant thread must not share one psycopg connection.
        return AiDatabase(self.settings.database_url)

    # MQTT callbacks run in paho's network thread.
    def _on_connect(self, client: mqtt.Client, _u: Any, _f: Any, rc: Any, _p: Any) -> None:
        if rc.is_failure:
            return

        self.connected = True

        # Sensor topics only (home/{room}/{sensor}); the store also rejects any `_`-prefixed internal topic.
        client.subscribe(f"{PREFIX}/+/+", qos=0)
        client.subscribe(f"{PREFIX}/_assistant/ask", qos=1)
        client.publish(f"{PREFIX}/_ai/status", "online", qos=1, retain=True)
        log.info("MQTT connected, listening to sensor topics")

    def _on_disconnect(self, _c: mqtt.Client, _u: Any, _f: Any, _rc: Any, _p: Any) -> None:
        self.connected = False

    def _on_message(self, _c: mqtt.Client, _u: Any, msg: mqtt.MQTTMessage) -> None:
        try:
            data = json.loads(msg.payload)
        except ValueError:
            return

        if msg.topic == f"{PREFIX}/_assistant/ask":
            if isinstance(data, dict) and isinstance(data.get("question"), str):
                self.chat_pool.submit(self.answer, data)

            return

        self.store.add(msg.topic, data)

    def answer(self, request: dict[str, Any]) -> None:
        rid = str(request.get("id", ""))
        topic = "_assistant/events"

        def on_tool(t: ToolTrace) -> None:
            self.publish(
                topic,
                {
                    "id": rid,
                    "kind": "tool",
                    "name": t.name,
                    "arguments": t.arguments,
                    "result": t.result,
                    "duration_ms": t.duration_ms,
                },
                qos=1,
            )

        log.info("assistant question: %s", request["question"][:200])
        try:
            result = self.assistant.ask(request["question"], request.get("history"), on_tool)
        except LlmError as exc:
            log.warning("assistant failed: %s", exc)
            self.publish(topic, {"id": rid, "kind": "error", "error": str(exc)}, qos=1)

            return

        self.publish(
            topic,
            {
                "id": rid,
                "kind": "answer",
                "answer": result.answer,
                "model": self.settings.llm.model,
                "rounds": result.rounds,
                "tool_calls": len(result.trace),
                "duration_ms": result.duration_ms,
            },
            qos=1,
        )

    def publish(self, topic: str, payload: Any, retain: bool = False, qos: int = 0) -> None:
        if self.connected:
            self.client.publish(f"{PREFIX}/{topic}", json.dumps(payload, default=str), qos=qos, retain=retain)

    def load_history(self) -> None:
        rows = self.db.load_history(self.settings.history_h)

        for r in rows:
            if r["value"] is not None:
                self.store.add_point(f"{r['room']}/{r['sensor']}", int(r["ts"]), float(r["value"]))

        log.info("loaded %d historical readings from the database", len(rows))

    def cycle(self) -> None:
        now = self.store.sim_now_ms

        if now is None:
            return

        if not self._dangling_closed and self.db.connected:
            self.db.close_dangling_alerts(now)

            self._dangling_closed = True

        t0 = time.perf_counter()
        series = self.store.snapshot()
        detections = run_rules(series, now)

        if self.model.maybe_train(series, now):
            log.info("isolation forests trained for %d sensors", len(self.model.models))

        scores = self.model.scores(series, now)
        explained = {d.room for d in detections} | self.alerts.rooms_with_open_alerts()

        detections += self.model.unusual(scores, now, explained)

        events = self.alerts.update(detections, now)

        for event, alert in events:
            self.alerts_total += event == "opened"
            log.info("alert %s: %s %s/%s — %s", event, alert.type, alert.room, alert.sensor or "-", alert.message)
            self.db.upsert_alert(alert)
            self.publish("_ai/alerts", alert_payload(event, alert), qos=1)

        if events:
            self.publish_open()

        self.cycle_ms = (time.perf_counter() - t0) * 1000
        self.latest_scores = {
            "ts": iso(now),
            "scores": scores,
            "thresholds": {k: round(m.threshold, 3) for k, m in self.model.models.items()},
            "model": self.model.status() | {"trained_at": iso(self.model.trained_at)},
        }

        # Retained so that the MCP server (a separate process) can read the latest scores at any time.
        self.publish("_ai/scores", self.latest_scores, retain=True)

    def publish_open(self) -> None:
        self.publish("_ai/alerts/open", [alert_payload("open", a) for a in self.alerts.open.values()], retain=True)

    def evaluate(self) -> None:
        now = self.store.sim_now_ms

        if now is None:
            return

        data = self.db.evaluation_data(now - int(self.settings.eval_window_h * HOUR_MS))

        if data is None:
            return

        truths, alerts = data
        metrics = evaluate(truths, alerts, now).to_dict()

        metrics |= {
            "computed_at": iso(now),
            "truth_total": len(truths),
            "alerts_total": len(alerts),
            "window_h": self.settings.eval_window_h,
        }

        self.last_metrics = metrics

        self.publish("_ai/metrics", metrics, retain=True)

    def run(self) -> None:
        self.client.connect_async(self.settings.mqtt_host, self.settings.mqtt_port, keepalive=30)
        self.client.loop_start()
        self.load_history()
        self.publish_open()

        last_stats = last_eval = 0.0
        last_processed = self.store.processed

        while not self.stop.is_set():
            self.cycle()

            now = time.time()

            if now - last_stats >= 1.0:
                processed = self.store.processed

                self.publish(
                    "_ai/stats",
                    {
                        "wall_ts": int(now * 1000),
                        "processed": processed,
                        "rate": (processed - last_processed) / max(now - last_stats, 1e-6) if last_stats else 0.0,
                        "cycle_ms": round(self.cycle_ms, 1),
                        "alerts_open": len(self.alerts.open),
                        "alerts_total": self.alerts_total,
                        "model_trained": bool(self.model.models),
                        "db_connected": self.db.connected,
                    },
                )

                last_stats, last_processed = now, processed

            if now - last_eval >= self.settings.eval_every_s:
                self.evaluate()

                last_eval = now

            self.stop.wait(self.settings.cycle_s)

        self.client.publish(f"{PREFIX}/_ai/status", "offline", qos=1, retain=True).wait_for_publish(2)
        self.chat_pool.shutdown(wait=False, cancel_futures=True)
        self.client.disconnect()
        self.client.loop_stop()


def main() -> None:
    logging.basicConfig(level=logging.INFO, format="%(asctime)s [%(levelname)s] %(name)s: %(message)s")

    service = Service(Settings.from_env())

    signal.signal(signal.SIGTERM, lambda *_: service.stop.set())
    signal.signal(signal.SIGINT, lambda *_: service.stop.set())
    service.run()
