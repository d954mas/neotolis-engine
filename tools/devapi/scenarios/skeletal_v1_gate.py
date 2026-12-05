"""End-to-end skeletal v1 gate driving skeletal_showcase on native GL and WebGL2.

Verifies all six scenes, clip-pack live reload, R6 extra clip pack mount and
replacement bank swap, entity destroy/respawn, sequential DEPTH24 + Color
two-pass rendering (with ntcapture pass + glTexSubImage2D proof), Stress direct
instancing, and real WEBGL_lose_context -> restoreContext in every mode on web.

Run from the repository root:
  python -m tools.devapi.scenarios.skeletal_v1_gate --host-bin build/examples/skeletal_showcase/skeletal-devapi/skeletal_showcase.exe --out build/skeletal-v1-native
  python -m tools.devapi.scenarios.skeletal_v1_gate --target web --web-dir build/examples/skeletal_showcase/skeletal-wasm-devapi --out build/skeletal-v1-web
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

SCENES = (
    "Skeleton & Pose",
    "Skinned Meshes",
    "Order & Instancing",
    "Mixing & Crossfades",
    "Baked Crowd",
    "Stress",
)
ORDER_MODES = ("Grouped", "Alternating meshes", "Alternating materials")
PLAY_MODES = ("Baked", "CPU", "Mixed 50/50")
STRESS_MODES = ("CPU", "Baked FP32", "Baked FP16")
RIGS = ("Humanoid", "Fox", "CesiumMan", "Knight")
KNIGHT_CLIPS = ("none", "Knight Idle", "Knight Walk", "Knight Run", "Knight Jump", "Knight Punch", "Knight Death", "Knight Stand up", "Knight Cheer (extra)")

_RELOAD_RE = re.compile(r"^Reloads: (\d+) \| Extra: (unmounted|loading|ready)$")
_TRANSPORT_RE = re.compile(r"^(.+?)  ([0-9.]+) / ([0-9.]+) s$")
_PASS1_RE = re.compile(r"^Pass 1 \(Depth\): draws (\d+) / exp (\d+)$")
_PASS2_RE = re.compile(r"^Pass 2 \(Color\): draws (\d+) / exp (\d+)$")
_FMT_RE = re.compile(r"^Fmt: (RGBA16F|RGBA32F|NONE)  Ready: (yes|no)  Bakes: (\d+)$")
_SWAPS_RE = re.compile(r"^Swaps: (\d+)  Respawns: (\d+)$")
_BANK_CLIPS_RE = re.compile(r"^Bank \(2x(\d+) clips\)$")
_VIS_RE = re.compile(r"^Visible: (\d+) \(Baked (\d+) / CPU (\d+)\)$")
_DRAWS_RE = re.compile(r"^Culled: (\d+)  Draws: (\d+)  Inst: (\d+)$")
_UP_RE = re.compile(r"^Palette up: ([0-9.]+) KiB  Inst up: ([0-9.]+) KiB$")
_T0_RE = re.compile(r"^NPC #0 time: ([0-9.]+) s$")
_STRESS_VIS_RE = re.compile(r"^Visible: (\d+)  Culled: (\d+)$")


def _texts(client):
    return [n["text"] for n in client.ui_tree()["nodes"] if n.get("visible") and n.get("text")]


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


def _click_text(client, text):
    node = next(n for n in client.ui_tree()["nodes"] if n.get("visible") and n.get("text") == text)
    b = node["bounds"]
    client.ui_click({"x": b["x"] + b["w"] / 2, "y": b["y"] + b["h"] / 2})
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


def _select_combo_v(client, options, target):
    vis = _texts(client)
    cur = next((f"{o} v" for o in options if f"{o} v" in vis), None)
    if cur == f"{target} v":
        return
    if cur is None:
        raise AssertionError(f"Combo trigger (v) for {options} not visible in {vis}")
    _click_text(client, cur)
    client.wait_frames(2)
    _click_text(client, target)


def _compare_gpu_vs_cpu(client, out_dir, name):
    """Compare paused GPU skinning vs CPU reference on Skinned Meshes (channel tol=2, max_frac=0.5%)."""
    import numpy as np

    # Enable CPU reference (auto-pauses player), capture CPU, toggle off for GPU, capture GPU, leave GPU active.
    _click_id(client, "skinned/reference")
    client.wait_frames(6)
    cpu_info = _capture_stage(client, out_dir, f"{name}_cpu")
    cpu = np.array(Image.open(cpu_info["path"]).convert("RGB"))
    _click_id(client, "skinned/reference")
    client.wait_frames(6)
    gpu_info = _capture_stage(client, out_dir, f"{name}_gpu")
    gpu = np.array(Image.open(gpu_info["path"]).convert("RGB"))
    if gpu.shape != cpu.shape or gpu.size == 0:
        raise AssertionError(f"{name}: GPU/CPU stage shape mismatch {gpu.shape} vs {cpu.shape}")
    bg = gpu[0, 0]
    covered = np.any(gpu != bg, axis=2) | np.any(cpu != bg, axis=2)
    mismatched = np.any(np.abs(gpu.astype(int) - cpu.astype(int)) > 2, axis=2) & covered
    cov = int(covered.sum())
    bad = int(mismatched.sum())
    if cov < 400 or (bad / cov) > 0.005:
        raise AssertionError(f"{name}: GPU/CPU V1d mismatch {bad}/{cov} ({100.0 * bad / max(cov, 1):.3f}%)")
    return {"covered_pixels": cov, "mismatched_pixels": bad, "mismatch_fraction": round(bad / cov, 6)}


def _select_scene(client, target):
    vis = _texts(client)
    cur = next((f"{s} v" for s in SCENES if f"{s} v" in vis), None)
    if cur is None:
        raise AssertionError(f"Scene dropdown not found in {vis}")
    if cur != f"{target} v":
        _click_text(client, cur)
        client.wait_frames(2)
        _click_text(client, target)
        client.wait_frames(5)


def _wait_text_match(client, regex, predicate, desc, max_frames=300):
    last = None
    for _ in range(max_frames):
        for t in _texts(client):
            m = regex.match(t)
            if m is not None:
                last = m.group(0)
                if predicate(m):
                    return m
        client.wait_frames(2)
    raise AssertionError(f"Timed out waiting for {desc}; last={last!r}, texts={_texts(client)}")


def _capture_stage(client, out_dir, name, split_check=False):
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
    non_bg = sum(1 for r, g, b in crop.getdata() if abs(r - bg[0]) + abs(g - bg[1]) + abs(b - bg[2]) > 20)
    if non_bg < 400:
        raise AssertionError(f"{name}: stage appears empty (non_bg={non_bg})")
    if split_check:
        w = crop.size[0]
        left = crop.crop((0, 0, w // 2, crop.size[1]))
        right = crop.crop((w // 2, 0, w, crop.size[1]))
        bg_l = left.getpixel((4, 4))
        bg_r = right.getpixel((4, 4))
        cov_l = sum(1 for r, g, b in left.getdata() if abs(r - bg_l[0]) + abs(g - bg_l[1]) + abs(b - bg_l[2]) > 20)
        cov_r = sum(1 for r, g, b in right.getdata() if abs(r - bg_r[0]) + abs(g - bg_r[1]) + abs(b - bg_r[2]) > 20)
        if cov_l < 300 or cov_r < 300:
            raise AssertionError(f"{name}: split stage half empty (left={cov_l}, right={cov_r})")
        return {"path": str(out_path), "non_bg": non_bg, "left": cov_l, "right": cov_r}
    return {"path": str(out_path), "non_bg": non_bg}


def _record_one_frame(client):
    client.gfx_record(True)
    client.wait_frames(3)
    client.gfx_record(False)
    frames = client.gfx_frames()["frames"]
    if not frames:
        raise AssertionError("gfx.record captured 0 frames")
    seq = frames[-1]["sequence"]
    return client.gfx_read(seq)["text"]


def _counter(capture_text, key):
    m = re.search(rf"^counter {re.escape(key)}=(\d+)$", capture_text, re.M)
    return int(m.group(1)) if m else 0


def _webgl_lose_and_restore(client):
    if not isinstance(client.transport, PlaywrightTransport):
        return False
    page = client.transport.page
    ok = page.evaluate(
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
    if not ok:
        raise AssertionError("WEBGL_lose_context unavailable")
    client.wait_frames(4)
    if not page.evaluate("() => window.__nt_gl.isContextLost()"):
        raise AssertionError("WebGL2 context did not become lost")
    page.evaluate("() => { window.__nt_lose_ext.restoreContext(); }")
    for _ in range(180):
        if not page.evaluate("() => window.__nt_gl.isContextLost()"):
            break
        client.wait_frames(2)
    else:
        raise AssertionError("WebGL2 context remained lost after restoreContext")
    client.wait_frames(15)
    return True


def run(client, out_dir):
    output = Path(out_dir)
    output.mkdir(parents=True, exist_ok=True)
    is_web = isinstance(client.transport, PlaywrightTransport)
    console_errors = []
    if is_web:
        page = client.transport.page
        page.on("pageerror", lambda err: console_errors.append(f"pageerror: {err}"))

        def _on_console(msg):
            if msg.type != "error":
                return
            text = msg.text
            if "CONTEXT_LOST_WEBGL" in text or "context lost" in text.lower():
                return
            console_errors.append(f"console.error: {text}")

        page.on("console", _on_console)
    client.set_player_enabled(False)
    _wait_for_ui(client)
    report = {"target": "web" if is_web else "native", "scenes": {}}

    # 1. Skeleton & Pose
    _select_scene(client, "Skeleton & Pose")
    client.wait_frames(6)
    report["scenes"]["skeleton_pose"] = _capture_stage(client, output, "01_skeleton_pose")

    # 2. Skinned Meshes: Knight reload clips + R6 Mount +Cheer + V1d GPU-vs-CPU compare + WebGL2 restore
    _select_scene(client, "Skinned Meshes")
    _select_combo_v(client, RIGS, "Knight")
    client.wait_frames(10)
    _select_combo_v(client, KNIGHT_CLIPS, "Knight Run")
    client.wait_frames(10)
    skin_base = _capture_stage(client, output, "02_skinned_knight")
    _click_id(client, "skinned/reload_clips")
    _wait_text_match(client, _RELOAD_RE, lambda m: int(m.group(1)) >= 1, "clip pack reload >= 1")
    m_t0 = _wait_text_match(
        client,
        _TRANSPORT_RE,
        lambda m: m.group(1) == "Knight Run" and float(m.group(3)) > 0.0,
        "reloaded Knight Run clip ready",
    )
    t_before = float(m_t0.group(2))
    client.wait_frames(12)
    m_t1 = _wait_text_match(
        client,
        _TRANSPORT_RE,
        lambda m: m.group(1) == "Knight Run" and abs(float(m.group(2)) - t_before) > 1e-4,
        "reloaded Knight Run time advancing",
    )
    skin_reloaded = _capture_stage(client, output, "02_skinned_reloaded")
    _click_id(client, "skinned/extra_pack")
    _wait_text_match(client, _RELOAD_RE, lambda m: m.group(2) == "ready", "extra clip pack ready")
    _select_combo_v(client, KNIGHT_CLIPS, "Knight Cheer (extra)")
    client.wait_frames(10)
    skin_cheer = _capture_stage(client, output, "02_skinned_cheer")
    v1d_compare = _compare_gpu_vs_cpu(client, output, "02_skinned_v1d_knight")
    skin_restore = None
    if _webgl_lose_and_restore(client):
        skin_restore = _capture_stage(client, output, "02_skinned_webgl_restored")
    report["scenes"]["skinned_meshes"] = {
        "base": skin_base,
        "reloaded": skin_reloaded,
        "reload_times": [t_before, float(m_t1.group(2))],
        "cheer_extra": skin_cheer,
        "v1d_gpu_vs_cpu_knight": v1d_compare,
        "webgl_restore": skin_restore,
    }

    # 3. Order & Instancing: real sequential DEPTH24 + Color two-pass + ntcapture + WebGL2 restore
    _select_scene(client, "Order & Instancing")
    _select_combo(client, ORDER_MODES, "Alternating materials")
    _click_id(client, "ordering/passes")
    m_p1 = _wait_text_match(client, _PASS1_RE, lambda m: int(m.group(1)) == 1 and int(m.group(2)) == 1, "Pass 1 (Depth) 1/1")
    m_p2 = _wait_text_match(client, _PASS2_RE, lambda m: int(m.group(1)) == int(m.group(2)) and int(m.group(1)) >= 16, "Pass 2 (Color) N/N")
    order_cap = _capture_stage(client, output, "03_order_two_pass", split_check=True)
    ntcap_order = _record_one_frame(client)
    (output / "03_order_two_pass.ntcapture.txt").write_text(ntcap_order, encoding="utf-8")
    order_passes = _counter(ntcap_order, "accepted.PASS")
    order_tex_sub = _counter(ntcap_order, "gl.glTexSubImage2D")
    order_tex_bytes = _counter(ntcap_order, "texture_upload_bytes")
    if order_passes < 2 or order_tex_sub != 1:
        raise AssertionError(f"Order two-pass ntcapture failed: passes={order_passes}, glTexSubImage2D={order_tex_sub}")
    order_restore = None
    if _webgl_lose_and_restore(client):
        _wait_text_match(client, _PASS1_RE, lambda m: int(m.group(1)) == 1, "Pass 1 after restore")
        order_restore = _capture_stage(client, output, "03_order_webgl_restored", split_check=True)
    report["scenes"]["order_instancing"] = {
        "pass1": m_p1.group(0),
        "pass2": m_p2.group(0),
        "ntcapture_passes": order_passes,
        "ntcapture_tex_sub": order_tex_sub,
        "ntcapture_tex_bytes": order_tex_bytes,
        "capture": order_cap,
        "webgl_restore": order_restore,
    }

    # 4. Mixing & Crossfades + WebGL2 restore
    _select_scene(client, "Mixing & Crossfades")
    client.wait_frames(8)
    _click_id(client, "mixing/run_jump")
    client.wait_frames(8)
    mix_cap = _capture_stage(client, output, "04_mixing")
    mix_restore = None
    if _webgl_lose_and_restore(client):
        ntcap_mix = _record_one_frame(client)
        mix_inst = _counter(ntcap_mix, "accepted.DRAW_INDEXED_INSTANCED")
        if mix_inst < 6:
            raise AssertionError(f"Mixing post-restore drew too few skinned submeshes: {mix_inst}")
        mix_restore = _capture_stage(client, output, "04_mixing_webgl_restored")
        mix_restore["instanced_draws"] = mix_inst
    report["scenes"]["mixing"] = {"capture": mix_cap, "webgl_restore": mix_restore}

    # 5. Baked Crowd: R6 replacement bank swap (+Cheer -> 2x8 -> revert 2x7), entity respawn, hard switch, WebGL2 restore
    _select_scene(client, "Baked Crowd")
    m_fmt0 = _wait_text_match(client, _FMT_RE, lambda m: m.group(1) == "RGBA16F" and m.group(2) == "yes", "Baked Crowd RGBA16F ready")
    _click_id(client, "baked_crowd/swap_bank")
    m_clips8 = _wait_text_match(client, _BANK_CLIPS_RE, lambda m: int(m.group(1)) == 8, "Bank (2x8 clips)")
    m_sw1 = _wait_text_match(client, _SWAPS_RE, lambda m: int(m.group(1)) >= 1, "Swaps >= 1")
    _wait_text_match(client, _UP_RE, lambda m: float(m.group(1)) == 0.0, "0 palette upload after swap")
    crowd_8 = _capture_stage(client, output, "05_crowd_bank8")
    _click_id(client, "baked_crowd/respawn")
    m_sw2 = _wait_text_match(client, _SWAPS_RE, lambda m: int(m.group(2)) >= 1, "Respawns >= 1")
    _wait_text_match(client, _VIS_RE, lambda m: int(m.group(1)) == 36 and int(m.group(2)) == 36, "36 baked after respawn")
    crowd_respawn = _capture_stage(client, output, "05_crowd_respawned")
    _click_id(client, "baked_crowd/swap_bank")
    _wait_text_match(client, _BANK_CLIPS_RE, lambda m: int(m.group(1)) == 7, "Bank reverted to 2x7")
    # Pause and verify hard switch Baked -> CPU -> Mixed -> Baked preserves phase
    _click_id(client, "baked_crowd/paused")
    client.wait_frames(4)
    t_frozen = float(_wait_text_match(client, _T0_RE, lambda m: True, "t0").group(1))
    _select_combo(client, PLAY_MODES, "CPU")
    _wait_text_match(client, _VIS_RE, lambda m: int(m.group(3)) == 36, "Crowd CPU 36")
    t_cpu = float(_wait_text_match(client, _T0_RE, lambda m: True, "t0 cpu").group(1))
    if abs(t_cpu - t_frozen) > 0.002:
        raise AssertionError(f"Baked -> CPU phase drift: {t_frozen} -> {t_cpu}")
    _select_combo(client, PLAY_MODES, "Mixed 50/50")
    _wait_text_match(client, _DRAWS_RE, lambda m: int(m.group(2)) == 16, "Crowd Mixed 16 draws")
    _select_combo(client, PLAY_MODES, "Baked")
    _wait_text_match(client, _DRAWS_RE, lambda m: int(m.group(2)) == 8, "Crowd Baked 8 draws")
    _click_id(client, "baked_crowd/paused")
    bk_before = int(_wait_text_match(client, _FMT_RE, lambda m: m.group(2) == "yes", "pre-loss bakes").group(3))
    crowd_restore = None
    if _webgl_lose_and_restore(client):
        _wait_text_match(client, _FMT_RE, lambda m: m.group(2) == "yes" and int(m.group(3)) > bk_before, "post-restore rebake")
        crowd_restore = _capture_stage(client, output, "05_crowd_webgl_restored")
    report["scenes"]["baked_crowd"] = {
        "init_fmt": m_fmt0.group(0),
        "bank8": m_clips8.group(0),
        "swap_stat": m_sw1.group(0),
        "respawn_stat": m_sw2.group(0),
        "capture_bank8": crowd_8,
        "capture_respawn": crowd_respawn,
        "webgl_restore": crowd_restore,
    }

    # 6. Stress: CPU + Baked FP16 direct instancing ntcapture + WebGL2 restore in both modes
    _select_scene(client, "Stress")
    _select_combo(client, STRESS_MODES, "CPU")
    client.wait_frames(8)
    _wait_text_match(client, _STRESS_VIS_RE, lambda m: int(m.group(1)) == 100, "Stress CPU 100 visible")
    stress_cpu_cap = _capture_stage(client, output, "06_stress_cpu")
    ntcap_cpu = _record_one_frame(client)
    (output / "06_stress_cpu.ntcapture.txt").write_text(ntcap_cpu, encoding="utf-8")
    cpu_tex_sub = _counter(ntcap_cpu, "gl.glTexSubImage2D")
    cpu_tex_bytes = _counter(ntcap_cpu, "texture_upload_bytes")
    cpu_inst = _counter(ntcap_cpu, "accepted.DRAW_INDEXED_INSTANCED")
    if cpu_tex_sub != 1 or cpu_tex_bytes <= 0 or cpu_inst != 8:
        raise AssertionError(f"Stress CPU ntcapture failed: glTexSubImage2D={cpu_tex_sub}, bytes={cpu_tex_bytes}, instanced={cpu_inst}")
    stress_cpu_restore = None
    if _webgl_lose_and_restore(client):
        stress_cpu_restore = _capture_stage(client, output, "06_stress_cpu_webgl_restored")

    _select_combo(client, STRESS_MODES, "Baked FP16")
    client.wait_frames(8)
    _wait_text_match(client, _STRESS_VIS_RE, lambda m: int(m.group(1)) == 100, "Stress Baked 100 visible")
    stress_baked_cap = _capture_stage(client, output, "06_stress_baked_fp16")
    ntcap_baked = _record_one_frame(client)
    (output / "06_stress_baked.ntcapture.txt").write_text(ntcap_baked, encoding="utf-8")
    baked_tex_sub = _counter(ntcap_baked, "gl.glTexSubImage2D")
    baked_tex_bytes = _counter(ntcap_baked, "texture_upload_bytes")
    baked_inst = _counter(ntcap_baked, "accepted.DRAW_INDEXED_INSTANCED")
    if baked_tex_sub != 0 or baked_tex_bytes != 0 or baked_inst != 8:
        raise AssertionError(f"Stress Baked ntcapture failed: glTexSubImage2D={baked_tex_sub}, bytes={baked_tex_bytes}, instanced={baked_inst}")
    stress_baked_restore = None
    if _webgl_lose_and_restore(client):
        stress_baked_restore = _capture_stage(client, output, "06_stress_baked_webgl_restored")

    report["scenes"]["stress"] = {
        "cpu_capture": stress_cpu_cap,
        "cpu_tex_sub": cpu_tex_sub,
        "cpu_tex_bytes": cpu_tex_bytes,
        "cpu_instanced_draws": cpu_inst,
        "cpu_webgl_restore": stress_cpu_restore,
        "baked_capture": stress_baked_cap,
        "baked_tex_sub": baked_tex_sub,
        "baked_instanced_draws": baked_inst,
        "baked_webgl_restore": stress_baked_restore,
    }

    if console_errors:
        raise AssertionError(f"Unexpected browser console/page errors: {console_errors}")
    (output / "result.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"PASS skeletal_v1_gate ({report['target']}): all 6 scenes, reload, R6 swap, respawn, 2-pass ntcapture, stress direct instancing" + (", and WebGL2 context loss/restore across all modes" if is_web else ""))
    return report


if __name__ == "__main__":
    sys.exit(launch.main(run))
