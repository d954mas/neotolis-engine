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

type InputSnapshot = { keys: number[][]; gamepads?: GamepadSlot[] };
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
      connect(init: StubPadInit): StubGamepad;
      disconnect(pad: StubGamepad): void;
      poll(): GamepadSlot[];
      measure<T>(fn: () => T): { res: T; calls: number; focusCalls: number };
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
} as const;
const ZERO_AXES = [0, 0, 0, 0, 0, 0];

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
          buttons.push({ pressed, value: b && typeof b.value === 'number' ? b.value : pressed ? 1 : 0 });
        }
        return {
          index: init.index,
          id: init.id ?? 'DualSense Wireless Controller (STANDARD GAMEPAD Vendor: 054c Product: 0ce6)',
          mapping: init.mapping ?? 'standard',
          connected: init.connected ?? true,
          buttons,
          axes: init.axes ? init.axes.slice() : [0, 0, 0, 0],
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
        connect(init: StubPadInit) {
          const p = makePad(init);
          stub.pads[p.index] = p;
          stub.dispatch('gamepadconnected', p);
          return p;
        },
        disconnect(pad: StubGamepad) {
          stub.pads[pad.index] = null;
          pad.connected = false;
          stub.dispatch('gamepaddisconnected', pad);
        },
        poll() {
          return window.__nt!.input_poll().gamepads!;
        },
        measure<T>(fn: () => T) {
          const c0 = stub.calls;
          const f0 = stub.hasFocusCalls;
          return { res: fn(), calls: stub.calls - c0, focusCalls: stub.hasFocusCalls - f0 };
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

      for (const p of padsInit) stub.pads[p.index] = makePad(p);

      Object.defineProperty(document, 'hasFocus', {
        configurable: true,
        value() {
          stub.hasFocusCalls++;
          return stub.hasFocus;
        },
      });
      Object.defineProperty(document, 'visibilityState', { configurable: true, get: () => stub.visibility });
      Object.defineProperty(document, 'hidden', { configurable: true, get: () => stub.visibility !== 'visible' });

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

async function bootGamepadBuild(page: Page, url = '/index.html') {
  const errors: string[] = [];
  page.on('pageerror', (err) => errors.push(err.message));
  await page.goto(url);
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  const slots = await page.evaluate(() => (window.__nt?.gamepad_enabled ? (window.__nt.gamepad_first_frame?.().length ?? 0) : 0));
  if (process.env.NT_EXPECT_GAMEPADS === '4') {
    expect(slots).toBe(4);
  } else {
    test.skip(slots !== 4, 'gamepad spec requires a build configured with NT_INPUT_MAX_GAMEPADS=4');
  }
  return errors;
}

test('pre-exposed stationary pad survives window_init -> input_init on fresh focused body', async ({ page }) => {
  await installGamepadHarness(page, [{ index: 2, axes: [0, 0, 0, 0] }]);
  const errors = await bootGamepadBuild(page);

  const res = await page.evaluate(() => ({
    body: document.activeElement === document.body,
    initCalls: window.__gpStub!.initCalls,
    bootCalls: window.__gpStub!.calls,
    first0: window.__nt!.gamepad_first_frame!()[0],
  }));

  expect(res.body).toBe(true);
  expect(res.initCalls).toBe(0);
  expect(res.bootCalls).toBeGreaterThanOrEqual(1);
  expect(res.first0).toMatchObject({ connected: 1, vid: 0x054c, pid: 0x0ce6, down: 0, pressed: 0, released: 0, axes: ZERO_AXES });
  expect(errors).toEqual([]);
});

test('boot discovery, steady idle=0, connect/edges/disconnect, reuse, hot-swap, and stale events', async ({ page }) => {
  await installGamepadHarness(page);
  const errors = await bootGamepadBuild(page);

  const r = await page.evaluate(() => {
    const s = window.__gpStub!;
    const boot = { body: document.activeElement === document.body, initCalls: s.initCalls, calls: s.calls };
    const idle = s.measure(() => {
      for (let i = 0; i < 10; i++) s.poll();
    });
    const nonStd = s.measure(() => {
      s.connect({ index: 0, id: 'Raw Joystick', mapping: '' });
      return s.poll()[0].connected;
    });

    // Late connect at sparse index 3 with SOUTH held; delayed duplicate must not disconnect or jump slots.
    let pad!: StubGamepad;
    const connect = s.measure(() => {
      pad = s.connect({ index: 3, buttons: { 0: { pressed: true } } });
      return s.poll()[0];
    });
    s.dispatch('gamepadconnected', pad);
    const dup = s.poll();
    const hold = s.measure(() => [s.poll()[0], s.poll()[0]]);

    pad.buttons[0].pressed = false;
    const release = s.poll()[0];

    pad.buttons[0].pressed = true;
    pad.axes = [0.5, -0.5, 0.25, -0.25];
    s.poll();
    const disc = s.measure(() => {
      s.disconnect(pad);
      return s.poll()[0];
    });
    const postDiscIdle = s.measure(() => {
      for (let i = 0; i < 10; i++) s.poll();
    });

    // Reconnect reuses slot 0; stale disconnect from old pad id is ignored.
    const pad2 = s.connect({ index: 3, id: '54c-ce6-DualSense', buttons: { 1: { pressed: true } } });
    const reuse = s.poll()[0];
    s.dispatch('gamepaddisconnected', pad);
    const afterStale = s.poll()[0];

    // Same-frame disconnect + reconnect at same index & id.
    s.disconnect(pad2);
    s.connect({ index: 3, id: '54c-ce6-DualSense', buttons: { 2: { pressed: true } } });
    const sameFrame = s.poll();

    // Hot-swap different id at same index: via reconcile (no events), then via gamepadconnected.
    s.pads[3] = s.makePad({ index: 3, id: '045e-028e-SwapReconcile', buttons: { 3: { pressed: true } } });
    const swapReconcile = s.poll();
    s.connect({ index: 3, id: '046d-c216-SwapEvent', buttons: { 0: { pressed: true } } });
    const swapEvent = s.poll();

    return { boot, idle, nonStd, connect, dup, hold, release, disc, postDiscIdle, reuse, afterStale, sameFrame, swapReconcile, swapEvent };
  });

  expect(r.boot).toEqual({ body: true, initCalls: 0, calls: 1 });
  expect(r.idle).toMatchObject({ calls: 0, focusCalls: 0 });
  expect(r.nonStd).toMatchObject({ res: 0, calls: 0 });
  expect(r.connect.calls).toBe(1);
  expect(r.connect.res).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: BTN.SOUTH, released: 0 });
  expect(r.dup[0]).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(r.dup[1].connected).toBe(0);
  expect(r.hold.calls).toBe(2);
  expect(r.hold.res[0]).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(r.hold.res[1]).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(r.release).toMatchObject({ connected: 1, down: 0, pressed: 0, released: BTN.SOUTH });
  expect(r.disc.calls).toBe(0);
  expect(r.disc.res).toMatchObject({ connected: 0, vid: 0x054c, pid: 0x0ce6, down: 0, pressed: 0, released: BTN.SOUTH, axes: ZERO_AXES });
  expect(r.postDiscIdle).toMatchObject({ calls: 0, focusCalls: 0 });
  expect(r.reuse).toMatchObject({ connected: 1, vid: 0x054c, pid: 0x0ce6, down: BTN.EAST, pressed: BTN.EAST, released: 0 });
  expect(r.afterStale).toMatchObject({ connected: 1, down: BTN.EAST, pressed: 0, released: 0 });
  expect(r.sameFrame[0]).toMatchObject({ connected: 0, down: 0, released: BTN.EAST });
  expect(r.sameFrame[1]).toMatchObject({ connected: 1, down: BTN.WEST, pressed: BTN.WEST });
  expect(r.swapReconcile[1]).toMatchObject({ connected: 0, vid: 0x054c, pid: 0x0ce6, released: BTN.WEST });
  expect(r.swapReconcile[0]).toMatchObject({ connected: 1, vid: 0x045e, pid: 0x028e, down: BTN.NORTH, pressed: BTN.NORTH });
  expect(r.swapEvent[0]).toMatchObject({ connected: 0, vid: 0x045e, pid: 0x028e, released: BTN.NORTH });
  expect(r.swapEvent[1]).toMatchObject({ connected: 1, vid: 0x046d, pid: 0xc216, down: BTN.SOUTH, pressed: BTN.SOUTH });
  expect(errors).toEqual([]);
});

