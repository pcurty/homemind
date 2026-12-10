from __future__ import annotations

from dataclasses import asdict, dataclass, field
from typing import Any

from homemind_ai.store import MINUTE_MS

# Detection families: an alert must name the right room and the right kind of problem to count.
# The generic statistical alert matches any problem in its room.
FAMILY = {
    "window_open": "window",
    "heating_window_open": "window",
    "intrusion": "intrusion",
    "stuck_sensor": "sensor",
    "silent_sensor": "sensor",
    "fridge_failure": "fridge",
    "unusual_behaviour": "*",
}
EARLY_MS = 5 * MINUTE_MS  # An alert slightly before the truth start still counts (start estimates are coarse).
GRACE_MS = 30 * MINUTE_MS  # Time left to the AI after a truth event ends (or starts, while it is ongoing).


@dataclass
class TypeMetrics:
    truth: int = 0
    detected: int = 0
    alerts: int = 0
    true_alerts: int = 0
    delays_min: list[float] = field(default_factory=list)


@dataclass
class Metrics:
    precision: float | None
    recall: float | None
    f1: float | None
    mean_delay_min: float | None
    classification_accuracy: float | None
    tp_alerts: int
    fp_alerts: int
    detected_truth: int
    missed_truth: int
    per_type: dict[str, dict[str, Any]]
    matches: dict[str, list[str]]  # truth id -> matching alert ids
    false_alerts: list[str]

    def to_dict(self) -> dict[str, Any]:
        return asdict(self)


def matches(alert: dict[str, Any], truth: dict[str, Any], now: int) -> bool:
    family = FAMILY.get(alert["type"])

    if family is None or (family != "*" and family != FAMILY.get(truth["type"])):
        return False

    if truth.get("room") and alert.get("room") != truth["room"]:
        return False

    if family == "sensor" and truth.get("sensor") and alert.get("sensor") != truth["sensor"]:
        return False

    end = truth["end_ms"] if truth.get("end_ms") is not None else now

    return truth["start_ms"] - EARLY_MS <= alert["detected_ms"] <= end + GRACE_MS


def evaluate(truths: list[dict[str, Any]], alerts: list[dict[str, Any]], now: int) -> Metrics:
    """Compares AI alerts with the simulator's ground truth.

    precision = alerts matching a real anomaly / all alerts
    recall    = anomalies matched by at least one alert / anomalies the AI had time to detect
    delay     = first matching alert detection time - anomaly start (simulated minutes)
    """

    eligible = [t for t in truths if t.get("end_ms") is not None or now - t["start_ms"] >= GRACE_MS]
    per_type: dict[str, TypeMetrics] = {}
    match_map: dict[str, list[str]] = {}
    matched_alerts: set[str] = set()
    exact_type = 0

    for t in eligible:
        tm = per_type.setdefault(t["type"], TypeMetrics())

        tm.truth += 1

        hits = [a for a in alerts if matches(a, t, now)]
        match_map[t["id"]] = [a["id"] for a in hits]

        matched_alerts.update(a["id"] for a in hits)
        if hits:
            tm.detected += 1

            first = min(a["detected_ms"] for a in hits)

            tm.delays_min.append(max(0.0, (first - t["start_ms"]) / MINUTE_MS))
            exact_type += any(a["type"] == t["type"] for a in hits)

    # Alerts on anomalies that are still too recent to be "eligible" are not false alarms either.
    for t in truths:
        if t not in eligible:
            matched_alerts.update(a["id"] for a in alerts if matches(a, t, now))

    for a in alerts:
        tm = per_type.setdefault(a["type"], TypeMetrics())

        tm.alerts += 1
        tm.true_alerts += a["id"] in matched_alerts

    tp = sum(a["id"] in matched_alerts for a in alerts)
    fp = len(alerts) - tp
    detected = sum(tm.detected for tm in per_type.values())
    delays = [d for tm in per_type.values() for d in tm.delays_min]
    precision = tp / len(alerts) if alerts else None
    recall = detected / len(eligible) if eligible else None
    f1 = 2 * precision * recall / (precision + recall) if precision and recall else None

    return Metrics(
        precision=precision,
        recall=recall,
        f1=f1,
        mean_delay_min=sum(delays) / len(delays) if delays else None,
        classification_accuracy=exact_type / detected if detected else None,
        tp_alerts=tp,
        fp_alerts=fp,
        detected_truth=detected,
        missed_truth=len(eligible) - detected,
        per_type={
            k: {
                "truth": v.truth,
                "detected": v.detected,
                "alerts": v.alerts,
                "true_alerts": v.true_alerts,
                "mean_delay_min": sum(v.delays_min) / len(v.delays_min) if v.delays_min else None,
            }
            for k, v in sorted(per_type.items())
        },
        matches=match_map,
        false_alerts=[a["id"] for a in alerts if a["id"] not in matched_alerts],
    )
