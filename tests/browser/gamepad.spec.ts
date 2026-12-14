import { test, expect, Page } from '@playwright/test';

type GamepadSlot = {
  connected: number;
  vid: number;
  pid: number;
  down: number;
  pressed: number;
  released: number;
  axes: number[];
};

type InputSnapshot = {
  keys: number[][];
  gamepads?: GamepadSlot[];
};

type StubButton = { pressed: boolean; value: number };
type StubPadInit = {
  index: number;
  id?: string;
  mapping?: string;
  connected?: boolean;
  buttons?: Record<number, { pressed?: boolean; value?: number }>;
  axes?: number[];
};

type StubGamepad = {
  index: number;
  id: string;
  mapping: string;
  connected: boolean;
  buttons: StubButton[];
  axes: number[];
  timestamp: number;
};

declare global {
  interface Window {
    __gpStub?: {
      pads: (StubGamepad | null)[];
      calls: number;
      initCalls: number;
      hasFocusCalls: number;
      throwError: boolean;
      hasFocus: boolean;
      visibility: DocumentVisibilityState;
      makePad(init: StubPadInit): StubGamepad;
      dispatch(type: 'gamepadconnected' | 'gamepaddisconnected', pad: StubGamepad): void;
      setFocus(focused: boolean): void;
      setVisibility(state: DocumentVisibilityState): void;
    };
    __nt?: {
      ready: boolean;
      gamepad_enabled?: boolean;
      gamepad_first_frame?: () => GamepadSlot[];
      player_enabled?: (on: boolean) => void;
      input_poll(): InputSnapshot;
    };
  }
}

const KEY = { A: 0, B: 1, W: 22 } as const;

const BTN = {
  SOUTH: 1 << 0,
  EAST: 1 << 1,
  WEST: 1 << 2,
  NORTH: 1 << 3,
  L_SHOULDER: 1 << 4,
  R_SHOULDER: 1 << 5,
  BACK: 1 << 6,
  START: 1 << 7,
  L_STICK: 1 << 8,
  R_STICK: 1 << 9,
  DPAD_UP: 1 << 10,
  DPAD_DOWN: 1 << 11,
  DPAD_LEFT: 1 << 12,
  DPAD_RIGHT: 1 << 13,
} as const;

async function installGamepadHarness(
  page: Page,
  initialPads: StubPadInit[] = [],
  opts?: { missingApi?: boolean; throwOnRead?: boolean; initialFocus?: boolean },
) {
  await page.addInitScript(
    ({ padsInit, options }) => {
      function makePad(init: StubPadInit): StubGamepad {
        const buttons: StubButton[] = [];
        for (let i = 0; i < 18; i++) {
          const b = init.buttons && init.buttons[i];
          const pressed = !!(b && b.pressed);
          const value = b && typeof b.value === 'number' ? b.value : pressed ? 1 : 0;
          buttons.push({ pressed, value });
        }
        const axes = init.axes ? init.axes.slice() : [0, 0, 0, 0];
        return {
          index: init.index,
          id: init.id ?? 'DualSense Wireless Controller (STANDARD GAMEPAD Vendor: 054c Product: 0ce6)',
          mapping: init.mapping ?? 'standard',
          connected: init.connected ?? true,
          buttons,
          axes,
          timestamp: 1,
        };
      }

      const stub = {
        pads: [] as (StubGamepad | null)[],
        calls: 0,
        initCalls: 0,
        hasFocusCalls: 0,
        throwError: !!options?.throwOnRead,
        hasFocus: options?.initialFocus ?? true,
        visibility: 'visible' as DocumentVisibilityState,
        makePad,
        dispatch(type: 'gamepadconnected' | 'gamepaddisconnected', pad: StubGamepad) {
          const ev = new Event(type);
          Object.defineProperty(ev, 'gamepad', { value: pad, configurable: true });
          window.dispatchEvent(ev);
        },
        setFocus(f: boolean) {
          stub.hasFocus = f;
          window.dispatchEvent(new FocusEvent(f ? 'focus' : 'blur'));
        },
        setVisibility(state: DocumentVisibilityState) {
          stub.visibility = state;
          document.dispatchEvent(new Event('visibilitychange'));
        },
      };

      for (const p of padsInit) {
        stub.pads[p.index] = makePad(p);
      }

      Object.defineProperty(document, 'hasFocus', {
        configurable: true,
        value() {
          stub.hasFocusCalls++;
          return stub.hasFocus;
        },
      });
      Object.defineProperty(document, 'visibilityState', {
        configurable: true,
        get() {
          return stub.visibility;
        },
      });
      Object.defineProperty(document, 'hidden', {
        configurable: true,
        get() {
          return stub.visibility !== 'visible';
        },
      });

      if (options?.missingApi) {
        Object.defineProperty(navigator, 'getGamepads', { configurable: true, value: undefined });
      } else {
        Object.defineProperty(navigator, 'getGamepads', {
          configurable: true,
          value() {
            stub.calls++;
            if (!window.__nt) stub.initCalls++;
            if (stub.throwError) {
              throw new DOMException('Access to the feature "gamepad" is disallowed by permissions policy.', 'SecurityError');
            }
            return stub.pads;
          },
        });
      }

      window.__gpStub = stub;
    },
    { padsInit: initialPads, options: opts },
  );
}

