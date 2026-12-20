#!/usr/bin/env python3
"""DevAPI ui demo — the live-host UAT for the ui.* read + write surface.

Connects to a running examples/devapi_host over its devapi transport (native or web) and exercises the ui group end-to-end,
the layer only a live host proves: resolve a developer string id -> bbox center px -> inject the
SAME low-level pointer events as raw input -> advance the sim -> the widget reacts. The unit/build
gates cover registration + the in-process probe; this UAT covers the inject->settle->react loop and
the bad_params paths against a real host.

  1. ui.contexts lists the host-registered "hud" and "hud_scaled" contexts.
  2. ui.tree returns the ctx projection + nodes, and the known "hud_btn" node is present with bounds.
  3. ui.click("hud_btn") then stepping the sim toggles the widget: the host flips hud_btn's `enabled`
     on the synthetic click, observed via ui.element read-back (resolve -> inject -> settle -> react).
  4. read hud_btn's bounds from ui.tree and input.click their center — the click lands and the widget
     toggles: input.* takes the space ui.tree reads.
  5. the same on the SCALED "hud_scaled" ctx (non-identity viewport: 2x scale + letterbox margin): its
     bounds are device px through the ctx viewport.
  6. find the host's green box in a capture.region crop, check its pixel rect equals box_btn's ui.tree bounds,
     and input.click its center: capture, ui.tree and input.* speak one space.
  7. ui.click("does_not_exist") is caught as bad_params (unknown id -> no crash/assert).
  8. an over-cap-frames ui.drag is rejected as bad_params.

The writes are fire-and-forget: the down/up enqueue and apply only as the sim advances, so the UAT runs in
manual mode and step()s between the click and the read-back. The exit code IS the assertion.

Needs Pillow + numpy (tools/devapi/requirements-capture.txt) for step 6.

Usage: python -m tools.devapi.scenarios.ui_demo [--target native|web] (options: tools/devapi/launch.py)
Exit 0 pass, 1 failure, 2 usage / launch (tools/devapi/launch.py).
"""
import sys

import numpy as np

from .. import launch, pixel_health
from ..client import DevApiClient, DevApiResultError

# Steps until one click has landed: down@0 and up@1 apply on advancing frames, and the widget reads the
# input one frame later.
CLICK_STEPS = 3


def _find_node(tree, node_id):
    """Linear scan of a ui.tree `nodes` array for the node whose id_string matches; None if absent."""
    for n in tree.get("nodes", []):
        if n.get("id_string") == node_id:
            return n
    return None


def _btn_enabled(client: DevApiClient, btn_id="hud_btn", ctx=None):
    """Read a widget's current `enabled` via ui.element; asserts it is a bool."""
    v = client.ui_element(btn_id, ctx=ctx).get("node", {}).get("enabled")
    assert isinstance(v, bool), f"ui.element({btn_id}).enabled is {v!r}, expected a bool"
    return v


def _click_toggles(client: DevApiClient, do_click, before, btn_id="hud_btn", ctx=None) -> bool:
    """One do_click() + CLICK_STEPS steps; True if the widget's enabled flipped off `before`."""
    do_click()  # enqueue down+up (fire-and-forget)
    client.step(count=CLICK_STEPS)
    return _btn_enabled(client, btn_id, ctx) != before


def _click_bounds_center(client: DevApiClient, btn_id, ctx=None):
    """input.click the center of the node's ui.tree bounds; returns the point and whether the widget toggled."""
    node = _find_node(client.ui_tree(ctx=ctx), btn_id)
    assert node is not None, f"ui.tree did not contain {btn_id!r}"
    b = node["bounds"]
    cx = b["x"] + (b["w"] * 0.5)
    cy = b["y"] + (b["h"] * 0.5)
    before = _btn_enabled(client, btn_id, ctx)
    return cx, cy, _click_toggles(client, lambda: client.click(cx, cy), before, btn_id, ctx)


