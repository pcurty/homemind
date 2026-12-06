"""Runtime settings, read from environment variables (and from a `.env` file when present)."""

from __future__ import annotations

import os
from dataclasses import dataclass, field
from pathlib import Path

from dotenv import load_dotenv


def _load_dotenv() -> None:
    """Loads the closest `.env` (ui/ or repository root) without overriding real env variables."""
    here = Path(__file__).resolve()
    for parent in here.parents:
        candidate = parent / ".env"
        if candidate.is_file():
            load_dotenv(candidate, override=False)
            return


@dataclass(frozen=True)
class Settings:
    mqtt_host: str = "localhost"
    mqtt_port: int = 1883
    mqtt_topics: tuple[str, ...] = field(default=("home/#",))
    ui_host: str = "0.0.0.0"
    ui_port: int = 8080

    @classmethod
    def from_env(cls) -> Settings:
        _load_dotenv()
        topics = tuple(t.strip() for t in os.getenv("MQTT_TOPICS", "home/#").split(",") if t.strip())
        return cls(
            mqtt_host=os.getenv("MQTT_HOST", cls.mqtt_host),
            mqtt_port=int(os.getenv("MQTT_PORT", str(cls.mqtt_port))),
            mqtt_topics=topics or ("home/#",),
            ui_host=os.getenv("UI_HOST", cls.ui_host),
            ui_port=int(os.getenv("UI_PORT", str(cls.ui_port))),
        )
