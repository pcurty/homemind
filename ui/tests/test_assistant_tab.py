from homemind_ui.tabs.assistant import MAX_RESULT_CHARS, history_for, pretty


def test_history_keeps_the_last_exchanges() -> None:
    turns = [{"role": "user" if i % 2 == 0 else "assistant", "content": str(i)} for i in range(10)]

    assert [t["content"] for t in history_for(turns)] == ["4", "5", "6", "7", "8", "9"]


def test_tool_results_are_shown_verbatim_but_bounded() -> None:
    assert pretty({"temperature": "13.0 °C"}) == '{\n  "temperature": "13.0 °C"\n}'

    long = pretty({"points": list(range(5000))})

    assert len(long) < MAX_RESULT_CHARS + 30 and long.endswith("(truncated)")


def test_time_series_stay_on_one_line_per_point() -> None:
    text = pretty({"points": [["Fri 20:00", 19.5], ["Fri 22:00", 19.1]]})

    assert '["Fri 20:00", 19.5]' in text and '["Fri 22:00", 19.1]' in text
