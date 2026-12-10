import random
from collections import deque

from homemind_ai.alerts import AlertManager
from homemind_ai.detectors import Detection
from homemind_ai.evaluation import evaluate
from homemind_ai.model import AnomalyModel
from homemind_ai.store import HOUR_MS, MINUTE_MS, Series

T0 = 1_796_600_000_000


def det(t: str = "window_open", room: str = "kitchen", start: int = T0) -> Detection:
    return Detection(t, room, "temperature", start, 0.8, "msg")


def test_alert_lifecycle() -> None:
    m = AlertManager(close_after_ms=15 * MINUTE_MS)
    events = m.update([det()], T0 + MINUTE_MS)

    assert [e for e, _ in events] == ["opened"]
    assert m.update([det()], T0 + 5 * MINUTE_MS) == []  # Still open: no duplicate.
    assert m.update([], T0 + 10 * MINUTE_MS) == []

    events = m.update([], T0 + 21 * MINUTE_MS)

    assert [e for e, _ in events] == ["closed"]
    assert events[0][1].end_ms == T0 + 5 * MINUTE_MS


def truth(i: str, t: str, room: str, start: int, end: int | None, sensor: str | None = None) -> dict:
    return {"id": i, "type": t, "room": room, "sensor": sensor, "start_ms": start, "end_ms": end}


def alert(i: str, t: str, room: str, detected: int, sensor: str | None = None) -> dict:
    return {"id": i, "type": t, "room": room, "sensor": sensor, "start_ms": detected, "detected_ms": detected}


def test_evaluation_metrics() -> None:
    now = T0 + 10 * HOUR_MS
    truths = [
        truth("w", "window_open", "kitchen", T0, T0 + 30 * MINUTE_MS),
        truth("f", "fridge_failure", "kitchen", T0 + HOUR_MS, T0 + 5 * HOUR_MS),
        truth("s", "stuck_sensor", "bedroom", T0 + 2 * HOUR_MS, T0 + 4 * HOUR_MS, "humidity"),
        truth("recent", "intrusion", "entrance", now - 5 * MINUTE_MS, None),  # Too recent to be counted yet.
    ]
    alerts = [
        alert("a1", "heating_window_open", "kitchen", T0 + 6 * MINUTE_MS),  # Right family, wrong exact type.
        alert("a2", "stuck_sensor", "bedroom", T0 + 2 * HOUR_MS + 30 * MINUTE_MS, "humidity"),
        alert("a3", "window_open", "bedroom", T0 + 7 * HOUR_MS),  # False alarm.
        alert("a4", "intrusion", "entrance", now - 3 * MINUTE_MS),  # Early but correct: not a false alarm.
    ]
    m = evaluate(truths, alerts, now)

    assert m.detected_truth == 2 and m.missed_truth == 1
    assert m.recall == 2 / 3
    assert m.precision == 3 / 4
    assert m.false_alerts == ["a3"]
    assert m.mean_delay_min == (6 + 30) / 2
    assert m.classification_accuracy == 0.5
    assert m.per_type["fridge_failure"]["detected"] == 0


def test_unusual_behaviour_matches_any_problem_in_its_room() -> None:
    truths = [truth("f", "fridge_failure", "kitchen", T0, T0 + HOUR_MS)]
    m = evaluate(truths, [alert("u", "unusual_behaviour", "kitchen", T0 + 20 * MINUTE_MS)], T0 + 3 * HOUR_MS)

    assert m.recall == 1.0 and m.precision == 1.0


def test_empty_inputs_give_undefined_metrics() -> None:
    m = evaluate([], [], T0)

    assert m.precision is None and m.recall is None and m.f1 is None


def test_isolation_forest_flags_an_unseen_behaviour() -> None:
    rng = random.Random(0)
    pts = []

    for m in range(0, 2 * 24 * 60):
        hour = (m / 60) % 24

        pts.append((T0 + m * MINUTE_MS, round(20 + 0.5 * (hour > 7) + rng.gauss(0, 0.1), 1)))

    s = {"kitchen/temperature": Series("kitchen/temperature", deque(pts, maxlen=12_000))}
    model = AnomalyModel(min_history_h=6, history_days=2)
    now = pts[-1][0]

    assert model.maybe_train(s, now)

    normal = model.scores(s, now)["kitchen/temperature"]
    crash = [(now + m * MINUTE_MS, round(20 - 0.25 * m, 1)) for m in range(1, 31)]

    s["kitchen/temperature"].points.extend(crash)

    abnormal = model.scores(s, now + 30 * MINUTE_MS)["kitchen/temperature"]

    assert abnormal > normal + 0.1
    assert abnormal >= model.models["kitchen/temperature"].threshold
