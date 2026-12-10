from __future__ import annotations

import json
import urllib.error
import urllib.request
from dataclasses import dataclass
from typing import Any


class LlmError(RuntimeError):
    pass


@dataclass(frozen=True)
class LlmConfig:
    base_url: str = "http://localhost:11434/v1"  # Ollama's OpenAI-compatible endpoint.
    model: str = "qwen2.5-coder:7b"
    api_key: str = ""
    timeout_s: float = 180.0  # The first request also loads the model into memory.


class ChatClient:
    """Minimal client for any OpenAI-compatible chat completions endpoint (Ollama, OpenAI, Anthropic's compat API).

    One code path for every provider: only `base_url`, `model` and `api_key` change, all from `.env`.
    """

    def __init__(self, config: LlmConfig) -> None:
        self.config = config

    def complete(self, messages: list[dict[str, Any]], tools: list[dict[str, Any]]) -> dict[str, Any]:
        """Returns the assistant message of the first choice."""
        body = {
            "model": self.config.model,
            "messages": messages,
            "temperature": 0.2,
        }
        if tools:
            body["tools"] = [{"type": "function", "function": t} for t in tools]
        headers = {"Content-Type": "application/json"}
        if self.config.api_key:
            headers["Authorization"] = f"Bearer {self.config.api_key}"
        request = urllib.request.Request(
            self.config.base_url.rstrip("/") + "/chat/completions",
            data=json.dumps(body).encode(),
            headers=headers,
            method="POST",
        )
        try:
            with urllib.request.urlopen(request, timeout=self.config.timeout_s) as response:
                payload = json.loads(response.read())
        except urllib.error.HTTPError as exc:
            raise LlmError(f"LLM HTTP {exc.code}: {exc.read()[:300].decode(errors='replace')}") from exc
        except (urllib.error.URLError, TimeoutError) as exc:
            raise LlmError(f"cannot reach the LLM at {self.config.base_url}: {exc}") from exc
        try:
            return payload["choices"][0]["message"]
        except (KeyError, IndexError, TypeError) as exc:
            raise LlmError(f"unexpected LLM response: {str(payload)[:300]}") from exc