async function bootAndRequireGamepadBuild(page: Page, url = '/index.html') {
  const errors: string[] = [];
  page.on('pageerror', (err) => errors.push(err.message));
  await page.goto(url);
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  const slots = await page.evaluate(() => (window.__nt?.gamepad_enabled ? (window.__nt.gamepad_first_frame?.().length ?? 0) : 0));
  if (process.env.CI) {
    expect(slots).toBe(4);
  } else {
    test.skip(slots !== 4, 'gamepad spec requires a build configured with NT_INPUT_MAX_GAMEPADS=4');
  }
  return errors;
}

test('pre-exposed stationary pad survives window_init -> input_init on fresh focused body', async ({ page }) => {
  await installGamepadHarness(page, [
    {
      index: 2,
      id: 'DualSense Wireless Controller (STANDARD GAMEPAD Vendor: 054c Product: 0ce6)',
      mapping: 'standard',
      axes: [0, 0, 0, 0],
    },
  ]);
  const errors = await bootAndRequireGamepadBuild(page);

  const result = await page.evaluate(() => ({
    activeIsBody: document.activeElement === document.body,
    initCalls: window.__gpStub!.initCalls,
    bootCalls: window.__gpStub!.calls,
    firstFrame: window.__nt!.gamepad_first_frame!(),
  }));

  expect(result.activeIsBody).toBe(true);
  expect(result.initCalls).toBe(0);
  expect(result.bootCalls).toBeGreaterThanOrEqual(1);
  expect(result.firstFrame[0]).toMatchObject({
    connected: 1,
    vid: 0x054c,
    pid: 0x0ce6,
    down: 0,
    pressed: 0,
    released: 0,
    axes: [0, 0, 0, 0, 0, 0],
  });
  expect(errors).toEqual([]);
});

