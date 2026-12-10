from __future__ import annotations

import os
from dataclasses import dataclass, field
from pathlib import Path

from dotenv import load_dotenv

from homemind_ai.assistant.llm import LlmConfig


def _load_dotenv() -> None:
    for parent in Path(__file__).resolve().parents:
        if (parent / ".env").is_file():
            load_dotenv(parent / ".env", override=False)

            return


@dataclass(frozen=True)
class Settings:
    mqtt_host: str = "localhost"
    mqtt_port: int = 1883
    database_url: str = "postgresql://homemind:homemind@localhost:5432/homemind"
    cycle_s: float = 0.5  # Real seconds between two detection cycles (10 simulated minutes at x600 → 5 min).
    history_h: float = 72.0  # Simulated hours of history reloaded from the database at startup.
    eval_every_s: float = 15.0
    eval_window_h: float = 24.0 * 7
    llm: LlmConfig = field(default_factory=LlmConfig)

    @classmethod
    def from_env(cls) -> Settings:
        _load_dotenv()

        return cls(
            mqtt_host=os.getenv("MQTT_HOST", cls.mqtt_host),
            mqtt_port=int(os.getenv("MQTT_PORT", str(cls.mqtt_port))),
            database_url=os.getenv("DATABASE_URL", cls.database_url),
            cycle_s=float(os.getenv("AI_CYCLE_S", str(cls.cycle_s))),
            history_h=float(os.getenv("AI_HISTORY_H", str(cls.history_h))),
            eval_every_s=float(os.getenv("AI_EVAL_EVERY_S", str(cls.eval_every_s))),
            eval_window_h=float(os.getenv("AI_EVAL_WINDOW_H", str(cls.eval_window_h))),
            llm=LlmConfig(
                base_url=os.getenv("LLM_BASE_URL", LlmConfig.base_url),
                model=os.getenv("LLM_MODEL", LlmConfig.model),
                api_key=os.getenv("LLM_API_KEY", ""),
                timeout_s=float(os.getenv("LLM_TIMEOUT_S", str(LlmConfig.timeout_s))),
            ),
        )
