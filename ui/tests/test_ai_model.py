from datetime import UTC, datetime, timedelta

from homemind_ui.ai_model import lanes_for, pct, score_bars, timeline_options

T = datetime(2026, 12, 7, 8, 0, tzinfo=UTC)


def row(i: str, t: str, room: str, start: datetime, end: datetime | None, **kw) -> dict:
    return {"id": i, "type": t, "room": room, "sensor": None, "start_ts": start, "end_ts": end, **kw}


def test_lanes_pair_truth_and_ai_per_room() -> None:
    truths = [row("t1", "window_open", "kitchen", T, T + timedelta(minutes=30))]
    alerts = [
        row("a1", "window_open", "kitchen", T, None, detected_ts=T),
        row("a2", "intrusion", "entrance", T, None, detected_ts=T),
    ]

    assert lanes_for(truths, alerts) == ["entrance · AI", "entrance · truth", "kitchen · AI", "kitchen · truth"]


def test_timeline_separates_correct_and_false_alerts() -> None:
    truths = [row("t1", "window_open", "kitchen", T, T + timedelta(minutes=30))]
    alerts = [
        row("a1", "window_open", "kitchen", T, T + timedelta(minutes=20), detected_ts=T + timedelta(minutes=5)),
        row("a2", "window_open", "bedroom", T, None, detected_ts=T),
    ]
    opts = timeline_options(truths, alerts, {"a2"}, T + timedelta(hours=1))
    series = {s["name"]: s for s in opts["series"]}

    assert len(series["Ground truth"]["data"]) == 1
    assert len(series["AI alert (correct)"]["data"]) == 1
    assert len(series["AI alert (false)"]["data"]) == 1

    open_alert = series["AI alert (false)"]["data"][0]["coords"]

    assert open_alert[1][0] == int((T + timedelta(hours=1)).timestamp() * 1000)  # Open alert drawn until now.
    assert len(series["Detection instant"]["data"]) == 2


def test_scores_are_coloured_against_their_threshold() -> None:
    opts = score_bars({"kitchen/temperature": 0.81, "bedroom/humidity": 0.5}, {"kitchen/temperature": 0.7})
    colours = [d["itemStyle"]["color"] for d in opts["series"][0]["data"]]

    assert opts["yAxis"]["data"] == ["bedroom/humidity", "kitchen/temperature"]
    assert colours == ["#38bdf8", "#f87171"]


def test_pct() -> None:
    assert pct(None) == "—" and pct(0.876) == "88 %"