test('boot discovery, steady idle=0, late connect held-button press, edges, disconnect, same-slot reuse, and delayed events', async ({ page }) => {
  await installGamepadHarness(page, []);
  const errors = await bootAndRequireGamepadBuild(page);

  const res = await page.evaluate(() => {
    const stub = window.__gpStub!;
    const activeIsBody = document.activeElement === document.body;
    const initCalls = stub.initCalls;
    const bootCalls = stub.calls;

    // 10 steady focused idle polls must make zero getGamepads() calls and zero WASM->JS crossings (0 hasFocus calls).
    const beforeIdle = stub.calls;
    const beforeIdleFocus = stub.hasFocusCalls;
    for (let i = 0; i < 10; i++) {
      window.__nt!.input_poll();
    }
    const idleDelta = stub.calls - beforeIdle;
    const idleFocusDelta = stub.hasFocusCalls - beforeIdleFocus;

    // Nonstandard pad must be ignored and must not wake polling (capture count BEFORE event).
    const beforeNonStd = stub.calls;
    const nonStd = stub.makePad({ index: 0, id: 'Raw Joystick', mapping: '' });
    stub.pads[0] = nonStd;
    stub.dispatch('gamepadconnected', nonStd);
    const nonStdSnap = window.__nt!.input_poll().gamepads!;
    const nonStdDelta = stub.calls - beforeNonStd;

    // Late connect at sparse index 3 with SOUTH held on fresh focused body (no mouse click / canvas.focus).
    const beforeConnect = stub.calls;
    const pad = stub.makePad({ index: 3, buttons: { 0: { pressed: true, value: 1 } } });
    stub.pads[3] = pad;
    stub.dispatch('gamepadconnected', pad);
    const firstSnap = window.__nt!.input_poll().gamepads!;
    const connectCalls = stub.calls - beforeConnect;

    // Delayed duplicate gamepadconnected for the SAME tracked (index, id) must NOT cause a spurious disconnect or slot jump.
    stub.dispatch('gamepadconnected', pad);
    const afterDupConnect = window.__nt!.input_poll().gamepads!;

    // Steady hold across 2 polls: 1 call each, no repeat pressed edge.
    const beforeHold = stub.calls;
    const hold1 = window.__nt!.input_poll().gamepads!;
    const hold2 = window.__nt!.input_poll().gamepads!;
    const holdCalls = stub.calls - beforeHold;

    // Release SOUTH -> observed release edge.
    pad.buttons[0].pressed = false;
    const releaseSnap = window.__nt!.input_poll().gamepads!;

    // Hold SOUTH again, then disconnect -> disconnected frame keeps vid/pid, releases SOUTH, zeros axes.
    pad.buttons[0].pressed = true;
    pad.axes = [0.5, -0.5, 0.25, -0.25];
    window.__nt!.input_poll();
    const beforeDisconnect = stub.calls;
    stub.pads[3] = null;
    pad.connected = false;
    stub.dispatch('gamepaddisconnected', pad);
    const disconnectSnap = window.__nt!.input_poll().gamepads!;
    const disconnectCalls = stub.calls - beforeDisconnect;

    // After the last eligible disconnect, steady focused idle returns to zero calls and zero JS crossings (even while nonstandard pad remains).
    const beforePostDisconnectIdle = stub.calls;
    const beforePostDisconnectFocus = stub.hasFocusCalls;
    for (let i = 0; i < 10; i++) {
      window.__nt!.input_poll();
    }
    const postDisconnectIdleCalls = stub.calls - beforePostDisconnectIdle;
    const postDisconnectFocusCalls = stub.hasFocusCalls - beforePostDisconnectFocus;

    // Reconnect at sparse index 3 -> reuses slot 0.
    const pad2 = stub.makePad({ index: 3, id: '54c-ce6-DualSense', buttons: { 1: { pressed: true, value: 1 } } });
    stub.pads[3] = pad2;
    stub.dispatch('gamepadconnected', pad2);
    const reuseSnap = window.__nt!.input_poll().gamepads!;

    // Delayed stale gamepaddisconnected from old pad (different id at same index 3) must NOT disconnect pad2.
    stub.dispatch('gamepaddisconnected', pad);
    const afterStaleDisconnect = window.__nt!.input_poll().gamepads!;

    // Same-frame disconnect + reconnect at the SAME index and SAME id between two polls.
    stub.pads[3] = null;
    pad2.connected = false;
    stub.dispatch('gamepaddisconnected', pad2);
    const pad3 = stub.makePad({ index: 3, id: '54c-ce6-DualSense', buttons: { 2: { pressed: true, value: 1 } } });
    stub.pads[3] = pad3;
    stub.dispatch('gamepadconnected', pad3);
    const sameFrameSnap = window.__nt!.input_poll().gamepads!;

    // Hot-swap at the same index with a DIFFERENT id via reconcile (no disconnect/connect event).
    const pad4 = stub.makePad({ index: 3, id: '045e-028e-SwapReconcile', buttons: { 3: { pressed: true, value: 1 } } });
    stub.pads[3] = pad4;
    const hotSwapReconcileSnap = window.__nt!.input_poll().gamepads!;

    // Hot-swap at the same index with a DIFFERENT id via gamepadconnected event.
    const pad5 = stub.makePad({ index: 3, id: '046d-c216-SwapEvent', buttons: { 0: { pressed: true, value: 1 } } });
    stub.pads[3] = pad5;
    stub.dispatch('gamepadconnected', pad5);
    const hotSwapEventSnap = window.__nt!.input_poll().gamepads!;

    return {
      activeIsBody,
      initCalls,
      bootCalls,
      idleDelta,
      idleFocusDelta,
      nonStdConnected: nonStdSnap[0].connected,
      nonStdDelta,
      connectCalls,
      firstSlot0: firstSnap[0],
      afterDupConnect0: afterDupConnect[0],
      afterDupConnect1: afterDupConnect[1],
      holdCalls,
      hold1Slot0: hold1[0],
      hold2Slot0: hold2[0],
      releaseSlot0: releaseSnap[0],
      disconnectCalls,
      disconnectSlot0: disconnectSnap[0],
      postDisconnectIdleCalls,
      postDisconnectFocusCalls,
      reuseSlot0: reuseSnap[0],
      afterStaleDisconnect0: afterStaleDisconnect[0],
      sameFrameSlot0: sameFrameSnap[0],
      sameFrameSlot1: sameFrameSnap[1],
      hotSwapReconcileSlot0: hotSwapReconcileSnap[0],
      hotSwapReconcileSlot1: hotSwapReconcileSnap[1],
      hotSwapEventSlot0: hotSwapEventSnap[0],
      hotSwapEventSlot1: hotSwapEventSnap[1],
    };
  });

  expect(res.activeIsBody).toBe(true);
  expect(res.initCalls).toBe(0);
  expect(res.bootCalls).toBe(1);
  expect(res.idleDelta).toBe(0);
  expect(res.idleFocusDelta).toBe(0);
  expect(res.nonStdConnected).toBe(0);
  expect(res.nonStdDelta).toBe(0);
  expect(res.connectCalls).toBe(1);
  expect(res.firstSlot0).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: BTN.SOUTH, released: 0 });
  expect(res.afterDupConnect0).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(res.afterDupConnect1.connected).toBe(0);
  expect(res.holdCalls).toBe(2);
  expect(res.hold1Slot0).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(res.hold2Slot0).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(res.releaseSlot0).toMatchObject({ connected: 1, down: 0, pressed: 0, released: BTN.SOUTH });
  expect(res.disconnectCalls).toBe(0);
  expect(res.disconnectSlot0).toMatchObject({
    connected: 0,
    vid: 0x054c,
    pid: 0x0ce6,
    down: 0,
    pressed: 0,
    released: BTN.SOUTH,
    axes: [0, 0, 0, 0, 0, 0],
  });
  expect(res.postDisconnectIdleCalls).toBe(0);
  expect(res.postDisconnectFocusCalls).toBe(0);
  expect(res.reuseSlot0).toMatchObject({ connected: 1, vid: 0x054c, pid: 0x0ce6, down: BTN.EAST, pressed: BTN.EAST, released: 0 });
  expect(res.afterStaleDisconnect0).toMatchObject({ connected: 1, down: BTN.EAST, pressed: 0, released: 0 });
  expect(res.sameFrameSlot0).toMatchObject({ connected: 0, down: 0, released: BTN.EAST });
  expect(res.sameFrameSlot1).toMatchObject({ connected: 1, down: BTN.WEST, pressed: BTN.WEST });
  expect(res.hotSwapReconcileSlot1).toMatchObject({ connected: 0, vid: 0x054c, pid: 0x0ce6, released: BTN.WEST });
  expect(res.hotSwapReconcileSlot0).toMatchObject({ connected: 1, vid: 0x045e, pid: 0x028e, down: BTN.NORTH, pressed: BTN.NORTH });
  expect(res.hotSwapEventSlot0).toMatchObject({ connected: 0, vid: 0x045e, pid: 0x028e, released: BTN.NORTH });
  expect(res.hotSwapEventSlot1).toMatchObject({ connected: 1, vid: 0x046d, pid: 0xc216, down: BTN.SOUTH, pressed: BTN.SOUTH });
  expect(errors).toEqual([]);
});

