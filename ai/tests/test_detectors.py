import random
from collections import deque

from homemind_ai.detectors import (
    RuleConfig,
    detect_fridge_failure,
    detect_intrusion,
    detect_silent,
    detect_stuck,
    detect_windows,
    run_rules,
)
from homemind_ai.store import HOUR_MS, MINUTE_MS, SensorStore, Series

T0 = 1_796_600_000_000
CFG = RuleConfig()


def series(key: str, points: list[tuple[int, float]]) -> Series:
    return Series(key, deque(points, maxlen=12_000))


def temps(
    start: float, slope_per_h: float, minutes: int, noise: float = 0.05, seed: int = 1
) -> list[tuple[int, float]]:
    rng = random.Random(seed)

    return [(T0 + m * MINUTE_MS, round(start + slope_per_h * m / 60 + rng.gauss(0, noise), 1)) for m in range(minutes)]


def test_store_only_accepts_sensor_topics() -> None:
    store = SensorStore()
    ok = {"device_id": "d", "ts": "2026-12-07T06:30:00.000Z", "value": 19.4, "unit": "°C"}

    assert store.add("home/kitchen/temperature", ok)
    assert not store.add("home/_sim/state", {"ts": ok["ts"], "value": 1})
    assert not store.add("home/_truth/events", ok)
    assert not store.add("home/kitchen/temperature", {"ts": "bad", "value": 1})
    assert not store.add("home/kitchen/temperature", {**ok, "ts": "2026-12-07T06:00:00.000Z"})  # out of order
    assert list(store.snapshot()) == ["kitchen/temperature"]


def test_open_window_with_heater_off() -> None:
    s = {
        "kitchen/temperature": series("kitchen/temperature", temps(19.5, -12.0, 15)),
        "kitchen/heater": series("kitchen/heater", [(T0, 0.0)]),
        "outdoor/temperature": series("outdoor/temperature", [(T0, 2.0)]),
    }
    found = detect_windows(s, T0 + 14 * MINUTE_MS, CFG)

    assert [d.type for d in found] == ["window_open"]
    assert found[0].room == "kitchen" and found[0].evidence["slope_c_per_h"] < -8


def test_open_window_with_heating_on_is_classified_separately() -> None:
    s = {
        "living_room/temperature": series("living_room/temperature", temps(20.5, -9.0, 15)),
        "living_room/heater": series("living_room/heater", [(T0, 1.0)]),
    }

    assert [d.type for d in detect_windows(s, T0 + 14 * MINUTE_MS, CFG)] == ["heating_window_open"]


def test_normal_cooling_is_not_a_window() -> None:
    s = {"bedroom/temperature": series("bedroom/temperature", temps(19.0, -1.5, 15))}

    assert detect_windows(s, T0 + 14 * MINUTE_MS, CFG) == []


def alarm_house(disarm_after_s: int | None) -> dict[str, Series]:
    armed = T0
    door = armed + 3 * HOUR_MS
    alarm = [(armed, 1.0)] + ([(door + disarm_after_s * 1000, 0.0)] if disarm_after_s is not None else [])

    return {
        "entrance/alarm": series("entrance/alarm", alarm),
        "entrance/door": series(
            "entrance/door", [(armed, 1.0), (armed + 20_000, 0.0), (door, 1.0), (door + 15_000, 0.0)]
        ),
        "entrance/motion": series("entrance/motion", [(armed, 1.0), (armed + 60_000, 0.0)]),
    }


def test_intrusion_when_nobody_disarms() -> None:
    door = T0 + 3 * HOUR_MS
    found = detect_intrusion(alarm_house(None), door + 2 * MINUTE_MS, CFG)

    assert len(found) == 1 and found[0].start_ms == door
    assert detect_intrusion(alarm_house(None), door + 30_000, CFG) == []  # Entry delay not elapsed yet.


def test_occupant_coming_home_is_not_an_intrusion() -> None:
    assert detect_intrusion(alarm_house(10), T0 + 4 * HOUR_MS, CFG) == []


def test_stuck_sensor_needs_a_run_of_identical_values() -> None:
    noisy = temps(20.0, 0.0, 30, noise=0.1, seed=4)

    assert detect_stuck({"k/temperature": series("kitchen/temperature", noisy)}, T0 + 30 * MINUTE_MS, CFG) == []

    frozen = noisy[:10] + [(T0 + m * MINUTE_MS, 19.8) for m in range(10, 30)]
    found = detect_stuck({"kitchen/temperature": series("kitchen/temperature", frozen)}, T0 + 30 * MINUTE_MS, CFG)

    assert len(found) == 1 and found[0].sensor == "temperature"
    assert detect_stuck({"kitchen/motion": series("kitchen/motion", [(T0 + i, 0.0) for i in range(30)])}, T0, CFG) == []


def test_silent_sensor() -> None:
    pts = [(T0 + m * MINUTE_MS, 20.0 + m % 3 * 0.1) for m in range(30)]
    s = {"kitchen/temperature": series("kitchen/temperature", pts)}

    assert detect_silent(s, T0 + 35 * MINUTE_MS, CFG) == []

    found = detect_silent(s, T0 + 45 * MINUTE_MS, CFG)

    assert len(found) == 1 and found[0].type == "silent_sensor"


def meter(fridge_running: bool, hours: float = 4.0) -> Series:
    rng = random.Random(2)
    pts, t = [], T0

    while t < T0 + hours * HOUR_MS:
        minute = (t - T0) // MINUTE_MS
        on = fridge_running and minute % 50 < 15

        pts.append((t, round(75 + (105 if on else 0) + rng.gauss(0, 3))))
        t += 30_000

    return series("meter/power", pts)


def test_fridge_failure_from_the_whole_house_meter() -> None:
    now = T0 + 4 * HOUR_MS

    assert detect_fridge_failure({"meter/power": meter(True)}, now, CFG) == []

    found = detect_fridge_failure({"meter/power": meter(False)}, now, CFG)

    assert len(found) == 1 and found[0].room == "kitchen"


def test_silent_sensor_is_not_reported_twice() -> None:
    frozen = [(T0 + m * MINUTE_MS, 19.8) for m in range(20)]
    s = {"kitchen/temperature": series("kitchen/temperature", frozen)}
    found = run_rules(s, T0 + 60 * MINUTE_MS)

    assert [d.type for d in found] == ["silent_sensor"]
