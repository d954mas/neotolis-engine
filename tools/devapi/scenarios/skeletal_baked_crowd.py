"""Verify Baked Crowd on native GL and WebGL2 in skeletal_showcase.

Run from the repository root:
  python -m tools.devapi.scenarios.skeletal_baked_crowd --host-bin build/examples/skeletal_showcase/native-debug/skeletal_showcase.exe --out build/skeletal-baked-native
  python -m tools.devapi.scenarios.skeletal_baked_crowd --target web --web-dir build/examples/skeletal_showcase/wasm-debug --out build/skeletal-baked-web
"""

import base64
import io
import json
import re
import sys
from pathlib import Path

from PIL import Image

from .. import launch
from ..client import DevApiResultError
from ..transport import PlaywrightTransport

SCENES = ("Skeleton & Pose", "Skinned Meshes", "Order & Instancing", "Mixing & Crossfades", "Baked Crowd", "Stress")
PLAY_MODES = ("Baked", "CPU", "Mixed 50/50")

_FMT_RE = re.compile(r"^Fmt: (RGBA16F|RGBA32F|NONE)  Ready: (yes|no)  Bakes: (\d+)$")
_VRAM_RE = re.compile(r"^VRAM: ([0-9.]+) KiB  Frames: (\d+)$")
_VIS_RE = re.compile(r"^Visible: (\d+) \(Baked (\d+) / CPU (\d+)\)$")
_DRAWS_RE = re.compile(r"^Culled: (\d+)  Draws: (\d+)  Inst: (\d+)$")
_UP_RE = re.compile(r"^Palette up: ([0-9.]+) KiB  Inst up: ([0-9.]+) KiB$")
_T0_RE = re.compile(r"^NPC #0 time: ([0-9.]+) s$")


def _texts(client):
    return [node["text"] for node in client.ui_tree()["nodes"] if node.get("visible") and node.get("text")]


def _click_text(client, text):
    node = next(node for node in client.ui_tree()["nodes"] if node.get("visible") and node.get("text") == text)
    bounds = node["bounds"]
    client.ui_click({"x": bounds["x"] + bounds["w"] / 2, "y": bounds["y"] + bounds["h"] / 2})
    client.wait_frames(3)


def _click_id(client, widget_id):
    client.ui_click(widget_id)
    client.wait_frames(3)


def _select_combo(client, options, target):
    vis = _texts(client)
    cur = next((o for o in options if o in vis), None)
    if cur == target:
        return
    if cur is None:
        raise AssertionError(f"Combo trigger for {options} not visible in {vis}")
    _click_text(client, cur)
    client.wait_frames(2)
    _click_text(client, target)


def _wait_for_ui(client, max_frames=600):
    for _ in range(max_frames):
        try:
            client.ui_tree()
            return
        except DevApiResultError as exc:
            if "has not rendered a frame yet" not in str(exc):
                raise
            client.wait_frames(1)
    raise AssertionError("skeletal_showcase never rendered a UI frame")


def _parse_status(client):
    m_fmt = m_vram = m_vis = m_draws = m_up = m_t0 = None
    for text in _texts(client):
        if m_fmt is None:
            m_fmt = _FMT_RE.match(text)
        if m_vram is None:
            m_vram = _VRAM_RE.match(text)
        if m_vis is None:
            m_vis = _VIS_RE.match(text)
        if m_draws is None:
            m_draws = _DRAWS_RE.match(text)
        if m_up is None:
            m_up = _UP_RE.match(text)
        if m_t0 is None:
            m_t0 = _T0_RE.match(text)
    if None in (m_fmt, m_vram, m_vis, m_draws, m_up, m_t0):
        return None
    return {
        "raw": f"{m_fmt.group(0)} | {m_vram.group(0)} | {m_vis.group(0)} | {m_draws.group(0)} | {m_up.group(0)} | {m_t0.group(0)}",
        "fmt": m_fmt.group(1),
        "ready": m_fmt.group(2) == "yes",
        "bk": int(m_fmt.group(3)),
        "vram_kib": float(m_vram.group(1)),
        "frames": int(m_vram.group(2)),
        "visible": int(m_vis.group(1)),
        "baked": int(m_vis.group(2)),
        "cpu": int(m_vis.group(3)),
        "culled": int(m_draws.group(1)),
        "draws": int(m_draws.group(2)),
        "instances": int(m_draws.group(3)),
        "pal_up_kib": float(m_up.group(1)),
        "inst_up_kib": float(m_up.group(2)),
        "t0": float(m_t0.group(1)),
    }


def _wait_status(client, predicate, description, max_frames=300):
    last = None
    for _ in range(max_frames):
        st = _parse_status(client)
        if st is not None:
            last = st
            if predicate(st):
                return st
        client.wait_frames(2)
    raise AssertionError(f"Timed out waiting for {description}; last status={last}")