test('all 14 buttons, guide ignore, asymmetric sticks, analog triggers, boundary clamping, and VID/PID formats', async ({ page }) => {
  await installGamepadHarness(page, []);
  const errors = await bootAndRequireGamepadBuild(page);

  const res = await page.evaluate(() => {
    const stub = window.__gpStub!;
    let cur = stub.makePad({ index: 0, id: 'Logitech Dual Action (Vendor: 046d Product: c216)' });
    stub.pads[0] = cur;
    stub.dispatch('gamepadconnected', cur);
    const initial = window.__nt!.input_poll().gamepads![0];

    // Map each W3C standard button 0..5, 8..15 one by one and verify bits 0..13; 6/7/16/17 must not set digital bits.
    const w3cDigital = [0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 14, 15];
    const bitResults: number[] = [];
    for (const w3cIdx of w3cDigital) {
      for (const b of cur.buttons) b.pressed = false;
      cur.buttons[w3cIdx].pressed = true;
      bitResults.push(window.__nt!.input_poll().gamepads![0].down);
    }
    for (const b of cur.buttons) b.pressed = false;
    cur.buttons[6].pressed = true;
    cur.buttons[6].value = 0.25;
    cur.buttons[7].pressed = true;
    cur.buttons[7].value = 0.85;
    cur.buttons[16].pressed = true; // guide
    cur.buttons[17].pressed = true; // extra
    cur.axes = [-0.75, 0.03, 1.0, -0.25];
    const analogSnap = window.__nt!.input_poll().gamepads![0];

    // Out-of-range driver overshoot, -0, NaN, ±Infinity, and short arrays must clamp cleanly without tripping NT_ASSERT.
    cur.axes = [-1.00003, 1.5, Number.NaN, Number.NEGATIVE_INFINITY];
    cur.buttons[6].value = -0.0;
    cur.buttons[7].value = 1.25;
    const clampedSnap = window.__nt!.input_poll().gamepads![0];

    cur.axes = [Number.POSITIVE_INFINITY, -0.0];
    cur.buttons[6].value = Number.NaN;
    cur.buttons[7].value = Number.POSITIVE_INFINITY;
    const nonFiniteSnap = window.__nt!.input_poll().gamepads![0];

    // VID/PID parsing variants across reconnects (Chrome lower/upper, Firefox unpadded/padded, XInput, Safari, fake mid-string, zero VID/PID).
    const idCases = [
      'DualSense Wireless Controller (STANDARD GAMEPAD Vendor: 054c Product: 0ce6)',
      'DualSense Wireless Controller (STANDARD GAMEPAD Vendor: 054C Product: 0CE6)',
      '54c-ce6-DualSense Wireless Controller',
      '045e-028e-Xbox 360 Controller',
      'Xbox 360 Controller (XInput STANDARD GAMEPAD)',
      'Wireless Controller',
      'Foo (Vendor: 054c Product: 0ce6) trailing',
      '0000-0ce6-ZeroVid',
      '054c-0000-ZeroPid',
    ];
    const parsedIds: [number, number][] = [];
    for (const id of idCases) {
      stub.pads[0] = null;
      cur.connected = false;
      stub.dispatch('gamepaddisconnected', cur);
      window.__nt!.input_poll(); // publish disconnect & free slot 0
      const p = stub.makePad({ index: 0, id });
      stub.pads[0] = p;
      stub.dispatch('gamepadconnected', p);
      cur = p;
      const s = window.__nt!.input_poll().gamepads![0];
      parsedIds.push([s.vid, s.pid]);
    }

    return { initial, bitResults, analogSnap, clampedSnap, nonFiniteSnap, parsedIds };
  });

  expect(res.initial).toMatchObject({ connected: 1, vid: 0x046d, pid: 0xc216 });
  for (let b = 0; b < 14; b++) {
    expect(res.bitResults[b]).toBe(1 << b);
  }
  expect(res.analogSnap.down).toBe(0);
  expect(res.analogSnap.axes[0]).toBeCloseTo(-0.75, 5);
  expect(res.analogSnap.axes[1]).toBeCloseTo(0.03, 5);
  expect(res.analogSnap.axes[2]).toBeCloseTo(1.0, 5);
  expect(res.analogSnap.axes[3]).toBeCloseTo(-0.25, 5);
  expect(res.analogSnap.axes[4]).toBeCloseTo(0.25, 5);
  expect(res.analogSnap.axes[5]).toBeCloseTo(0.85, 5);
  expect(res.clampedSnap.axes).toEqual([-1, 1, 0, 0, 0, 1]);
  expect(Object.is(res.clampedSnap.axes[4], -0)).toBe(false);
  expect(res.nonFiniteSnap.axes).toEqual([0, 0, 0, 0, 0, 0]);
  expect(Object.is(res.nonFiniteSnap.axes[1], -0)).toBe(false);
  expect(res.parsedIds).toEqual([
    [0x054c, 0x0ce6],
    [0x054c, 0x0ce6],
    [0x054c, 0x0ce6],
    [0x045e, 0x028e],
    [0, 0],
    [0, 0],
    [0, 0],
    [0, 0],
    [0, 0],
  ]);
  expect(errors).toEqual([]);
});

