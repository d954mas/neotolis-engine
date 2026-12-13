"""Verify the anti-aliasing recipe in aa_showcase on native GL and WebGL2.

Each mode is picked through its button, the frame is captured, and the teal sphere's silhouette is
measured: anti-aliasing turns hard stair steps into blended edge pixels. On WebGL2 a real context loss
must restore the same MSAA and FXAA frames. Render scale 50 % halves the scene target; there MSAA and
FXAA are compared with Off at 50 %, whose bilinear upscale already blends every stair step.

Build aa_showcase with the DevAPI groups it uses, in a tree of its own:
  cmake --preset native-debug -B build/_cmake/devapi-smoke -DNT_DEVAPI_ENABLED=ON -DNT_DEVAPI_GROUP_CORE=ON -DNT_DEVAPI_GROUP_TIME=ON -DNT_DEVAPI_GROUP_CAPTURE=ON -DNT_DEVAPI_GROUP_INPUT=ON -DNT_DEVAPI_GROUP_UI=ON -DNT_UI_DEBUG_TOOLS=ON
  cmake --build build/_cmake/devapi-smoke --target aa_showcase
  (web: the same flags with --preset wasm-debug -B build/_cmake/wasm-devapi)

Run from the repository root:
  python -m tools.devapi.scenarios.aa_showcase --host-bin build/examples/aa_showcase/devapi-smoke/aa_showcase.exe --out build/aa-native
  python -m tools.devapi.scenarios.aa_showcase --target web --web-dir build/examples/aa_showcase/wasm-devapi --out build/aa-web
"""

import base64
import io
import json
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image

from .. import launch
from ..client import DevApiResultError
from ..transport import PlaywrightTransport

_SCALE_RE = re.compile(r"^(\d+) %  (\d+)x(\d+)$")
# The sphere's top-right arc lies on the bare background: a pixel there is the background, the sphere's
# teal, or a blend of the two that only anti-aliasing produces.
_TEAL = np.array([13.0, 217.0, 242.0])


def _texts(client):
    return [node["text"] for node in client.ui_tree()["nodes"] if node.get("visible") and node.get("text")]


def _wait_for_ui(client, max_frames=900):
    for _ in range(max_frames):
        try:
            if any(_SCALE_RE.match(t) for t in _texts(client)):
                return
        except DevApiResultError as exc:
            if "has not rendered a frame yet" not in str(exc):
                raise
        client.wait_frames(2)
    raise AssertionError("aa_showcase never showed its controls")


def _scene_size(client):
    for text in _texts(client):
        m = _SCALE_RE.match(text)
        if m:
            return int(m.group(1)), int(m.group(2)), int(m.group(3))
    raise AssertionError("render scale label not found")


def _capture(client, out_dir, name):
    frame = client.capture_frame(scale=1)
    img = Image.open(io.BytesIO(base64.b64decode(frame["data"]))).convert("RGB")
    img.save(out_dir / f"{name}.png")
    return np.asarray(img, dtype=np.float32)


def _sphere_edge(img):
    """Counts teal and blended pixels on the sphere's top-right arc (fractions of the 16:9 window)."""
    h, w, _ = img.shape
    arc = img[int(h * 0.36) : int(h * 0.52), int(w * 0.575) : int(w * 0.67)]
    bg = img[int(h * 0.36), int(w * 0.66)]
    # Position of each pixel on the segment from the background to teal.
    d = _TEAL - bg
    t = ((arc - bg) @ d) / float(d @ d)
    # Only colors on the background-to-teal line count, so another shape entering the slice does not.
    on_line = np.linalg.norm((arc - bg) - t[..., None] * d, axis=-1) < 12.0
    teal = int(((t > 0.9) & on_line).sum())
    blended = int(((t > 0.1) & (t < 0.9) & on_line).sum())
    return teal, blended


def _pick(client, text, frames=8):
    """Clicks the mode button labelled text."""
    node = next(n for n in client.ui_tree()["nodes"] if n.get("visible") and n.get("text") == text)
    b = node["bounds"]
    client.ui_click({"x": b["x"] + b["w"] / 2, "y": b["y"] + b["h"] / 2})
    client.wait_frames(frames)