test('all 14 buttons, guide ignore, asymmetric sticks, triggers, clamping, and VID/PID formats', async ({ page }) => {
  await installGamepadHarness(page);
  const errors = await bootGamepadBuild(page);

  const r = await page.evaluate(() => {
    const s = window.__gpStub!;
    let cur = s.connect({ index: 0, id: 'Logitech Dual Action (Vendor: 046d Product: c216)' });
    const initial = s.poll()[0];

    const bits = [0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 14, 15].map((idx) => {
      for (const b of cur.buttons) b.pressed = false;
      cur.buttons[idx].pressed = true;
      return s.poll()[0].down;
    });
    for (const b of cur.buttons) b.pressed = false;
    cur.buttons[6] = { pressed: true, value: 0.25 };
    cur.buttons[7] = { pressed: true, value: 0.85 };
    cur.buttons[16].pressed = true;
    cur.buttons[17].pressed = true;
    cur.axes = [-0.75, 0.03, 1.0, -0.25];
    const analog = s.poll()[0];

    cur.axes = [-1.00003, 1.5, Number.NaN, Number.NEGATIVE_INFINITY];
    cur.buttons[6].value = -0.0;
    cur.buttons[7].value = 1.25;
    const clamped = s.poll()[0];

    cur.axes = [Number.POSITIVE_INFINITY, -0.0];
    cur.buttons[6].value = Number.NaN;
    cur.buttons[7].value = Number.POSITIVE_INFINITY;
    const nonFinite = s.poll()[0];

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
    const parsedIds = idCases.map((id) => {
      s.disconnect(cur);
      s.poll();
      cur = s.connect({ index: 0, id });
      const slot = s.poll()[0];
      return [slot.vid, slot.pid];
    });
    return { initial, bits, analog, clamped, nonFinite, parsedIds };
  });

  expect(r.initial).toMatchObject({ connected: 1, vid: 0x046d, pid: 0xc216 });
  expect(r.bits).toEqual(Array.from({ length: 14 }, (_, b) => 1 << b));
  expect(r.analog.down).toBe(0);
  expect(r.analog.axes.map((v) => Math.round(v * 100))).toEqual([-75, 3, 100, -25, 25, 85]);
  expect(r.clamped.axes).toEqual([-1, 1, 0, 0, 0, 1]);
  expect(Object.is(r.clamped.axes[4], -0)).toBe(false);
  expect(r.nonFinite.axes).toEqual(ZERO_AXES);
  expect(Object.is(r.nonFinite.axes[1], -0)).toBe(false);
  expect(r.parsedIds).toEqual([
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

test('5th overflow pad enters freed slot after disconnect publishes (focused and unfocused baseline)', async ({ page }) => {
  await installGamepadHarness(page);
  const errors = await bootGamepadBuild(page);

  const r = await page.evaluate(() => {
    const s = window.__gpStub!;
    const pads = [1, 3, 7, 10, 14].map((index, i) => s.connect({ index, id: `045e-000${i + 1}-Pad${i}`, buttons: { [i]: { pressed: true } } }));
    const full = s.poll();

    // Focused: disconnect slot 2 (index 7); next poll admits waiting 5th pad (index 14, pid 5) with pressed.
    s.disconnect(pads[2]);
    const discFocused = s.poll();
    const admittedFocused = s.poll();

    // Unfocused: add a new waiting overflow pad (index 15, pid 6, holding SOUTH), focus <input>, disconnect slot 0,
    // verify poll 1 publishes disconnect and poll 2 admits overflow pad neutrally (0 getGamepads), then refocus baselines (pressed=0).
    const input = document.createElement('input');
    document.body.appendChild(input);
    s.connect({ index: 15, id: '045e-0006-OverflowUnfocused', buttons: { 0: { pressed: true } } });
    s.poll();
    input.focus();
    s.poll();

    const unfocused = s.measure(() => {
      s.disconnect(pads[0]);
      const p1 = s.poll()[0];
      const p2 = s.poll()[0];
      return { p1, p2 };
    });
    const refocus = s.measure(() => {
      input.blur();
      return s.poll()[0];
    });
    return { full, discFocused, admittedFocused, unfocused, refocus };
  });

  expect(r.full.map((g) => g.pid)).toEqual([1, 2, 3, 4]);
  expect(r.discFocused[2]).toMatchObject({ connected: 0, pid: 3, down: 0, released: BTN.WEST });
  expect(r.admittedFocused[2]).toMatchObject({ connected: 1, pid: 5, down: BTN.L_SHOULDER, pressed: BTN.L_SHOULDER, released: 0 });
  expect([0, 1, 3].map((i) => ({ pid: r.admittedFocused[i].pid, p: r.admittedFocused[i].pressed }))).toEqual([
    { pid: 1, p: 0 },
    { pid: 2, p: 0 },
    { pid: 4, p: 0 },
  ]);
  expect(r.unfocused.calls).toBe(0);
  expect(r.unfocused.res.p1).toMatchObject({ connected: 0, pid: 1, down: 0, released: 0 });
  expect(r.unfocused.res.p2).toMatchObject({ connected: 1, pid: 6, down: 0, pressed: 0, released: 0 });
  expect(r.refocus.calls).toBe(1);
  expect(r.refocus.res).toMatchObject({ connected: 1, pid: 6, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(errors).toEqual([]);
});

test('page focus (body <-> canvas, inputs, stopPropagation, unfocused connect, hidden tab, silent recovery) and missed plug/unplug', async ({ page }) => {
  await installGamepadHarness(page);
  const errors = await bootGamepadBuild(page);

  const r = await page.evaluate((keyW) => {
    const s = window.__gpStub!;
    const canvas = document.querySelector('canvas')!;
    const [inputA, inputB, btnEl] = ['input', 'input', 'button'].map((t) => document.body.appendChild(document.createElement(t)));
    inputA.addEventListener('focusin', (e) => e.stopPropagation());
    inputA.addEventListener('focusout', (e) => e.stopPropagation());
    inputB.addEventListener('focusout', (e) => e.stopPropagation());

    const pad0 = s.connect({ index: 0, id: '054c-0ce6-Pad0', buttons: { 0: { pressed: true }, 1: { pressed: true } }, axes: [0.5, -0.25, 0, 0] });
    const onBody = s.poll()[0];

    const onCanvas = s.measure(() => {
      canvas.focus();
      return s.poll()[0];
    });

    canvas.dispatchEvent(new KeyboardEvent('keydown', { code: 'KeyW', key: 'w', bubbles: true }));
    window.__nt!.input_poll();
    canvas.blur();
    const afterCanvasBlur = { body: document.activeElement === document.body, snap: window.__nt!.input_poll() };

    // Focus <input A> (capture-phase beats stopPropagation): releases pad, stops polling.
    const inInputA = s.measure(() => {
      inputA.focus();
      const first = s.poll()[0];
      for (let i = 0; i < 4; i++) s.poll();
      return first;
    });

    // Delivered gamepadconnected while unfocused registers neutrally with 0 getGamepads() calls -> baselines on return.
    let padUnfocused!: StubGamepad;
    const unfConn = s.measure(() => {
      padUnfocused = s.connect({ index: 2, id: '046d-c216-UnfocusedConn', buttons: { 0: { pressed: true } } });
      return s.poll()[1];
    });

    // Synthetic focusout toward inputB + real focus move inputA -> inputB stay suppressed with 0 calls.
    const inputBStep = s.measure(() => {
      inputA.dispatchEvent(new FocusEvent('focusout', { bubbles: true, relatedTarget: inputB }));
      const mid = s.poll()[0];
      inputB.focus();
      return { mid, end: s.poll()[0] };
    });

    pad0.buttons[1].pressed = false;
    const ret = s.measure(() => {
      inputB.blur();
      return s.poll();
    });
    s.disconnect(padUnfocused);
    s.poll();

    // <button> blur+refocus in one frame publishes released + baseline down.
    btnEl.focus();
    btnEl.blur();
    const sameFrame = s.poll()[0];

    // Window blur -> 0 calls; silent focus recovery WITHOUT a focus event baselines on poll.
    const winBlur = s.measure(() => {
      s.setFocus(false);
      const snap = s.poll()[0];
      s.poll();
      return snap;
    });
    const silentRecover = s.measure(() => {
      s.hasFocus = true;
      return s.poll()[0];
    });

    // Hidden tab + missed background unplug of pad0 & plug of pad1 -> 1 coalesced discovery reconciles both.
    const hidden = s.measure(() => {
      s.setVisibility('hidden');
      const snap = s.poll()[0];
      s.poll();
      return snap;
    });
    s.pads[0] = null;
    const pad1 = s.makePad({ index: 4, id: '045e-028e-MissedPlug', buttons: { 3: { pressed: true } } });
    s.pads[4] = pad1;
    const visRet = s.measure(() => {
      s.setVisibility('visible');
      return s.poll();
    });

    // Empty-set restoration: disconnect pad1, blur, plug pad2 without event, refocus -> 1 discovery finds it.
    s.disconnect(pad1);
    s.poll();
    s.setFocus(false);
    s.poll();
    s.pads[1] = s.makePad({ index: 1, id: '054c-0ce6-EmptyReturn', buttons: { 0: { pressed: true } } });
    const emptyRet = s.measure(() => {
      s.setFocus(true);
      return s.poll()[0];
    });

    return {
      onBody,
      onCanvas,
      afterCanvasBlur: { body: afterCanvasBlur.body, pad0: afterCanvasBlur.snap.gamepads![0], keyW: afterCanvasBlur.snap.keys[keyW] },
      inInputA,
      unfConn,
      inputBStep,
      ret,
      sameFrame,
      winBlur,
      silentRecover,
      hidden,
      visRet,
      emptyRet,
    };
  }, KEY.W);

  expect(r.onBody).toMatchObject({ connected: 1, down: BTN.SOUTH | BTN.EAST, pressed: BTN.SOUTH | BTN.EAST, released: 0 });
  expect(r.onCanvas).toMatchObject({ calls: 1, res: { connected: 1, down: BTN.SOUTH | BTN.EAST, pressed: 0, released: 0 } });
  expect(r.afterCanvasBlur.body).toBe(true);
  expect(r.afterCanvasBlur.pad0).toMatchObject({ connected: 1, down: BTN.SOUTH | BTN.EAST, pressed: 0, released: 0 });
  expect(r.afterCanvasBlur.keyW).toEqual([0, 0, 1]);
  expect(r.inInputA.calls).toBe(0);
  expect(r.inInputA.res).toMatchObject({ connected: 1, down: 0, pressed: 0, released: BTN.SOUTH | BTN.EAST, axes: ZERO_AXES });
  expect(r.unfConn).toMatchObject({ calls: 0, res: { connected: 1, vid: 0x046d, pid: 0xc216, down: 0, pressed: 0, released: 0 } });
  expect(r.inputBStep.calls).toBe(0);
  expect(r.inputBStep.res.mid).toMatchObject({ connected: 1, down: 0, pressed: 0, released: 0 });
  expect(r.inputBStep.res.end).toMatchObject({ connected: 1, down: 0, pressed: 0, released: 0 });
  expect(r.ret.calls).toBe(1);
  expect(r.ret.res[0]).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(r.ret.res[0].axes[0]).toBeCloseTo(0.5, 5);
  expect(r.ret.res[1]).toMatchObject({ connected: 1, vid: 0x046d, pid: 0xc216, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(r.sameFrame).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: BTN.SOUTH });
  expect(r.winBlur).toMatchObject({ calls: 0, res: { connected: 1, down: 0, released: BTN.SOUTH, axes: ZERO_AXES } });
  expect(r.silentRecover.calls).toBe(1);
  expect(r.silentRecover.res).toMatchObject({ connected: 1, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(r.silentRecover.res.axes[0]).toBeCloseTo(0.5, 5);
  expect(r.hidden).toMatchObject({ calls: 0, res: { connected: 1, down: 0, released: BTN.SOUTH, axes: ZERO_AXES } });
  expect(r.visRet.calls).toBe(1);
  expect(r.visRet.res[0]).toMatchObject({ connected: 0, vid: 0x054c, pid: 0x0ce6 });
  expect(r.visRet.res[1]).toMatchObject({ connected: 1, vid: 0x045e, pid: 0x028e, down: BTN.NORTH, pressed: BTN.NORTH });
  expect(r.emptyRet).toMatchObject({ calls: 1, res: { connected: 1, vid: 0x054c, pid: 0x0ce6, down: BTN.SOUTH, pressed: BTN.SOUTH } });
  expect(errors).toEqual([]);
});

test('unfocused boot + delivered gamepadconnected baselines on focus return without false press', async ({ page }) => {
  await installGamepadHarness(page, [], { initialFocus: false });
  const errors = await bootGamepadBuild(page);

  const r = await page.evaluate(() => {
    const s = window.__gpStub!;
    const bootCalls = s.calls;
    s.connect({ index: 0, id: '054c-0ce6-UnfocusedBoot', buttons: { 0: { pressed: true } } });
    const whileUnfocused = s.poll()[0];
    const unfocusedCalls = s.calls;
    s.setFocus(true);
    return { bootCalls, unfocusedCalls, whileUnfocused, afterFocus: s.poll()[0] };
  });

  expect(r.bootCalls).toBe(0);
  expect(r.unfocusedCalls).toBe(0);
  expect(r.whileUnfocused).toMatchObject({ connected: 1, vid: 0x054c, pid: 0x0ce6, down: 0, pressed: 0, released: 0 });
  expect(r.afterFocus).toMatchObject({ connected: 1, vid: 0x054c, pid: 0x0ce6, down: BTN.SOUTH, pressed: 0, released: 0 });
  expect(errors).toEqual([]);
});

test('bot gate freezes published pad state while focused and blurred, tracks unplug, and baselines on reopen', async ({ page }) => {
  await installGamepadHarness(page);
  const errors = await bootGamepadBuild(page);

  const r = await page.evaluate(() => {
    const s = window.__gpStub!;
    const p0 = s.connect({ index: 0, buttons: { 0: { pressed: true }, 1: { pressed: true } }, axes: [0.4, -0.6, 0, 0] });
    const p1 = s.connect({ index: 1, buttons: { 2: { pressed: true } } });
    s.poll();

    window.__nt!.player_enabled!(false);
    p0.buttons[0].pressed = false;
    p0.buttons[3].pressed = true;
    p0.axes = [0, 0, 0, 0];
    s.disconnect(p1);
    const gatedFocused = s.poll();

    s.setFocus(false);
    const gatedBlur = s.poll()[0];

    s.setFocus(true);
    window.__nt!.player_enabled!(true);
    return { gatedFocused, gatedBlur, reopen: s.poll()[0] };
  });

  expect(r.gatedFocused[0]).toMatchObject({ connected: 1, down: BTN.SOUTH | BTN.EAST, pressed: 0, released: 0 });
  expect(r.gatedFocused[0].axes[0]).toBeCloseTo(0.4, 5);
  expect(r.gatedFocused[1]).toMatchObject({ connected: 0, down: 0, released: BTN.WEST });
  expect(r.gatedBlur).toMatchObject({ connected: 1, down: BTN.SOUTH | BTN.EAST, pressed: 0, released: 0 });
  expect(r.gatedBlur.axes[0]).toBeCloseTo(0.4, 5);
  expect(r.reopen).toMatchObject({ connected: 1, down: BTN.EAST | BTN.NORTH, pressed: 0, released: BTN.SOUTH, axes: ZERO_AXES });
  expect(errors).toEqual([]);
});

test('missing navigator.getGamepads keeps keyboard and game working with zero errors', async ({ page }) => {
  await installGamepadHarness(page, [], { missingApi: true });
  const errors = await bootGamepadBuild(page);

  const keyPressed = await page.evaluate((keyA) => {
    const s = window.__gpStub!;
    s.dispatch('gamepadconnected', s.makePad({ index: 0 }));
    s.setFocus(false);
    s.setFocus(true);
    const canvas = document.querySelector('canvas')!;
    canvas.focus();
    canvas.dispatchEvent(new KeyboardEvent('keydown', { code: 'KeyA', key: 'a', bubbles: true }));
    return window.__nt!.input_poll().keys[keyA][1];
  }, KEY.A);

  expect(keyPressed).toBe(1);
  expect(errors).toEqual([]);
});

test('denied Permissions Policy (real HTTP header and mid-session throwing stub) latches denial and keeps game working', async ({ page }) => {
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

  const errors: string[] = [];
  page.on('pageerror', (err) => errors.push(err.message));
  const resp = await page.goto('/index.html?deny_gamepad=1');
  expect(resp?.headers()['permissions-policy']).toBe('gamepad=()');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  const slots = await page.evaluate(() => (window.__nt?.gamepad_enabled ? (window.__nt.gamepad_first_frame?.().length ?? 0) : 0));
  if (process.env.NT_EXPECT_GAMEPADS === '4') {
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

  await installGamepadHarness(page);
  const stubErrors = await bootGamepadBuild(page);
  const r = await page.evaluate(() => {
    const s = window.__gpStub!;
    const p = s.connect({ index: 0, buttons: { 0: { pressed: true } } });
    const active = s.poll()[0];
    s.throwError = true;
    const dropped = s.measure(() => s.poll()[0]);
    const latched = s.measure(() => {
      s.setFocus(false);
      s.poll();
      s.setFocus(true);
      s.dispatch('gamepadconnected', p);
      for (let i = 0; i < 4; i++) s.poll();
    });
    return { active, dropped, latched };
  });

  expect(r.active).toMatchObject({ connected: 1, down: BTN.SOUTH });
  expect(r.dropped).toMatchObject({ calls: 1, res: { connected: 0, down: 0, released: BTN.SOUTH } });
  expect(r.latched).toMatchObject({ calls: 0, focusCalls: 0 });
  expect(stubErrors).toEqual([]);
});