test('5th overflow pad enters freed slot after disconnect publishes, without new connect event', async ({ page }) => {
  await installGamepadHarness(page, []);
  const errors = await bootAndRequireGamepadBuild(page);

  const res = await page.evaluate(() => {
    const stub = window.__gpStub!;
    const indices = [1, 3, 7, 10, 14];
    const pads = indices.map((idx, i) =>
      stub.makePad({
        index: idx,
        id: `045e-000${i + 1}-Pad${i}`,
        buttons: { [i]: { pressed: true, value: 1 } },
      }),
    );
    for (const p of pads) {
      stub.pads[p.index] = p;
      stub.dispatch('gamepadconnected', p);
    }
    const full = window.__nt!.input_poll().gamepads!;

    // Remove middle pad (index 7, slot 2): disconnect publishes on this poll; 5th pad waits one poll.
    stub.pads[7] = null;
    pads[2].connected = false;
    stub.dispatch('gamepaddisconnected', pads[2]);
    const disconnectFrame = window.__nt!.input_poll().gamepads!;

    // Next poll admits the already-connected 5th pad (index 14, pid 5) into slot 2 with no new event.
    const admittedFrame = window.__nt!.input_poll().gamepads!;
    return { full, disconnectFrame, admittedFrame };
  });

  expect(res.full.map((g) => g.pid)).toEqual([1, 2, 3, 4]);
  expect(res.disconnectFrame[2]).toMatchObject({ connected: 0, pid: 3, down: 0, released: BTN.WEST });
  expect(res.admittedFrame[2]).toMatchObject({ connected: 1, pid: 5, down: BTN.L_SHOULDER, pressed: BTN.L_SHOULDER, released: 0 });
  expect(res.admittedFrame[0]).toMatchObject({ connected: 1, pid: 1, pressed: 0, released: 0 });
  expect(res.admittedFrame[1]).toMatchObject({ connected: 1, pid: 2, pressed: 0, released: 0 });
  expect(res.admittedFrame[3]).toMatchObject({ connected: 1, pid: 4, pressed: 0, released: 0 });
  expect(errors).toEqual([]);
});

