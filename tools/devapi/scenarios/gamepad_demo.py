#!/usr/bin/env python3
"""DevAPI gamepad smoke — repeatable gated multi-slot sequence for devapi_host & gamepad_showcase.

Drives the same published gamepad state as a game on native and web hosts built with
NT_INPUT_MAX_GAMEPADS >= 2 (4 recommended) and NT_DEVAPI_GROUP_INPUT=ON.

Sequence exercised (printing engine build, commands and advancing-frame numbers):
  1. Discovery: confirms input.gamepad, input.gamepad_button, input.gamepad_axis are registered.
  2. Gated multi-slot connect: MANUAL mode + set_player_enabled(false), connect virtual pads on
     slots 0 (0x045E:0x028E) and 1 (0x054C:0x0CE6).
  3. Analog & Y-up contract + frozen-tick readback: sets slot 0 LY=+0.75, RY=-0.25, LX=+0.5,
     RX=-0.5, LT=0.25, RT=1.0 (C frame sees LY=-0.75, RY=+0.25), holds west + taps south(hold=3);
     sets slot 1 opposite axes (LY=-0.5, RY=+0.5) + holds east. Verifies exact signed readback
     after an idle frozen poll.
  4. Timed hold: verifies south stays held inside the window and releases on the exact advance.
  5. Independent slot disconnect: disconnects slot 1 while holding east -> publishes disconnected +
     VID/PID + east release + zero axes once while slot 0 keeps its state.
  6. Gate reopen handback: set_player_enabled(true) while slot 0 holds west -> revokes the virtual
     pad immediately on the next input poll (so slot 0 is either disconnected with zero axes or
     restored to a surviving physical pad by the next advancing step).

Usage:
  python -m tools.devapi.scenarios.gamepad_demo [--target native|web] [--host-bin PATH | --web-dir DIR]
Exit 0 pass, 1 failure, 2 usage / launch (tools/devapi/launch.py).
"""
import math
import sys

from .. import launch
from ..client import DevApiClient


def _frozen_state(client: DevApiClient, **params) -> dict:
    # One round-trip first so the second read lands after a MANUAL-idle poll, proving frozen polls
    # keep the last sim-advancing poll's edges and axes in input.state.
    client.state()
    return client.state(**params)


def _assert_near(actual: float, expected: float, label: str) -> None:
    assert math.isclose(actual, expected, rel_tol=0.0, abs_tol=1e-4), f"{label}: got {actual!r}, expected {expected!r}"


def run(client: DevApiClient, out_dir: str) -> None:
    """Run the repeatable gated multi-slot gamepad smoke; raise AssertionError on mismatch."""
    del out_dir
    try:
        _run(client)
    finally:
        try:
            client.set_player_enabled(True)
            client.set_mode("run")
            client.resume()
            client.wait_frames(1)
        except Exception:  # noqa: BLE001
            pass


