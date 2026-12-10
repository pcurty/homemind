"""Records the HomeMind demo: a scripted walk through the UI, then an ffmpeg edit with title, subtitles and end card.

Usage (with the whole stack running, see the README):
    cd demo && uv run playwright install chromium && uv run python record_demo.py --url http://localhost:8080

Outputs: docs/demo.mp4, docs/demo.gif (< 10 MB) and one screenshot per tab in docs/screenshots/.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
import time
from dataclasses import dataclass, field
from pathlib import Path

import imageio_ffmpeg
from playwright.sync_api import Page, sync_playwright

ROOT = Path(__file__).resolve().parent.parent
WIDTH, HEIGHT = 1920, 1080
CARD_SECONDS = 4
GIF_LIMIT_BYTES = 10 * 1024 * 1024
# Each attempt trades smoothness for size until the GIF fits under GitHub's comfortable README size.
GIF_ATTEMPTS = [(960, 8), (800, 7), (720, 6), (640, 5)]

CARD_HTML = """<!doctype html><html><head><meta charset="utf-8"><style>
body {{ margin: 0; width: {w}px; height: {h}px; display: flex; align-items: center; justify-content: center;
  background: radial-gradient(circle at 30% 30%, #18223a 0%, #0b1020 60%); font-family: 'Ubuntu Sans', 'DejaVu Sans', sans-serif; color: #e6ebf5; }}
.box {{ text-align: center; }}
h1 {{ font-size: 120px; margin: 0; letter-spacing: -2px; }}
h1 span {{ color: #38bdf8; }}
p {{ font-size: 40px; color: #a5b4cf; margin: 24px 0 0; }}
.small {{ font-size: 30px; color: #8a97b4; margin-top: 48px; font-family: 'DejaVu Sans Mono', monospace; }}
</style></head><body><div class="box">{body}</div></body></html>"""


@dataclass
class Recorder:
    """Keeps the subtitle timeline while the scenario runs (times relative to the start of the recording)."""

    started: float = field(default_factory=time.monotonic)
    captions: list[tuple[float, str]] = field(default_factory=list)

    def caption(self, text: str) -> None:
        self.captions.append((time.monotonic() - self.started, text))

    def now(self) -> float:
        return time.monotonic() - self.started


def ffmpeg() -> str:
    return shutil.which("ffmpeg") or imageio_ffmpeg.get_ffmpeg_exe()


def run(*args: str) -> None:
    subprocess.run([ffmpeg(), "-hide_banner", "-loglevel", "error", "-y", *args], check=True)


def open_tab(page: Page, name: str) -> None:
    page.get_by_role("tab", name=name).click()
    page.wait_for_timeout(800)


def scenario(page: Page, rec: Recorder, shots: Path) -> float:
    """The demo itself. Returns the recording time at which the edited video should start."""
    page.goto(args.url)
    page.get_by_role("tab", name="House").wait_for()
    page.wait_for_timeout(4000)  # Let the first live values arrive before the camera "starts".
    start = rec.now()

    rec.caption("A simulated home in Lyon: live sensors, real weather, simulated clock")
    open_tab(page, "House")
    page.wait_for_timeout(6500)

    rec.caption("Behind the scenes: C++ devices → MQTT → C++ gateway → TimescaleDB → Python AI → UI")
    open_tab(page, "Behind the scenes")
    page.wait_for_timeout(4500)
    rec.caption("Every MQTT message, live")
    page.get_by_text("Live MQTT feed").scroll_into_view_if_needed()
    page.wait_for_timeout(3500)
    page.mouse.wheel(0, -4000)
    page.wait_for_timeout(800)

    rec.caption("Time x600: ten simulated minutes per second")
    page.get_by_role("button", name="x600", exact=True).click()
    page.wait_for_timeout(3500)

    rec.caption("Injecting an anomaly: the kitchen window is left open")
    page.get_by_label("Target").click()
    page.get_by_role("option", name="kitchen", exact=True).click()
    page.get_by_label("Minutes (0 = auto)").fill("240")
    page.wait_for_timeout(800)
    page.get_by_role("button", name="Inject").click()
    page.wait_for_timeout(3500)
    page.get_by_role("button", name="x60", exact=True).click()
    page.screenshot(path=str(shots / "behind-the-scenes.png"))

    rec.caption("The kitchen cools down fast and the AI raises an alert")
    open_tab(page, "House")
    page.locator(".hm-chip.on-alert").first.wait_for(timeout=60_000)
    page.wait_for_timeout(6000)
    page.screenshot(path=str(shots / "house.png"))

    rec.caption("AI vs ground truth: precision, recall, detection delay")
    open_tab(page, "AI / Alerts")
    page.wait_for_timeout(7000)
    page.screenshot(path=str(shots / "ai-alerts.png"))

    rec.caption("Ask the house: a local LLM (Ollama) with read-only tools")
    open_tab(page, "Assistant")
    page.wait_for_timeout(1500)
    page.get_by_role("button", name="Why is the kitchen getting cold?").click()
    page.get_by_text("Tool calls (").last.wait_for(timeout=240_000)
    page.locator("text=/Tool calls \\(\\d+\\) ·/").last.wait_for(timeout=240_000)
    page.wait_for_timeout(5000)
    rec.caption("Every tool call and the exact data returned are shown")
    header = page.get_by_text("Tool calls (").last
    details = page.get_by_text("data returned").last
    # The UI folds the trace when the answer arrives; that update can land after our click, so check and retry.
    for _ in range(3):
        if details.is_visible():
            break
        header.click()
        page.wait_for_timeout(1500)
    page.screenshot(path=str(shots / "assistant.png"))
    details.scroll_into_view_if_needed()
    page.wait_for_timeout(6000)
    rec.caption("")
    return start


def screenshot_data_tab(browser_context_factory, shots: Path) -> None:
    page = browser_context_factory()
    page.goto(args.url)
    open_tab(page, "Data")
    page.wait_for_timeout(6000)
    page.screenshot(path=str(shots / "data.png"))
    page.close()


def render_card(page: Page, body: str, path: Path) -> None:
    page.set_content(CARD_HTML.format(w=WIDTH, h=HEIGHT, body=body))
    page.wait_for_timeout(300)
    page.screenshot(path=str(path))


def srt(captions: list[tuple[float, str]], offset: float, end: float) -> str:
    def stamp(t: float) -> str:
        t = max(t, 0.0)
        return f"{int(t // 3600):02d}:{int(t % 3600 // 60):02d}:{int(t % 60):02d},{int(t * 1000 % 1000):03d}"

    out = []
    for i, (t, text) in enumerate(captions):
        stop = captions[i + 1][0] if i + 1 < len(captions) else end
        if text:
            out.append(f"{len(out) + 1}\n{stamp(t - offset)} --> {stamp(stop - offset)}\n{text}\n")
    return "\n".join(out)


def make_gif(mp4: Path, gif: Path, work: Path) -> None:
    for width, fps in GIF_ATTEMPTS:
        palette = work / "palette.png"
        scale = f"fps={fps},scale={width}:-1:flags=lanczos"
        run("-i", str(mp4), "-vf", f"{scale},palettegen=stats_mode=diff:max_colors=128", str(palette))
        run("-i", str(mp4), "-i", str(palette), "-lavfi", f"{scale}[x];[x][1:v]paletteuse=dither=bayer:bayer_scale=4", str(gif))
        if gif.stat().st_size < GIF_LIMIT_BYTES:
            print(f"GIF {width}px @ {fps} fps: {gif.stat().st_size / 1e6:.1f} MB")
            return
    print(f"warning: GIF still {gif.stat().st_size / 1e6:.1f} MB")


def main() -> None:
    docs = ROOT / "docs"
    shots = docs / "screenshots"
    shots.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="homemind-demo-"))

    with sync_playwright() as p:
        browser = p.chromium.launch()
        context = browser.new_context(viewport={"width": WIDTH, "height": HEIGHT}, record_video_dir=str(work), record_video_size={"width": WIDTH, "height": HEIGHT})
        page = context.new_page()
        rec = Recorder()
        start = scenario(page, rec, shots)
        end = rec.now()
        raw = Path(page.video.path())
        context.close()

        plain = browser.new_context(viewport={"width": WIDTH, "height": HEIGHT})
        screenshot_data_tab(plain.new_page, shots)
        cards = plain.new_page()
        render_card(cards, "<h1>Home<span>Mind</span></h1><p>A simulated connected home, with applied AI on top</p><p>C++ · MQTT · TimescaleDB · Python · local LLM</p>", work / "title.png")
        render_card(cards, f"<h1>Home<span>Mind</span></h1><p>Source code, architecture and technical choices</p><div class='small'>{args.github_url}</div>", work / "end.png")
        plain.close()
        browser.close()

    subtitles = work / "subtitles.srt"
    subtitles.write_text(srt(rec.captions, start, end), encoding="utf-8")
    style = "FontName=Ubuntu Sans,FontSize=13,PrimaryColour=&H00FFFFFF,BackColour=&H80000000,BorderStyle=4,Outline=0,Shadow=0,MarginV=22"
    body = work / "body.mp4"
    run("-ss", f"{start:.2f}", "-to", f"{end:.2f}", "-i", str(raw), "-vf", f"subtitles={subtitles}:force_style='{style}',fps=30", "-c:v", "libx264", "-crf", "22", "-pix_fmt", "yuv420p", str(body))
    for name in ("title", "end"):
        run("-loop", "1", "-t", str(CARD_SECONDS), "-i", str(work / f"{name}.png"), "-vf", "fps=30,format=yuv420p", "-c:v", "libx264", "-crf", "22", str(work / f"{name}.mp4"))
    parts = work / "parts.txt"
    parts.write_text("".join(f"file '{work / n}.mp4'\n" for n in ("title", "body", "end")), encoding="utf-8")
    mp4 = docs / "demo.mp4"
    run("-f", "concat", "-safe", "0", "-i", str(parts), "-c", "copy", "-movflags", "+faststart", str(mp4))
    make_gif(mp4, docs / "demo.gif", work)
    print(f"video: {mp4} ({mp4.stat().st_size / 1e6:.1f} MB), screenshots: {shots}")
    if not args.keep:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--url", default="http://localhost:8080", help="URL of the HomeMind UI")
    parser.add_argument("--github-url", default="github.com/pcurty/homemind", help="link shown on the end card")
    parser.add_argument("--keep", action="store_true", help="keep the raw recording and intermediate files")
    args = parser.parse_args()
    main()