test('page focus (body <-> canvas, editable fields, button, hidden tab, window blur, same-frame blur+refocus) and missed background plug/unplug', async ({ page }) => {
  await installGamepadHarness(page, []);
  const errors = await bootAndRequireGamepadBuild(page);

  const res = await page.evaluate((keyW) => {
    const stub = window.__gpStub!;
    const canvas = document.querySelector('canvas')!;
    const inputA = document.createElement('input');
    const inputB = document.createElement('input');
    const btnEl = document.createElement('button');
    document.body.appendChild(inputA);
    document.body.appendChild(inputB);
    document.body.appendChild(btnEl);

    // Connect pad 0 with SOUTH + EAST held on body.
    const pad0 = stub.makePad({
      index: 0,
      id: '054c-0ce6-Pad0',
      buttons: { 0: { pressed: true }, 1: { pressed: true } },
      axes: [0.5, -0.25, 0, 0],
    });
    stub.pads[0] = pad0;
    stub.dispatch('gamepadconnected', pad0);
    const onBody = window.__nt!.input_poll().gamepads![0];

    // Move body -> canvas: ownership preserved (no release, no pressed, 1 active poll).
    const beforeCanvas = stub.calls;
    canvas.focus();
    const onCanvas = window.__nt!.input_poll().gamepads![0];
    const canvasCalls = stub.calls - beforeCanvas;

    // Move canvas -> body (canvas.blur()): ownership preserved for gamepad, while keys still blur cleanly.
    canvas.dispatchEvent(new KeyboardEvent('keydown', { code: 'KeyW', key: 'w', bubbles: true }));
    window.__nt!.input_poll();
    canvas.blur();
    const activeAfterCanvasBlur = document.activeElement === document.body;
    const afterCanvasBlurFull = window.__nt!.input_poll();
    const onBodyAgain = afterCanvasBlurFull.gamepads![0];
    const keyWAfterCanvasBlur = afterCanvasBlurFull.keys[keyW];

    // Focus editable field <input A> (even when a host listener calls stopPropagation on focusin/focusout):
    // capture-phase listeners still release held pad buttons once, zero axes, and stop polling.
    inputA.addEventListener('focusin', (e) => e.stopPropagation());
    inputA.addEventListener('focusout', (e) => e.stopPropagation());
    inputB.addEventListener('focusout', (e) => e.stopPropagation());
    const beforeInputA = stub.calls;
    inputA.focus();
    const inInputA = window.__nt!.input_poll().gamepads![0];
    for (let i = 0; i < 4; i++) window.__nt!.input_poll();
    const inputACalls = stub.calls - beforeInputA;

    // Delivered gamepadconnected while unfocused (in <input A>) registers neutrally with 0 getGamepads() calls
    // so returning focus baselines held SOUTH (down=SOUTH, pressed=0) instead of emitting a false press.
    const beforeUnfocusedConn = stub.calls;
    const padUnfocused = stub.makePad({
      index: 2,
      id: '046d-c216-UnfocusedConn',
      buttons: { 0: { pressed: true } },
    });
    stub.pads[2] = padUnfocused;
    stub.dispatch('gamepadconnected', padUnfocused);
    const unfocusedConnSnap = window.__nt!.input_poll().gamepads![1];
    const unfocusedConnCalls = stub.calls - beforeUnfocusedConn;

    // Synthetic focusout toward inputB and real focus move inputA -> inputB keep pad suppressed with 0 polls.
    const beforeInputB = stub.calls;
    inputA.dispatchEvent(new FocusEvent('focusout', { bubbles: true, relatedTarget: inputB }));
    const focusoutSnap = window.__nt!.input_poll().gamepads![0];
    inputB.focus();
    const inInputB = window.__nt!.input_poll().gamepads![0];
    const inputBCalls = stub.calls - beforeInputB;

    // Release EAST on pad0 while in <input B>, keep SOUTH held, then return to body via inputB.blur().
    pad0.buttons[1].pressed = false;
    const beforeReturn = stub.calls;
    inputB.blur();
    const afterReturnAll = window.__nt!.input_poll().gamepads!;
    const afterReturn = afterReturnAll[0];
    const afterReturnUnfocusedPad = afterReturnAll[1];
    const returnCalls = stub.calls - beforeReturn;

    // Disconnect padUnfocused before continuing single-pad focus checks.
    stub.pads[2] = null;
    padUnfocused.connected = false;
    stub.dispatch('gamepaddisconnected', padUnfocused);
    window.__nt!.input_poll();

    // Interactive <button> suppresses physical pad input too; blur + refocus in ONE frame publishes released + baseline down.
    btnEl.focus();
    btnEl.blur();
    const sameFrameBlurRefocus = window.__nt!.input_poll().gamepads![0];

    // Window blur while pad0 is connected and holding SOUTH -> releases, zeros axes, 0 calls;
    // silent focus recovery WITHOUT a focus event still baselines on poll.
    const beforeWinBlur = stub.calls;
    stub.setFocus(false);
    const winBlurSnap = window.__nt!.input_poll().gamepads![0];
    window.__nt!.input_poll();
    const winBlurCalls = stub.calls - beforeWinBlur;

    const beforeWinFocus = stub.calls;
    stub.hasFocus = true; // no focus event dispatched: tests !focused poll-flag recovery path
    const winFocusSnap = window.__nt!.input_poll().gamepads![0];
    const winFocusCalls = stub.calls - beforeWinFocus;

    // Hidden tab: suppresses input, 0 polls while hidden; missed background unplug of pad0 + plug of pad1.
    const beforeHidden = stub.calls;
    stub.setVisibility('hidden');
    const hiddenSnap = window.__nt!.input_poll().gamepads![0];
    window.__nt!.input_poll();
    const hiddenCalls = stub.calls - beforeHidden;

    // Mutate stub WITHOUT firing gamepadconnected/gamepaddisconnected (missed background events).
    stub.pads[0] = null;
    const pad1 = stub.makePad({
      index: 4,
      id: '045e-028e-MissedPlug',
      buttons: { 3: { pressed: true } },
    });
    stub.pads[4] = pad1;

    // Return to visible tab: 1 coalesced discovery reconciles unplug + new plug!
    const beforeVisReturn = stub.calls;
    stub.setVisibility('visible');
    const visReturn = window.__nt!.input_poll().gamepads!;
    const visReturnCalls = stub.calls - beforeVisReturn;

    // Empty-set restoration: disconnect pad1, blur window, plug pad2 without event, refocus -> 1 discovery finds it.
    stub.pads[4] = null;
    pad1.connected = false;
    stub.dispatch('gamepaddisconnected', pad1);
    window.__nt!.input_poll();
    stub.setFocus(false);
    window.__nt!.input_poll();
    const pad2 = stub.makePad({ index: 1, id: '054c-0ce6-EmptyReturn', buttons: { 0: { pressed: true } } });
    stub.pads[1] = pad2;
    const beforeEmptyRestore = stub.calls;
    stub.setFocus(true);
    const emptyRestore = window.__nt!.input_poll().gamepads!;
    const emptyRestoreCalls = stub.calls - beforeEmptyRestore;

    return {
      onBody,
      onCanvas,
      canvasCalls,
      activeAfterCanvasBlur,
      onBodyAgain,
      keyWAfterCanvasBlur,
      inInputA,
      inputACalls,
      unfocusedConnSnap,
      unfocusedConnCalls,
      focusoutSnap,
      inInputB,
      inputBCalls,
      afterReturn,
      afterReturnUnfocusedPad,
      returnCalls,
      sameFrameBlurRefocus,
      winBlurSnap,
      winBlurCalls,
      winFocusSnap,
      winFocusCalls,
      hiddenSnap,
      hiddenCalls,
      visReturn,
      visReturnCalls,
      emptyRestore,
      emptyRestoreCalls,
    };
  }, KEY.W);

  expect(res.onBody).toMatchObject({ connected: 1, down: BTN.SOUTH | BTN.EAST, pressed: BTN.SOUTH | BTN.EAST, released: 0 });
  expect(res.onCanvas).toMatchObject({ connected: 1, down: BTN.SOUTH | BTN.EAST, pressed: 0, released: 0 });
  expect(res.canvasCalls).toBe(1);
  expect(res.activeAfterCanvasBlur).toBe(true);
  expect(res.onBodyAgain).toMatchObject({ connected: 1, down: BTN.SOUTH | BTN.EAST, pressed: 0, released: 0 });
  expect(res.keyWAfterCanvasBlur).toEqual([0, 0, 1]);
  expect(res.inInputA).toMatchObject({ connected: 1, down: 0, pressed: 0, released: BTN.SOUTH | BTN.EAST, axes: [0, 0, 0, 0, 0, 0] });
  expect(res.inputACalls).toBe(0);
  expect(res.unfocusedConnCalls).toBe(0);
  expect(res.unfocusedConnSnap).toMatchObject({ connected: 1, vid: 0x046d, pid: 0xc216, down: 0, pressed: 0, released: 0 });
  expect(res.focusoutSnap).toMatchObject({ connected: 1, down: 0, pressed: 0, released: 0 });
  expect(res.inInputB).toMatchObject({ connected: 1, down: 0, pressed: 0, released: 0 });
  expect(res.inputBCalls).toBe(0);
  expect(res.afterReturn).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(res.afterReturn.axes[0]).toBeCloseTo(0.5, 5);
  expect(res.afterReturnUnfocusedPad).toMatchObject({ connected: 1, vid: 0x046d, pid: 0xc216, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(res.returnCalls).toBe(1);
  expect(res.sameFrameBlurRefocus).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: BTN.SOUTH });
  expect(res.winBlurSnap).toMatchObject({ connected: 1, down: 0, pressed: 0, released: BTN.SOUTH, axes: [0, 0, 0, 0, 0, 0] });
  expect(res.winBlurCalls).toBe(0);
  expect(res.winFocusSnap).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(res.winFocusSnap.axes[0]).toBeCloseTo(0.5, 5);
  expect(res.winFocusCalls).toBe(1);
  expect(res.hiddenSnap).toMatchObject({ connected: 1, down: 0, released: BTN.SOUTH, axes: [0, 0, 0, 0, 0, 0] });
  expect(res.hiddenCalls).toBe(0);
  expect(res.visReturnCalls).toBe(1);
  expect(res.visReturn[0]).toMatchObject({ connected: 0, vid: 0x054c, pid: 0x0ce6 });
  expect(res.visReturn[1]).toMatchObject({ connected: 1, vid: 0x045e, pid: 0x028e, down: BTN.NORTH, pressed: BTN.NORTH });
  expect(res.emptyRestoreCalls).toBe(1);
  expect(res.emptyRestore[0]).toMatchObject({ connected: 1, vid: 0x054c, pid: 0x0ce6, down: BTN.SOUTH, pressed: BTN.SOUTH });
  expect(errors).toEqual([]);
});

