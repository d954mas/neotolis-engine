"""Capture and validate all Mixing & Crossfades modes in skeletal_showcase.

Run from the repository root against a native skeletal_showcase (attach with --port 17890, or launch
with --host-bin):
python -m tools.devapi.scenarios.skeletal_mixing --port 17890 --out build/skeletal-mixing
The captures and result.json go to the --out directory.
"""

import base64
import json
import math
import re
import sys
from pathlib import Path

from .. import launch
from ..client import DevApiResultError


MODES = ("Crossfade", "Blend space", "Partial body", "Override", "Interruption")
SCENES = ("Skeleton & Pose", "Skinned Meshes", "Order & Instancing", "Mixing & Crossfades", "Baked Crowd", "Stress")


def _texts(client):
    return [node["text"] for node in client.ui_tree()["nodes"] if node.get("visible") and node.get("text")]


def _click_text(client, text):
    node = next(node for node in client.ui_tree()["nodes"] if node.get("visible") and node.get("text") == text)
    bounds = node["bounds"]
    client.ui_click({"x": bounds["x"] + bounds["w"] / 2, "y": bounds["y"] + bounds["h"] / 2})
    client.wait_frames(3)


def _select_scene(client):
    if "Mixing & Crossfades v" in _texts(client):
        return
    # A combo's id is its list; its trigger shows the preview text.
    texts = _texts(client)
    _click_text(client, next(f"{scene} v" for scene in SCENES if f"{scene} v" in texts))
    client.wait_frames(3)
    _click_text(client, "Mixing & Crossfades")


def _select_mode(client, mode):
    if mode in _texts(client) and mode == next((candidate for candidate in MODES if candidate in _texts(client)), None):
        return
    texts = _texts(client)
    _click_text(client, next(candidate for candidate in MODES if candidate in texts))
    client.wait_frames(3)
    _click_text(client, mode)


def _capture(client, output, name):
    result = client.capture_frame(scale=1)
    path = output / f"{name}.png"
    path.write_bytes(base64.b64decode(result["data"]))
    return str(path)


def _wait_for_slots(client, minimum, max_frames=300):
    for _ in range(max_frames):
        alpha = next((text for text in _texts(client) if text.startswith("alpha ")), None)
        if alpha is not None:
            match = re.search(r"slots (\d+)/", alpha)
            if match is not None and int(match.group(1)) >= minimum:
                return
        client.wait_frames(1)
    raise AssertionError(f"Mixing assets did not produce {minimum} occupied slots within {max_frames} frames")


def _wait_for_text(client, suffix, max_frames=60):
    """A click's effect shows a few frames after the click; on web the margin varies per run."""
    for _ in range(max_frames):
        texts = _texts(client)
        if any(text.endswith(suffix) for text in texts):
            return texts
        client.wait_frames(1)
    raise AssertionError(f"no UI text ending with {suffix!r} within {max_frames} frames")


def _assert_mid_crossfade(client, label):
    alpha = next(text for text in _texts(client) if text.startswith("alpha "))
    value = float(re.match(r"alpha ([0-9.]+)", alpha).group(1))
    if not 0.45 <= value <= 0.70:
        raise AssertionError(f"{label}: capture is not mid-crossfade: {alpha}")


def run(client, out_dir):
    client.set_player_enabled(False)  # a real mouse over the window would hide the bot's clicks
    print(json.dumps(_run(client, out_dir), indent=2))


def _wait_for_ui(client, max_frames=600):
    """A fresh host answers before its UI has rendered a frame (web: while packs load)."""
    for _ in range(max_frames):
        try:
            client.ui_tree()
            return
        except DevApiResultError as exc:
            if "has not rendered a frame yet" not in str(exc):
                raise
        client.wait_frames(1)
    raise AssertionError(f"the UI did not render a frame within {max_frames} frames")