def run(client: DevApiClient, out_dir: str) -> None:
    """Drive the ui read + write workflows; raise AssertionError on any contract violation."""
    client.set_player_enabled(False)  # a real mouse over the window would hide the bot's clicks
    # Manual mode so the fire-and-forget inject's down/up apply on explicit, deterministic step()s.
    client.set_mode("manual")
    client.step(count=1)

    # 1. ui.contexts lists the host-registered contexts (order-independent).
    contexts = client.ui_contexts().get("contexts")
    assert set(contexts) == {"hud", "hud_scaled"}, f"ui.contexts is {contexts!r}, expected hud + hud_scaled"
    print("PASS[1/8] ui.contexts lists the registered 'hud' + 'hud_scaled' contexts.")

    # 2. ui.tree reports the ctx projection; hud_btn is present with bounds.
    tree = client.ui_tree()
    assert tree.get("projection") == "2d", f"ui.tree projection is {tree.get('projection')!r}, expected '2d'"
    btn = _find_node(tree, "hud_btn")
    assert btn is not None, "ui.tree did not contain the 'hud_btn' node"
    bounds = btn.get("bounds") or {}
    for k in ("x", "y", "w", "h"):
        assert k in bounds, f"hud_btn bounds missing {k!r} (got {bounds})"
    assert bounds["w"] > 0 and bounds["h"] > 0, f"hud_btn has degenerate bounds {bounds}"
    print(f"PASS[2/8] ui.tree reports projection 2d + hud_btn bounds {bounds}.")

    # 3. ui.click("hud_btn") -> step -> the host toggles hud_btn.enabled (resolve->inject->settle->react).
    before = _btn_enabled(client)
    toggled = _click_toggles(client, lambda: client.ui_click("hud_btn"), before)
    assert toggled, f"ui.click('hud_btn') did not toggle enabled off {before!r} after stepping (resolve->inject->react failed)"
    print("PASS[3/8] ui.click('hud_btn') resolved -> injected -> settled -> the widget toggled (read-back confirms).")

    # 4. read==write: input.click at the center of the bounds ui.tree reports.
    cx, cy, toggled = _click_bounds_center(client, "hud_btn")
    assert toggled, f"input.click({cx}, {cy}) (hud_btn bounds center) did not toggle hud_btn — input.* is not ui.tree's space"
    print(f"PASS[4/8] input.click({cx:.1f}, {cy:.1f}) at the hud_btn bounds center toggled it.")

    # 5. The scaled ctx reports device px through its viewport, so the same read==write holds there.
    cx, cy, toggled = _click_bounds_center(client, "scaled_btn", ctx="hud_scaled")
    assert toggled, f"input.click({cx}, {cy}) (scaled_btn bounds center) did not toggle scaled_btn — the scaled ctx's bounds are not device px"
    print(f"PASS[5/8] input.click({cx:.1f}, {cy:.1f}) at the scaled_btn bounds center toggled it (device px through the ctx viewport).")

    # 6. The host paints box_btn's rect green: find it in a capture.region crop of the lower half, check it is
    #    box_btn's bounds, and input.click its center. A y flip anywhere misses: the box lies in the bottom quarter.
    view = client.result("view")
    fb_w, fb_h = int(view["fb_width"]), int(view["fb_height"])
    rx, ry, rw, rh = 0, fb_h // 2, fb_w, fb_h - (fb_h // 2)
    px = np.asarray(pixel_health.check_payload(client.capture_region(rx, ry, rw, rh), rw, rh).convert("RGB")).astype(int)
    rows, cols = np.nonzero((px[:, :, 1] > 150) & (px[:, :, 0] < 100) & (px[:, :, 2] < 100))
    assert rows.size > 0, f"capture.region {rx},{ry} {rw}x{rh}: no green box pixel"
    found = {"x": rx + int(cols.min()), "y": ry + int(rows.min()), "w": int(cols.max() - cols.min()) + 1, "h": int(rows.max() - rows.min()) + 1}
    box = _find_node(client.ui_tree(), "box_btn")
    assert box is not None, "ui.tree did not contain the 'box_btn' node"
    assert found == {k: box["bounds"][k] for k in found}, f"green box in the capture {found} != box_btn bounds {box['bounds']}"
    cx = found["x"] + (found["w"] * 0.5)
    cy = found["y"] + (found["h"] * 0.5)
    before = _btn_enabled(client, "box_btn")
    toggled = _click_toggles(client, lambda: client.click(cx, cy), before, "box_btn")
    assert toggled, f"input.click({cx}, {cy}) (green box center in the capture) did not toggle box_btn"
    print(f"PASS[6/8] capture.region box {found} == box_btn bounds; input.click at its center ({cx:.1f}, {cy:.1f}) toggled box_btn.")

    # 7. unknown id -> bad_params, never a crash/assert.
    try:
        client.ui_click("does_not_exist")
        raise AssertionError("ui.click('does_not_exist') unexpectedly succeeded; expected bad_params")
    except DevApiResultError as exc:
        assert "bad_params" in str(exc), f"ui.click(unknown) raised {exc!r}, expected a bad_params error"
    print("PASS[7/8] ui.click(unknown id) -> bad_params (no crash/assert on bot input).")

    # 8. Over-cap frames on ui.drag -> bad_params, never a partial inject.
    try:
        client.ui_drag("hud_btn", "hud_btn_b", frames=1_000_000)
        raise AssertionError("ui.drag with over-cap frames unexpectedly succeeded; expected bad_params")
    except DevApiResultError as exc:
        assert "bad_params" in str(exc) and "frames" in str(exc), f"ui.drag(over-cap frames) raised {exc!r}, expected bad_params on frames"
    print("PASS[8/8] ui.drag(over-cap frames) -> bad_params (whole-or-nothing, never a partial inject).")

    # Restore a normal live state for the next session: back to RUN.
    client.set_mode("run")
    client.resume()

    print("PASS: ui.* end-to-end over the transport — contexts, tree, click->react, and the bad_params paths all machine-asserted.")


if __name__ == "__main__":
    sys.exit(launch.main(run))