test('unfocused boot + delivered gamepadconnected baselines on focus return without false press', async ({ page }) => {
  await installGamepadHarness(page, [], { initialFocus: false });
  const errors = await bootAndRequireGamepadBuild(page);

  const res = await page.evaluate(() => {
    const stub = window.__gpStub!;
    const bootCalls = stub.calls;
    const pad = stub.makePad({ index: 0, id: '054c-0ce6-UnfocusedBoot', buttons: { 0: { pressed: true } } });
    stub.pads[0] = pad;
    stub.dispatch('gamepadconnected', pad);
    const whileUnfocused = window.__nt!.input_poll().gamepads![0];
    const unfocusedCalls = stub.calls;

    stub.setFocus(true);
    const afterFocus = window.__nt!.input_poll().gamepads![0];
    return { bootCalls, unfocusedCalls, whileUnfocused, afterFocus };
  });

  expect(res.bootCalls).toBe(0);
  expect(res.unfocusedCalls).toBe(0);
  expect(res.whileUnfocused).toMatchObject({ connected: 1, vid: 0x054c, pid: 0x0ce6, down: 0, pressed: 0, released: 0 });
  expect(res.afterFocus).toMatchObject({ connected: 1, vid: 0x054c, pid: 0x0ce6, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(errors).toEqual([]);
});

test('bot gate freezes published pad state while focused and blurred, tracks unplug, and baselines on reopen', async ({ page }) => {
  await installGamepadHarness(page, []);
  const errors = await bootAndRequireGamepadBuild(page);

  const res = await page.evaluate(() => {
    const stub = window.__gpStub!;
    const p0 = stub.makePad({ index: 0, buttons: { 0: { pressed: true }, 1: { pressed: true } }, axes: [0.4, -0.6, 0, 0] });
    const p1 = stub.makePad({ index: 1, buttons: { 2: { pressed: true } } });
    stub.pads[0] = p0;
    stub.pads[1] = p1;
    stub.dispatch('gamepadconnected', p0);
    stub.dispatch('gamepadconnected', p1);
    window.__nt!.input_poll();

    // Close player gate while STILL FOCUSED: nt_input_gamepad_feed runs with mutated p0 but keeps published state frozen; p1 unplug still publishes.
    window.__nt!.player_enabled!(false);
    p0.buttons[0].pressed = false; // released while gated
    p0.buttons[3].pressed = true; // pressed while gated
    p0.axes = [0, 0, 0, 0];
    stub.pads[1] = null;
    p1.connected = false;
    stub.dispatch('gamepaddisconnected', p1);
    const gatedFocusedSnap = window.__nt!.input_poll().gamepads!;

    // Window blur while gated must release nothing.
    stub.setFocus(false);
    const gatedBlurSnap = window.__nt!.input_poll().gamepads!;

    // Reopen focus + player gate: pad 0 baselines (SOUTH released, NORTH down WITHOUT pressed, axes zeroed).
    stub.setFocus(true);
    window.__nt!.player_enabled!(true);
    const reopenSnap = window.__nt!.input_poll().gamepads!;

    return { gatedFocusedSnap, gatedBlurSnap, reopenSnap };
  });

  expect(res.gatedFocusedSnap[0]).toMatchObject({ connected: 1, down: BTN.SOUTH | BTN.EAST, pressed: 0, released: 0 });
  expect(res.gatedFocusedSnap[0].axes[0]).toBeCloseTo(0.4, 5);
  expect(res.gatedFocusedSnap[1]).toMatchObject({ connected: 0, down: 0, released: BTN.WEST });
  expect(res.gatedBlurSnap[0]).toMatchObject({ connected: 1, down: BTN.SOUTH | BTN.EAST, pressed: 0, released: 0 });
  expect(res.gatedBlurSnap[0].axes[0]).toBeCloseTo(0.4, 5);
  expect(res.reopenSnap[0]).toMatchObject({ connected: 1, down: BTN.EAST | BTN.NORTH, pressed: 0, released: BTN.SOUTH, axes: [0, 0, 0, 0, 0, 0] });
  expect(errors).toEqual([]);
});

test('missing navigator.getGamepads keeps keyboard and game working with zero errors', async ({ page }) => {
  await installGamepadHarness(page, [], { missingApi: true });
  const errors = await bootAndRequireGamepadBuild(page);

  const keyPressed = await page.evaluate((keyA) => {
    const stub = window.__gpStub!;
    const fakePad = stub.makePad({ index: 0 });
    stub.dispatch('gamepadconnected', fakePad);
    stub.setFocus(false);
    stub.setFocus(true);
    const canvas = document.querySelector('canvas')!;
    canvas.focus();
    canvas.dispatchEvent(new KeyboardEvent('keydown', { code: 'KeyA', key: 'a', bubbles: true }));
    return window.__nt!.input_poll().keys[keyA][1];
  }, KEY.A);

  expect(keyPressed).toBe(1);
  expect(errors).toEqual([]);
});

test('denied Permissions Policy (real HTTP header and mid-session throwing stub) latches denial and keeps game working', async ({ page }) => {
  const errors: string[] = [];
  page.on('pageerror', (err) => errors.push(err.message));

  await page.addInitScript(() => {
    const orig = navigator.getGamepads?.bind(navigator);
    const spy = { calls: 0, errors: [] as string[] };
    (window as unknown as { __denySpy?: typeof spy }).__denySpy = spy;
    if (orig) {
      Object.defineProperty(navigator, 'getGamepads', {
        configurable: true,
        value() {
          spy.calls++;
          try {
            return orig();
          } catch (e) {
            spy.errors.push(e instanceof Error ? e.name : String(e));
            throw e;
          }
        },
      });
    }
  });

  const res = await page.goto('/index.html?deny_gamepad=1');
  expect(res?.headers()['permissions-policy']).toBe('gamepad=()');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  const slots = await page.evaluate(() => (window.__nt?.gamepad_enabled ? (window.__nt.gamepad_first_frame?.().length ?? 0) : 0));
  if (process.env.CI) {
    expect(slots).toBe(4);
  } else {
    test.skip(slots !== 4, 'gamepad spec requires a build configured with NT_INPUT_MAX_GAMEPADS=4');
  }

  const keyOk = await page.evaluate((keyB) => {
    const canvas = document.querySelector('canvas')!;
    canvas.focus();
    canvas.dispatchEvent(new KeyboardEvent('keydown', { code: 'KeyB', key: 'b', bubbles: true }));
    const snap = window.__nt!.input_poll();
    window.dispatchEvent(new FocusEvent('blur'));
    window.dispatchEvent(new FocusEvent('focus'));
    window.__nt!.input_poll();
    const spy = (window as unknown as { __denySpy: { calls: number; errors: string[] } }).__denySpy;
    return { keyB: snap.keys[keyB][1], pad0: snap.gamepads![0].connected, spyCalls: spy.calls, spyErrors: spy.errors };
  }, KEY.B);
  expect(keyOk).toEqual({ keyB: 1, pad0: 0, spyCalls: 1, spyErrors: ['SecurityError'] });
  expect(errors).toEqual([]);

  // Deterministic throwing stub: connect pad first, then throw mid-session -> drops active pad cleanly & latches denial.
  await installGamepadHarness(page, []);
  const stubErrors = await bootAndRequireGamepadBuild(page);
  const stubRes = await page.evaluate(() => {
    const stub = window.__gpStub!;
    const p = stub.makePad({ index: 0, buttons: { 0: { pressed: true } } });
    stub.pads[0] = p;
    stub.dispatch('gamepadconnected', p);
    const active = window.__nt!.input_poll().gamepads![0];

    stub.throwError = true;
    const beforeThrow = stub.calls;
    const dropped = window.__nt!.input_poll().gamepads![0];
    const callsOnThrow = stub.calls - beforeThrow;

    // Subsequent focus restore, connect & polls must make 0 getGamepads() and 0 hasFocus() calls (denial latched).
    const beforeLatched = stub.calls;
    const beforeLatchedFocus = stub.hasFocusCalls;
    stub.setFocus(false);
    window.__nt!.input_poll();
    stub.setFocus(true);
    stub.dispatch('gamepadconnected', p);
    for (let i = 0; i < 4; i++) window.__nt!.input_poll();
    const latchedCalls = stub.calls - beforeLatched;
    const latchedFocusCalls = stub.hasFocusCalls - beforeLatchedFocus;
    return { active, dropped, callsOnThrow, latchedCalls, latchedFocusCalls };
  });
  expect(stubRes.active).toMatchObject({ connected: 1, down: BTN.SOUTH });
  expect(stubRes.dropped).toMatchObject({ connected: 0, down: 0, released: BTN.SOUTH });
  expect(stubRes.callsOnThrow).toBe(1);
  expect(stubRes.latchedCalls).toBe(0);
  expect(stubRes.latchedFocusCalls).toBe(0);
  expect(stubErrors).toEqual([]);
});