def _run(client, out_dir):
    output = Path(out_dir)
    output.mkdir(parents=True, exist_ok=True)
    _wait_for_ui(client)
    _select_scene(client)
    client.wait_frames(5)
    if "Show sources" not in _texts(client):
        raise AssertionError("Mixing scene controls did not become visible")
    if "Sources: on" not in _texts(client):
        client.ui_click("mixing/sources")
        client.wait_frames(3)
    if "Sources: on" not in _texts(client):
        raise AssertionError("Show sources did not enable source previews")

    captures = {}
    telemetry = {}
    for mode in MODES:
        _select_mode(client, mode)
        if mode == "Crossfade":
            _wait_for_slots(client, 1)
            client.ui_click("mixing/run_death")
            client.time_wait(0.55)
            _assert_mid_crossfade(client, "Run to Death")
        elif mode in ("Partial body", "Override"):
            _wait_for_slots(client, 2)
            client.time_wait(0.55)
        else:
            client.wait_frames(5)
        texts = _texts(client)
        alpha = next((text for text in texts if text.startswith("alpha ")), None)
        memory = next((text for text in texts if text.startswith("snapshot ")), None)
        if alpha is None or memory is None:
            raise AssertionError(f"{mode}: missing alpha/ownership telemetry")
        if mode in ("Partial body", "Override") and "slots 2/4" not in alpha:
            raise AssertionError(f"{mode}: completed base transition retained its source: {alpha}")
        phase = next((text for text in texts if text.startswith("phase ")), None)
        if mode == "Blend space" and phase is None:
            raise AssertionError("Blend space: missing normalized phase telemetry")
        if phase is not None:
            phase_value = float(phase.removeprefix("phase "))
            if not math.isfinite(phase_value) or not 0.0 <= phase_value < 1.0:
                raise AssertionError(f"Blend space: invalid normalized phase: {phase}")
        captures[mode] = _capture(client, output, mode.lower().replace(" ", "_"))
        telemetry[mode] = {"alpha": alpha, "memory": memory, "phase": phase}

    _select_mode(client, "Crossfade")
    client.ui_click("mixing/run_death")
    client.time_wait(1.05)
    death_texts = _texts(client)
    if not any(text.startswith("Death t=") for text in death_texts) or any(text.startswith("Stand up t=") for text in death_texts):
        raise AssertionError("Run to Death did not finish on the held death pose")
    client.ui_click("mixing/get_up")
    client.time_wait(0.55)
    _assert_mid_crossfade(client, "Get up")
    get_up_texts = _texts(client)
    if not any(text.startswith("Death t=") for text in get_up_texts) or not any(text.startswith("Stand up t=") for text in get_up_texts):
        raise AssertionError("Get up did not bind the final death pose and stand-up clip")
    captures["Crossfade get up"] = _capture(client, output, "crossfade_get_up")

    _select_mode(client, "Interruption")
    client.ui_click("mixing/reset")
    client.wait_frames(3)
    client.ui_click("mixing/play")
    client.wait_frames(2)
    client.ui_click("mixing/to_jump")
    handoff_texts = _wait_for_text(client, "source; handoffs 1")
    handoff_zero = next(text for text in handoff_texts if text.endswith("source; handoffs 1"))
    handoff_alpha = next(text for text in handoff_texts if text.startswith("alpha "))
    handoff_memory = next(text for text in handoff_texts if text.startswith("snapshot "))
    if not handoff_alpha.startswith("alpha 0.00 |"):
        raise AssertionError(f"Handoff did not start at alpha zero: {handoff_alpha}")
    client.ui_click("mixing/play")
    client.wait_frames(2)
    client.ui_click("mixing/repeat")
    client.time_wait(1.05)
    repeated_texts = _texts(client)
    repeated = next(text for text in repeated_texts if "source; handoffs" in text)
    repeated_memory = next(text for text in repeated_texts if text.startswith("snapshot "))
    count = int(re.search(r"handoffs (\d+)", repeated).group(1))
    if count < 2:
        raise AssertionError(f"Repeat did not interrupt an active transition: {repeated}")
    if repeated_memory != handoff_memory:
        raise AssertionError(f"Interruption memory changed: {handoff_memory} -> {repeated_memory}")
    captures["Interruption repeated"] = _capture(client, output, "interruption_repeated")

    report = {
        "modes": list(MODES),
        "captures": captures,
        "telemetry": telemetry,
        "handoff_zero": handoff_zero,
        "handoff_alpha": handoff_alpha,
        "repeated": repeated,
        "memory": handoff_memory,
    }
    (output / "result.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    return report


if __name__ == "__main__":
    sys.exit(launch.main(run))