def _run(client: DevApiClient) -> None:
    info = client.result("engine.info")
    print(f"ENGINE: {info}")

    methods = {c.get("method") for c in client.result("endpoints").get("commands", [])}
    for required in ("input.gamepad", "input.gamepad_button", "input.gamepad_axis", "input.state"):
        assert required in methods, f"host missing required gamepad method {required!r} (build with -DNT_INPUT_MAX_GAMEPADS=4)"

    client.set_mode("manual")
    gate = client.set_player_enabled(False)
    assert gate.get("enabled") is False, f"expected player gate closed, got {gate!r}"

    # Connect two virtual pads (slot 0 Xbox VID/PID, slot 1 DualSense VID/PID).
    client.gamepad(0, True, vid=0x045E, pid=0x028E)
    client.gamepad(1, True, vid=0x054C, pid=0x0CE6)
    step = client.step(1)
    # If physical hardware occupied a slot before takeover, the first advance published its disconnect;
    # one additional advance brings the replacement virtual pad live.
    if not (client.state(gamepad=0)["gamepad"]["connected"] and client.state(gamepad=1)["gamepad"]["connected"]):
        step = client.step(1)
    assert client.state(gamepad=0)["gamepad"]["connected"] and client.state(gamepad=1)["gamepad"]["connected"], (
        "virtual pads on slots 0 and 1 did not connect"
    )
    print(f"FRAME {step['frame']}: connected virtual pads on slots 0 (0x045E:0x028E) and 1 (0x054C:0x0CE6)")

    # Drive asymmetric axes (LY=+0.75, RY=-0.25 -> C sees LY=-0.75, RY=+0.25) + buttons on both slots.
    client.gamepad_axis(0, "left_x", 0.5)
    client.gamepad_axis(0, "left_y", 0.75)
    client.gamepad_axis(0, "right_x", -0.5)
    client.gamepad_axis(0, "right_y", -0.25)
    client.gamepad_axis(0, "left_trigger", 0.25)
    client.gamepad_axis(0, "right_trigger", 1.0)
    client.gamepad_button(0, "south", hold=3)
    client.gamepad_button(0, "west", down=True)

    client.gamepad_axis(1, "left_y", -0.5)
    client.gamepad_axis(1, "right_y", 0.5)
    client.gamepad_button(1, "east", down=True)

    has_showcase_ui = "ui.tree" in methods and "gamepad" in client.ui_contexts().get("contexts", [])
    if has_showcase_ui:
        # Pin slot 0 explicitly so --port runs against a showcase pinned to another slot inspect slot 0.
        client.key("1", hold=0)

    f1 = client.step(1)
    st = _frozen_state(client, gamepad=0, gamepads=True)
    p0 = st["gamepad"]
    p1 = st["gamepads"][1]
    assert p0["connected"] is True and p0["vid"] == 0x045E and p0["pid"] == 0x028E, f"slot 0 mismatch: {p0!r}"
    assert set(p0["down"]) == {"south", "west"}, f"slot 0 down mismatch: {p0!r}"
    assert set(p0["pressed"]) == {"south", "west"}, f"slot 0 pressed mismatch (must survive frozen poll): {p0!r}"
    assert p0["released"] == [], f"slot 0 unexpected release: {p0!r}"
    _assert_near(p0["axes"]["left_x"], 0.5, "slot0.left_x")
    _assert_near(p0["axes"]["left_y"], 0.75, "slot0.left_y")
    _assert_near(p0["axes"]["right_x"], -0.5, "slot0.right_x")
    _assert_near(p0["axes"]["right_y"], -0.25, "slot0.right_y")
    _assert_near(p0["axes"]["left_trigger"], 0.25, "slot0.left_trigger")
    _assert_near(p0["axes"]["right_trigger"], 1.0, "slot0.right_trigger")

    assert p1["connected"] is True and p1["vid"] == 0x054C and p1["pid"] == 0x0CE6, f"slot 1 mismatch: {p1!r}"
    assert p1["down"] == ["east"] and p1["pressed"] == ["east"], f"slot 1 button mismatch: {p1!r}"
    _assert_near(p1["axes"]["left_y"], -0.5, "slot1.left_y")
    _assert_near(p1["axes"]["right_y"], 0.5, "slot1.right_y")
    if has_showcase_ui:
        texts = [n.get("text", "") for n in client.ui_tree("gamepad").get("nodes", [])]
        assert any("LY:-0.750" in t for t in texts), f"showcase C frame did not render LY:-0.750: {texts!r}"
        assert any("RY:+0.250" in t for t in texts), f"showcase C frame did not render RY:+0.250: {texts!r}"
        print(f"FRAME {f1['frame']}: PASS showcase C-side Y-down plots verified (LY:-0.750, RY:+0.250)")
    print(f"FRAME {f1['frame']}: PASS multi-slot axes (LY=+0.75, RY=-0.25 Y-up) + buttons + frozen-poll readback")

    # Mid-hold (1 advance later, hold remaining 3->2): south stays held, edges cleared.
    f2 = client.step(1)
    p0_mid = _frozen_state(client, gamepad=0)["gamepad"]
    assert set(p0_mid["down"]) == {"south", "west"}, f"mid-hold slot 0 down mismatch: {p0_mid!r}"
    assert p0_mid["pressed"] == [] and p0_mid["released"] == [], f"mid-hold edges should be clear: {p0_mid!r}"
    print(f"FRAME {f2['frame']}: PASS mid-hold (south+west still down, edges clear)")

    # Release deadline (2 more advances -> total 3 advances after down@0): south releases, west stays down.
    f3 = client.step(2)
    p0_rel = _frozen_state(client, gamepad=0)["gamepad"]
    assert p0_rel["down"] == ["west"], f"post-hold slot 0 down mismatch: {p0_rel!r}"
    assert p0_rel["released"] == ["south"], f"post-hold slot 0 released mismatch: {p0_rel!r}"
    print(f"FRAME {f3['frame']}: PASS hold=3 release (south released, west still held)")

    # Disconnect slot 1 while holding east: slot 1 publishes release+VID/PID+zero axes once; slot 0 unaffected.
    client.gamepad(1, False)
    f4 = client.step(1)
    st_disc = _frozen_state(client, gamepads=True)["gamepads"]
    assert st_disc[1]["connected"] is False and st_disc[1]["down"] == [] and st_disc[1]["released"] == ["east"], (
        f"slot 1 disconnect mismatch: {st_disc[1]!r}"
    )
    assert st_disc[1]["vid"] == 0x054C and st_disc[1]["pid"] == 0x0CE6, f"slot 1 disconnect VID/PID mismatch: {st_disc[1]!r}"
    for axis, val in st_disc[1]["axes"].items():
        _assert_near(val, 0.0, f"slot1.disconnect.{axis}")
    assert st_disc[0]["connected"] is True and st_disc[0]["down"] == ["west"], f"slot 0 disturbed by slot 1 disconnect: {st_disc[0]!r}"
    print(f"FRAME {f4['frame']}: PASS slot 1 disconnect while held (east released, axes zeroed, slot 0 intact)")

    # Reopen player gate while slot 0 holds west: virtual pad revokes immediately at the next input
    # poll (which may be a MANUAL-idle poll before step(1) arrives). With no hardware in slot 0 it
    # reads disconnected/zeroed; if a physical controller survived in slot 0 it restores there.
    reopen = client.set_player_enabled(True)
    assert reopen.get("enabled") is True, f"expected player gate open, got {reopen!r}"
    # Verify slot 0 is no longer bot-owned (even if a physical controller restores to slot 0).
    after_reopen = client.request("input.gamepad_button", {"slot": 0, "button": "south"})
    assert after_reopen.get("ok") is False and (after_reopen.get("error") or {}).get("code") == "bad_params", (
        f"slot 0 bot pad survived gate reopen: {after_reopen!r}"
    )
    f5 = client.step(1)
    p0_end = _frozen_state(client, gamepad=0)["gamepad"]
    if not p0_end["connected"]:
        assert p0_end["down"] == [], f"gate reopen left virtual button held: {p0_end!r}"
        for axis, val in p0_end["axes"].items():
            _assert_near(val, 0.0, f"slot0.reopen.{axis}")
    print(f"FRAME {f5['frame']}: PASS gate reopen handback (slot 0 connected={p0_end['connected']})")

    f6 = client.step(1)
    p0_clear = _frozen_state(client, gamepad=0)["gamepad"]
    if not p0_clear["connected"]:
        assert p0_clear["released"] == [], f"disconnect release edge did not clear: {p0_clear!r}"
    print(f"FRAME {f6['frame']}: PASS post-reopen settle")

    client.set_mode("run")
    client.resume()
    print("PASS: gamepad_demo multi-slot gated sequence verified.")


if __name__ == "__main__":
    sys.exit(launch.main(run))