def _stage_crop_and_capture(client, out_dir, name):
    """Crop the exact 3D stage element bounds (excluding all UI labels) and verify non-empty rendering."""
    tree = client.ui_tree()
    stage = client.ui_element("skeletal_showcase/stage")["node"]["bounds"]
    frame = client.capture_frame(scale=1)
    img = Image.open(io.BytesIO(base64.b64decode(frame["data"]))).convert("RGB")
    vp = tree["viewport"]
    sx, sy = vp["w"] / tree["width"], vp["h"] / tree["height"]
    x0 = max(0, int(vp["x"] + stage["x"] * sx))
    h = int(stage["h"] * sy)
    y0 = max(0, int(vp["y"] + (tree["height"] - stage["y"]) * sy) - h)
    x1 = min(img.size[0], x0 + int(stage["w"] * sx))
    y1 = min(img.size[1], y0 + h)
    crop = img.crop((x0, y0, x1, y1))
    out_path = out_dir / f"{name}.png"
    crop.save(out_path)
    bg = crop.getpixel((4, 4))
    mask = [abs(r - bg[0]) + abs(g - bg[1]) + abs(bl - bg[2]) > 24 for r, g, bl in crop.getdata()]
    non_bg = sum(mask)
    if non_bg < 500:
        raise AssertionError(f"{name}: 3D stage appears empty (non_bg={non_bg}, crop=({x0},{y0},{x1},{y1}))")
    return str(out_path), non_bg, mask


def _silhouette_iou(mask_a, mask_b):
    inter = sum(1 for a, b in zip(mask_a, mask_b) if a and b)
    union = sum(1 for a, b in zip(mask_a, mask_b) if a or b)
    return (inter / union) if union > 0 else 0.0


def _select_scene(client, target):
    texts = _texts(client)
    current = next((f"{s} v" for s in SCENES if f"{s} v" in texts), None)
    if current is None:
        raise AssertionError(f"Scene dropdown not found in {texts}")
    if current != f"{target} v":
        _click_text(client, current)
        client.wait_frames(2)
        _click_text(client, target)