def run(client, out_dir):
    output = Path(out_dir)
    output.mkdir(parents=True, exist_ok=True)
    _wait_for_ui(client)
    msaa = [t for t in _texts(client) if t.startswith("MSAA ")]
    if not msaa:
        raise AssertionError("no MSAA button: the GPU reports no RGBA8+depth sample count")
    modes = [("off", "Off"), ("fxaa", "FXAA")] + [(t.replace(" ", "_").lower(), t) for t in msaa]

    report = {"modes": {}}
    edges = {}
    for name, widget in modes:
        _pick(client, widget)
        teal, blended = _sphere_edge(_capture(client, output, name))
        edges[name] = (teal, blended)
        report["modes"][name] = {"teal": teal, "blended": blended}
        if teal < 500:
            raise AssertionError(f"{name}: the sphere is missing (teal={teal})")
    off_teal, off_blend = edges["off"]
    for name, (teal, blended) in edges.items():
        if name == "off":
            continue
        # The sphere keeps its size; its silhouette gains blended pixels that Off draws as hard steps.
        if abs(teal - off_teal) > off_teal * 0.1:
            raise AssertionError(f"{name}: sphere area changed ({teal} vs Off {off_teal})")
        if blended < off_blend * 1.5 + 20:
            raise AssertionError(f"{name}: edges not smoothed (blended {blended} vs Off {off_blend})")

    if isinstance(client.transport, PlaywrightTransport):
        # The still scene makes each restored frame comparable with the same mode before the loss.
        _pick(client, msaa[-1])
        page = client.transport.page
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
        _wait_for_ui(client)
        client.wait_frames(30)
        report["restored"] = {}
        # The first frame is taken before any click: the restore keeps the chosen MSAA count.
        for name, widget in ((msaa[-1].replace(" ", "_").lower(), None), ("fxaa", "FXAA")):
            if widget is not None:
                _pick(client, widget, frames=30)
            teal, blended = _sphere_edge(_capture(client, output, f"restored_{name}"))
            if abs(teal - edges[name][0]) > 2 or abs(blended - edges[name][1]) > 2:
                raise AssertionError(f"{name} after restore: teal={teal} blended={blended}, before the loss {edges[name]}")
            report["restored"][name] = {"teal": teal, "blended": blended}

    # Half render scale: the scene target halves, the window still shows the whole sphere.
    _pick(client, "Off")
    full_pct, full_w, full_h = _scene_size(client)
    b = client.ui_element("aa_render_scale")["node"]["bounds"]
    client.ui_drag({"x": b["x"] + b["w"] * 0.5, "y": b["y"] + b["h"] / 2}, {"x": b["x"] - 40, "y": b["y"] + b["h"] / 2}, frames=6)
    client.wait_frames(8)
    pct, w, h = _scene_size(client)
    if pct != 50 or abs(w * 2 - full_w) > 1 or abs(h * 2 - full_h) > 1:
        raise AssertionError(f"render scale 50 %: got {pct} % {w}x{h} from {full_pct} % {full_w}x{full_h}")
    report["scale50"] = {"size": f"{w}x{h}"}
    off50 = None
    for name, widget in [("off", "Off"), ("fxaa", "FXAA"), (msaa[-1].replace(" ", "_").lower(), msaa[-1])]:
        _pick(client, widget)
        teal, blended = _sphere_edge(_capture(client, output, f"{name}_scale50"))
        report["scale50"][name] = {"teal": teal, "blended": blended}
        if abs(teal - off_teal) > off_teal * 0.1:
            raise AssertionError(f"{name} 50 %: sphere area changed ({teal} vs Off at 100 % {off_teal})")
        if off50 is None:
            # Only a smaller scene gains the upscale's blended edge pixels; the size label alone proves nothing.
            if blended < off_blend * 1.5 + 20:
                raise AssertionError(f"Off 50 %: no upscale blend (blended {blended} vs Off at 100 % {off_blend})")
            off50 = blended
        elif blended < off50 * 1.2:
            raise AssertionError(f"{name} 50 %: edges not smoothed beyond the upscale (blended {blended} vs Off 50 % {off50})")

    (output / "report.json").write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    sys.exit(launch.main(run))
