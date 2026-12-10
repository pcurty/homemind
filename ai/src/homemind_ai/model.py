from __future__ import annotations

import math
from dataclasses import dataclass
from datetime import UTC, datetime
from typing import Any
from zoneinfo import ZoneInfo

import numpy as np
from sklearn.ensemble import IsolationForest

from homemind_ai.detectors import Detection, fridge_edges
from homemind_ai.store import ANALOG_SENSORS, HOUR_MS, MINUTE_MS, Series

SAMPLE_STEP_MS = 10 * MINUTE_MS
TZ = ZoneInfo("Europe/Paris")


class _Arrays:
    """numpy view of a series for fast window queries."""

    def __init__(self, s: Series) -> None:
        pts = list(s.points)
        self.t = np.fromiter((p[0] for p in pts), dtype=np.int64, count=len(pts))
        self.v = np.fromiter((p[1] for p in pts), dtype=np.float64, count=len(pts))

    def window(self, start: int, end: int) -> tuple[np.ndarray, np.ndarray]:
        i, j = np.searchsorted(self.t, start), np.searchsorted(self.t, end, side="right")

        return self.t[i:j], self.v[i:j]

    def at(self, ts: int) -> float | None:
        j = np.searchsorted(self.t, ts, side="right")

        return float(self.v[j - 1]) if j > 0 else None


def _slope(t: np.ndarray, v: np.ndarray) -> float:
    if len(t) < 3:
        return 0.0

    x = (t - t[0]) / HOUR_MS
    var = float(np.var(x))

    return float(np.cov(x, v, bias=True)[0, 1] / var) if var > 0 else 0.0


def _hour(ts: int) -> tuple[float, float]:
    h = datetime.fromtimestamp(ts / 1000, tz=UTC).astimezone(TZ)
    a = 2 * math.pi * (h.hour + h.minute / 60) / 24

    return math.sin(a), math.cos(a)


def features(arrays: dict[str, _Arrays], key: str, ts: int) -> list[float] | None:
    """Behaviour of one analog sensor around `ts`: level, dynamics, context (outdoor, heater, time of day)."""

    a = arrays.get(key)

    if a is None:
        return None

    value = a.at(ts)

    if value is None:
        return None

    room, sensor = key.split("/")
    hs, hc = _hour(ts)
    t15, v15 = a.window(ts - 15 * MINUTE_MS, ts)
    t60, v60 = a.window(ts - 60 * MINUTE_MS, ts)

    if len(t60) < 3:
        return None

    if sensor == "temperature":
        out = arrays.get("outdoor/temperature")
        outdoor = out.at(ts) if out else None
        heater = arrays.get(f"{room}/heater")
        heating = np.mean([heater.at(ts - k * 6 * MINUTE_MS) or 0.0 for k in range(5)]) if heater else 0.0

        return [
            value,
            _slope(t15, v15),
            _slope(t60, v60),
            value - (outdoor if outdoor is not None else value),
            float(heating),
            hs,
            hc,
        ]

    if sensor == "humidity":
        return [value, _slope(t15, v15), _slope(t60, v60), hs, hc]

    if sensor == "power":
        t120, v120 = a.window(ts - 120 * MINUTE_MS, ts)
        edges = len(fridge_edges(list(zip(t120.tolist(), v120.tolist(), strict=True)), (60.0, 170.0)))

        return [value, value - float(np.min(v60)), float(edges), hs, hc]

    return None


@dataclass
class SensorModel:
    forest: IsolationForest
    threshold: float
    samples: int


class AnomalyModel:
    """One Isolation Forest per analog sensor, retrained periodically on the recent history.

    Scores use the original paper's anomaly score s = 2^(-E(h)/c): ~0.5 for ordinary points, close to 1 for
    points isolated in few splits. Each sensor's alert threshold sits just above its own training distribution.
    """

    # A full day of history is required: a model that never saw an evening flags every evening as unusual.
    def __init__(
        self,
        min_history_h: float = 24.0,
        retrain_every_h: float = 6.0,
        history_days: float = 3.0,
        persistence_min: float = 20.0,
    ) -> None:
        self.min_history_ms = int(min_history_h * HOUR_MS)
        self.retrain_every_ms = int(retrain_every_h * HOUR_MS)
        self.history_ms = int(history_days * 24 * HOUR_MS)
        self.persistence_ms = int(persistence_min * MINUTE_MS)
        self.models: dict[str, SensorModel] = {}
        self.trained_at: int | None = None
        self._above_since: dict[str, int] = {}

    @staticmethod
    def modelled(series: dict[str, Series]) -> list[str]:
        return sorted(k for k, s in series.items() if s.sensor in ANALOG_SENSORS and s.room != "outdoor")

    def maybe_train(self, series: dict[str, Series], now: int) -> bool:
        if self.trained_at is not None and now - self.trained_at < self.retrain_every_ms:
            return False

        arrays = {k: _Arrays(s) for k, s in series.items()}
        trained = {}

        for key in self.modelled(series):
            a = arrays[key]

            if len(a.t) == 0 or now - int(a.t[0]) < self.min_history_ms:
                continue

            start = max(int(a.t[0]) + HOUR_MS, now - self.history_ms)
            rows = [f for ts in range(start, now, SAMPLE_STEP_MS) if (f := features(arrays, key, ts)) is not None]

            if len(rows) < 30:
                continue

            x = np.asarray(rows)
            forest = IsolationForest(n_estimators=150, random_state=0).fit(x)
            train_scores = -forest.score_samples(x)
            threshold = max(0.65, float(np.quantile(train_scores, 0.995)) + 0.03)
            trained[key] = SensorModel(forest, threshold, len(rows))

        if trained:
            self.models.update(trained)

            self.trained_at = now

        return bool(trained)

    def scores(self, series: dict[str, Series], now: int) -> dict[str, float]:
        arrays = {k: _Arrays(s) for k, s in series.items()}
        out = {}

        for key, model in self.models.items():
            f = features(arrays, key, now)

            if f is not None:
                out[key] = round(float(-model.forest.score_samples(np.asarray([f]))[0]), 3)

        return out

    def unusual(self, scores: dict[str, float], now: int, explained_rooms: set[str]) -> list[Detection]:
        """Generic alert when a sensor stays above its threshold and no rule explains what happens in the room."""

        out = []

        for key, score in scores.items():
            model = self.models[key]

            if score < model.threshold:
                self._above_since.pop(key, None)
                continue

            since = self._above_since.setdefault(key, now)
            room, sensor = key.split("/")

            if now - since < self.persistence_ms or room in explained_rooms:
                continue

            out.append(
                Detection(
                    "unusual_behaviour",
                    room,
                    sensor,
                    since,
                    min(1.0, score),
                    f"{room.replace('_', ' ').capitalize()} {sensor} behaves unusually (anomaly score {score:.2f} "
                    f"above its learned threshold {model.threshold:.2f} for {(now - since) / MINUTE_MS:.0f} min).",
                    {"score": score, "threshold": round(model.threshold, 3), "series": key},
                )
            )

        return out

    def status(self) -> dict[str, Any]:
        return {
            "trained": bool(self.models),
            "trained_at_ms": self.trained_at,
            "sensors": {k: {"samples": m.samples, "threshold": round(m.threshold, 3)} for k, m in self.models.items()},
        }