def run(client, out_dir):
    output = Path(out_dir)
    output.mkdir(parents=True, exist_ok=True)
    client.set_player_enabled(False)
    _wait_for_ui(client)

    _select_scene(client, "Baked Crowd")
    st_init = _wait_status(
        client,
        lambda s: s["ready"] and s["draws"] == 8 and s["pal_up_kib"] == 0.0 and s["baked"] == 36 and s["cpu"] == 0 and s["fmt"] == "RGBA16F" and s["bk"] >= 1,
        "Baked Crowd initial 1-bank FP16 ready",
    )
    cap_baked, cov_baked, _ = _stage_crop_and_capture(client, output, "baked_fp16")

    # Live RGBA16F -> RGBA32F rebake (exact 2x KiB, incremented bake count, draws intact) and restore
    _click_id(client, "baked_crowd/format")
    st_fp32 = _wait_status(
        client,
        lambda s: s["ready"] and s["fmt"] == "RGBA32F" and abs(s["vram_kib"] - st_init["vram_kib"] * 2.0) < 0.2 and s["bk"] > st_init["bk"] and s["draws"] == 8 and s["baked"] == 36 and s["pal_up_kib"] == 0.0,
        "RGBA32F live rebake",
    )
    cap_fp32, _, _ = _stage_crop_and_capture(client, output, "baked_fp32")
    _click_id(client, "baked_crowd/format")
    st_fp16 = _wait_status(
        client,
        lambda s: s["ready"] and s["fmt"] == "RGBA16F" and abs(s["vram_kib"] - st_init["vram_kib"]) < 0.2 and s["bk"] > st_fp32["bk"] and s["draws"] == 8 and s["baked"] == 36 and s["pal_up_kib"] == 0.0,
        "RGBA16F restore",
    )

    # Pause at a non-zero phase, capture paused Baked, then switch Baked -> CPU -> Mixed -> Baked preserving phase & visual pose
    _wait_status(client, lambda s: s["t0"] > 0.05, "non-zero t0 phase")
    _click_id(client, "baked_crowd/paused")
    client.wait_frames(4)
    t_frozen = _parse_status(client)["t0"]
    cap_paused_baked, _, mask_paused_baked = _stage_crop_and_capture(client, output, "paused_baked")

    _select_combo(client, PLAY_MODES, "CPU")
    st_cpu = _wait_status(
        client,
        lambda s: s["cpu"] == 36 and s["baked"] == 0 and s["pal_up_kib"] > 0.0 and s["draws"] == 8,
        "Path -> CPU switch",
    )
    if abs(st_cpu["t0"] - t_frozen) > 0.002:
        raise AssertionError(f"Baked -> CPU lost phase: {t_frozen} -> {st_cpu['t0']}")
    cap_cpu, _, mask_paused_cpu = _stage_crop_and_capture(client, output, "paused_cpu")
    switch_iou = _silhouette_iou(mask_paused_baked, mask_paused_cpu)
    if switch_iou < 0.85:
        raise AssertionError(f"Paused Baked vs CPU silhouette diverged (IoU={switch_iou:.3f})")

    _select_combo(client, PLAY_MODES, "Mixed 50/50")
    st_mixed = _wait_status(
        client,
        lambda s: s["cpu"] == 18 and s["baked"] == 18 and s["pal_up_kib"] > 0.0 and s["draws"] == 16,
        "Path -> Mixed 50/50",
    )
    if abs(st_mixed["t0"] - t_frozen) > 0.002:
        raise AssertionError(f"CPU -> Mixed lost phase: {t_frozen} -> {st_mixed['t0']}")

    _select_combo(client, PLAY_MODES, "Baked")
    st_baked_back = _wait_status(
        client,
        lambda s: s["baked"] == 36 and s["cpu"] == 0 and s["pal_up_kib"] == 0.0 and s["draws"] == 8,
        "Path -> Baked restore",
    )
    if abs(st_baked_back["t0"] - t_frozen) > 0.002:
        raise AssertionError(f"Mixed -> Baked lost phase: {t_frozen} -> {st_baked_back['t0']}")

    # Single-character CPU override among baked crowd (NPC #0 on CPU -> 16 draws: 1 CPU + 35 Baked per mesh)
    _click_id(client, "baked_crowd/npc0_cpu")
    st_npc0 = _wait_status(
        client,
        lambda s: s["cpu"] == 1 and s["baked"] == 35 and s["pal_up_kib"] > 0.0 and s["draws"] == 16,
        "NPC #0 on CPU",
    )
    _click_id(client, "baked_crowd/npc0_cpu")
    _click_id(client, "baked_crowd/paused")
    st_pre_loss = _wait_status(
        client,
        lambda s: s["baked"] == 36 and s["cpu"] == 0 and s["pal_up_kib"] == 0.0 and s["ready"],
        "restore live baked crowd",
    )

    # On WebGL2, prove real WEBGL_lose_context -> context lost observed -> restoreContext -> bank rebaked (bk incremented)
    context_restore = None
    if isinstance(client.transport, PlaywrightTransport):
        page = client.transport.page
        bk_before = st_pre_loss["bk"]
        ok_lost = page.evaluate(
            """() => {
                const canvas = document.querySelector('canvas');
                const gl = canvas && canvas.getContext('webgl2');
                const ext = gl && gl.getExtension('WEBGL_lose_context');
                if (!ext) return false;
                window.__nt_gl = gl;
                window.__nt_lose_ext = ext;
                ext.loseContext();
                return true;
            }"""
        )
        if not ok_lost:
            raise AssertionError("WEBGL_lose_context extension unavailable on WebGL2 canvas")
        client.wait_frames(5)
        if not page.evaluate("() => window.__nt_gl.isContextLost()"):
            raise AssertionError("WebGL2 context did not report lost after loseContext()")
        page.evaluate("() => { window.__nt_lose_ext.restoreContext(); }")
        for _ in range(150):
            if not page.evaluate("() => window.__nt_gl.isContextLost()"):
                break
            client.wait_frames(2)
        else:
            raise AssertionError("WebGL2 context remained lost after restoreContext()")
        st_restored = _wait_status(
            client,
            lambda s: s["bk"] > bk_before and s["ready"] and s["draws"] == 8 and s["pal_up_kib"] == 0.0 and s["baked"] == 36,
            f"WebGL2 post-restore bank rebake (bk > {bk_before})",
            max_frames=300,
        )
        _stage_crop_and_capture(client, output, "webgl2_context_restored")
        context_restore = st_restored["raw"]

    report = {
        "init": st_init["raw"],
        "baked_coverage": cov_baked,
        "fp32_rebake": st_fp32["raw"],
        "fp16_restore": st_fp16["raw"],
        "path_cpu": st_cpu["raw"],
        "paused_baked_vs_cpu_iou": round(switch_iou, 4),
        "path_mixed": st_mixed["raw"],
        "path_baked_back": st_baked_back["raw"],
        "npc0_cpu": st_npc0["raw"],
        "context_restore": context_restore,
        "captures": {
            "baked_fp16": cap_baked,
            "baked_fp32": cap_fp32,
            "paused_baked": cap_paused_baked,
            "paused_cpu": cap_cpu,
        },
    }
    (output / "result.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    return report


if __name__ == "__main__":
    sys.exit(launch.main(run))
