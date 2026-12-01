import { test, expect } from '@playwright/test';

type InputSnapshot = {
  lock: number;
  dx: number;
  dy: number;
  relativeX: number;
  relativeY: number;
  dpr: number; // framebuffer pixels per CSS pixel
  keys: number[][]; // [down, pressed, released], indexed by nt_key_t
  pointers: { id: number; active: number; down: number; pressed: number; released: number; x: number; y: number; wheel: number }[];
  chars: number[];
};

// Window hooks the browser_smoke web build exposes (tests/browser/app/main.c, #ifdef __EMSCRIPTEN__).
declare global {
  interface Window {
    __blurTouch?: InputSnapshot;
    __cursorFrame?: InputSnapshot;
    __cursorAt?: [number, number];
    __nt?: {
      ready: boolean;
      input_buffer(): string;
      cursor_mode(mode: number): void;
      input_poll(): InputSnapshot;
      walk_text_cmd_count(): number;
      field_visible(): boolean;
      field_css(): { x: number; y: number };
      mouse(): { active: boolean; down: boolean };
      drawn_frames(): number;
    };
  }
}

// FIRST headless-browser smoke test: a real Chromium drives the genuine web input + clipboard path
// (keydown incl. Cyrillic -> _ntCharBuf ring; DOM paste -> nt_clipboard cache) against the
// browser_smoke test app. No DOM stubbing -- the layer under test is the real engine glue.
test('input field: real keydown (Cyrillic) + paste reaches the buffer and the render path', async ({ page }) => {
  await page.goto('/index.html');

  // Frame barrier: wait for a real rendered frame. Every input event below is frame-synchronized through
  // this so the engine drains it before the next -- robust at any FPS. Fixed-ms settles bunch on a slow
  // (CI swiftshader) frame and drop modifier+key combos / leave a select-all unestablished, which is the
  // CI-only failure this replaces (the typed text replaced only part of the prefill).
  const frame = () => page.evaluate(() => new Promise<void>((r) => requestAnimationFrame(() => requestAnimationFrame(() => r()))));

  // Boot gate: the wasm app sets __nt.ready after its first rendered frame.
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });

  // The field is always laid out (no tabs in browser_smoke); wait until it reports a measured bbox.
  await page.waitForFunction(() => window.__nt!.field_visible() === true, null, { timeout: 10_000 });

  // Focus the REAL widget by clicking its canvas CSS coordinates -> genuine pointerdown -> field focus.
  // Two passes give headroom against a rare cold-frame miss (the typing assert below is the real gate).
  const { x, y } = await page.evaluate(() => window.__nt!.field_css());
  for (let i = 0; i < 2; i++) {
    await page.mouse.move(x, y);
    await frame();
    await page.mouse.down();
    await frame();
    await page.mouse.up();
    await frame();
  }

  // Select-all so the typed text replaces the prefill ("Привет, мир"). Frame-sync each key so the engine
  // drains Ctrl-down (ctrl_held) BEFORE 'a' (NT_KEY_A pressed -> select-all); a fixed settle here races
  // the slow CI frame, leaving the selection unestablished so the type replaces only part of the prefill.
  await page.keyboard.down('Control');
  await frame();
  await page.keyboard.down('a');
  await frame();
  await page.keyboard.up('a');
  await frame();
  await page.keyboard.up('Control');
  await frame();

  // Type 'Привет' via REAL keydown events on the canvas. Playwright's keyboard.type() maps chars to the
  // US physical layout and sends non-Latin (Cyrillic) via insertText -- which fires NO keydown, so the
  // engine's keydown->_ntCharBuf path never sees it. Dispatching genuine KeyboardEvent('keydown') with
  // the Cyrillic e.key drives the exact same listener a Cyrillic keyboard would (the path under test);
  // only the event ORIGIN is synthetic, unavoidable for non-US chars. The first char replaces the
  // select-all selection; frame-sync each so the poll publishes it.
  for (const ch of 'Привет') {
    await page.evaluate((k) => document.querySelector('canvas')!.dispatchEvent(new KeyboardEvent('keydown', { key: k, bubbles: true, cancelable: true })), ch);
    await frame();
  }
  // Confirm the whole edit landed (catches a raced select-all/type deterministically) before pasting.
  await expect.poll(() => page.evaluate(() => window.__nt!.input_buffer()), { timeout: 10_000 }).toBe('Привет');

  // Real clipboard paste path: write 'X' to the OS clipboard, then Ctrl+V. The genuine browser paste
  // event (fired by Ctrl+V) carries the OS clipboard text into the engine's `document` paste listener ->
  // nt_clipboard cache; the field's Ctrl+V handler then reads the cache and inserts. (A synthetic
  // ClipboardEvent does NOT work: Ctrl+V triggers Chromium's own paste event which overwrites the cache
  // with the real OS clipboard.) Frame-synced + sent ONCE, so the paste can't double-insert.
  await page.evaluate(() => navigator.clipboard.writeText('X'));
  await frame();
  await page.keyboard.down('Control');
  await frame();
  await page.keyboard.down('v');
  await frame();
  await page.keyboard.up('v');
  await frame();
  await page.keyboard.up('Control');

  // Assert the genuine game-owned buffer (exact match -- a silent drop or reorder fails).
  await expect
    .poll(() => page.evaluate(() => window.__nt!.input_buffer()), { timeout: 10_000 })
    .toBe('ПриветX');

  // The typed text must also reach the render path (walker emitted text commands this frame).
  const cmdCount = await page.evaluate(() => window.__nt!.walk_text_cmd_count());
  expect(cmdCount).toBeGreaterThan(0);
});

// Fields: disabled URL, email (clicked), password. Tab reaches the password field, then wraps past the
// disabled field back to email; the canvas follows each destination's hint and idle frames rewrite nothing.
test('input Tab wrap: the destination keyboard hint replaces the source one', async ({ page }) => {
  await page.goto('/index.html?input_wrap');
  const frame = () => page.evaluate(() => new Promise<void>((r) => requestAnimationFrame(() => requestAnimationFrame(() => r()))));
  await page.waitForFunction(() => window.__nt?.ready && window.__nt.field_visible(), null, { timeout: 30_000 });
  const canvas = page.locator('canvas');
  const { x, y } = await page.evaluate(() => window.__nt!.field_css());
  await page.mouse.move(x, y);
  await frame();
  await page.mouse.down();
  await frame();
  await page.mouse.up();
  await frame();
  await expect(canvas).toHaveAttribute('inputmode', 'email');
  expect(await canvas.getAttribute('type')).toBeNull();

  // Attribute mutations also count writes of the same value, exposing per-frame hint updates.
  const probe = await canvas.evaluateHandle((el) => {
    const writes: string[] = [];
    const observer = new MutationObserver((records) => {
      for (const record of records) writes.push(record.attributeName!);
    });
    observer.observe(el, { attributes: true, attributeFilter: ['inputmode', 'type'] });
    return { writes, observer };
  });
  const tabThenIdle = async () => {
    await page.keyboard.down('Tab');
    await frame();
    await page.keyboard.up('Tab');
    await frame();
  };
  const expectNoIdleWrites = async () => {
    await probe.evaluate((p) => p.writes.splice(0));
    const n = await page.evaluate(() => window.__nt!.drawn_frames());
    await page.waitForFunction((n0) => window.__nt!.drawn_frames() >= n0 + 3, n);
    expect(await probe.evaluate((p) => p.writes.splice(0))).toEqual([]);
  };

  await tabThenIdle();
  await expect(canvas).toHaveAttribute('type', 'password');
  await expectNoIdleWrites();

  await tabThenIdle();
  await expect(canvas).toHaveAttribute('inputmode', 'email');
  expect(await canvas.getAttribute('type')).toBeNull();
  await expectNoIdleWrites();
  await probe.evaluate((p) => p.observer.disconnect());
  await probe.dispose();

  await page.keyboard.down('x');
  await frame();
  await page.keyboard.up('x');
  await frame();
  expect(await page.evaluate(() => window.__nt!.input_buffer())).toBe('x');
});

// A real mouse dragged from the canvas and released outside it: the captured release lands and the mouse
// leaves (not every browser sends a pointerleave after a captured drag), so no button sticks.
test('mouse: a drag released outside the canvas releases and leaves', async ({ page }) => {
  await page.goto('/index.html');
  const frame = () => page.evaluate(() => new Promise<void>((r) => requestAnimationFrame(() => requestAnimationFrame(() => r()))));
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  const box = await page.evaluate(() => {
    const c = document.querySelector('canvas')!;
    c.style.width = '50vw';
    c.style.height = '50vh';
    return { w: window.innerWidth, h: window.innerHeight };
  });
  await frame();
  await frame();
  await page.mouse.move(box.w * 0.25, box.h * 0.25);
  await frame();
  await page.mouse.down();
  await frame();
  expect(await page.evaluate(() => window.__nt!.mouse())).toEqual({ active: true, down: true });
  await page.mouse.move(box.w * 0.9, box.h * 0.9, { steps: 4 });
  await frame();
  expect(await page.evaluate(() => window.__nt!.mouse())).toEqual({ active: true, down: true });
  await page.mouse.up();
  await frame();
  await frame();
  expect(await page.evaluate(() => window.__nt!.mouse())).toEqual({ active: false, down: false });
});

// A blur during a drag releases the mouse; the canvas still holds the capture, so the next move must not
// press again (the buttons belong to the canvas only from a press on it).
test('mouse: a blur during a drag releases it for good', async ({ page }) => {
  await page.goto('/index.html');
  const frame = () => page.evaluate(() => new Promise<void>((r) => requestAnimationFrame(() => requestAnimationFrame(() => r()))));
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  const vp = page.viewportSize()!;
  await page.mouse.move(vp.width * 0.5, vp.height * 0.5);
  await frame();
  await page.mouse.down();
  await frame();
  expect(await page.evaluate(() => window.__nt!.mouse())).toEqual({ active: true, down: true });
  await page.evaluate(() => {
    const i = document.createElement('input');
    document.body.appendChild(i);
    i.focus();
  });
  await frame();
  await page.mouse.move(vp.width * 0.5 + 10, vp.height * 0.5, { steps: 3 });
  await frame();
  expect(await page.evaluate(() => window.__nt!.mouse())).toEqual({ active: true, down: false });
  await page.mouse.up();
});

test('blur: held input releases in order with the events around it', async ({ page }) => {
  const errors: string[] = [];
  page.on('pageerror', (error) => errors.push(error.message));
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  // One JS task prevents the frame loop from polling between blur and the new input.
  const { held, current, next } = await page.evaluate(() => {
    const canvas = document.querySelector('canvas')!;
    const key = (code: string, value: string) => canvas.dispatchEvent(new KeyboardEvent('keydown', { code, key: value, bubbles: true }));
    canvas.focus();
    key('KeyH', 'h');
    const held = window.__nt!.input_poll();
    key('KeyB', 'b');
    canvas.dispatchEvent(new WheelEvent('wheel', { deltaY: 120, clientX: 100, clientY: 100 }));
    canvas.blur();
    canvas.focus();
    key('KeyA', '😀');
    canvas.dispatchEvent(new WheelEvent('wheel', { deltaY: 240, clientX: 100, clientY: 100 }));
    const current = window.__nt!.input_poll();
    const next = window.__nt!.input_poll();
    return { held, current, next };
  });
  expect(held.keys[7]).toEqual([1, 1, 0]); // H was already held when focus was lost.
  expect(held.chars).toEqual(['h'.codePointAt(0)]);
  expect(current.keys[7]).toEqual([0, 0, 1]);
  expect(current.keys[1]).toEqual([0, 1, 1]); // B was pressed before blur, then released by it.
  expect(current.keys[0]).toEqual([1, 1, 0]);
  expect(current.chars).toEqual(['b'.codePointAt(0), 0x1f600]);
  expect(current.pointers[0].wheel).toBe(3);
  expect(next.keys[0]).toEqual([1, 0, 0]);
  expect(next.keys[7]).toEqual([0, 0, 0]);
  expect(next.chars).toEqual([]);
  expect(next.pointers[0].wheel).toBe(0);
  expect(errors).toEqual([]);
});

test('keys: punctuation and numpad map, and Cmd up releases what macOS never releases', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  const { added, afterCmd } = await page.evaluate(() => {
    const canvas = document.querySelector('canvas')!;
    const key = (type: string, code: string, value: string, metaKey = false) =>
      canvas.dispatchEvent(new KeyboardEvent(type, { code, key: value, metaKey, bubbles: true }));
    canvas.focus();
    window.__nt!.input_poll();
    key('keydown', 'Equal', '=');
    key('keydown', 'Numpad5', '5');
    key('keydown', 'Backquote', '`');
    const added = window.__nt!.input_poll();
    key('keyup', 'Equal', '=');
    key('keyup', 'Numpad5', '5');
    key('keyup', 'Backquote', '`');
    key('keydown', 'MetaLeft', 'Meta', true);
    key('keydown', 'KeyC', 'c', true); // its keyup never comes on macOS
    key('keyup', 'MetaLeft', 'Meta');
    window.__nt!.input_poll();
    const afterCmd = window.__nt!.input_poll();
    return { added, afterCmd };
  });
  expect(added.keys.filter((k) => k[1] === 1).length).toBe(3);
  expect(afterCmd.keys.every((k) => k[0] === 0)).toBe(true);
});

test('blur: a window blur releases held keys even when the canvas keeps focus', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  const { held, after } = await page.evaluate(() => {
    const canvas = document.querySelector('canvas')!;
    canvas.focus();
    window.__nt!.input_poll();
    canvas.dispatchEvent(new KeyboardEvent('keydown', { code: 'KeyW', key: 'w', bubbles: true }));
    const held = window.__nt!.input_poll();
    window.dispatchEvent(new FocusEvent('blur'));
    const after = window.__nt!.input_poll();
    return { held, after };
  });
  expect(held.keys.filter((k) => k[0] === 1).length).toBe(1);
  expect(after.keys.every((k) => k[0] === 0)).toBe(true);
  expect(after.keys.filter((k) => k[2] === 1).length).toBe(1);
});

test.describe('at DPR 2', () => {
  // A DPR other than 1 makes the CSS -> framebuffer mapping observable.
  test.use({ deviceScaleFactor: 2 });

test('blur: a new touch in the same frame gets a free slot and follows later moves', async ({ page, context, browserName }) => {
  test.skip(browserName !== 'chromium', 'genuine touch needs CDP');
  const errors: string[] = [];
  page.on('pageerror', (error) => errors.push(error.message));
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  const frame = () => page.evaluate(() => new Promise<void>((resolve) => requestAnimationFrame(() => requestAnimationFrame(() => resolve()))));
  const cdp = await context.newCDPSession(page);
  const oldTouch = { id: 11, x: 120, y: 240, force: 0.5 };
  const newTouch = { id: 22, x: 350, y: 300, force: 0.5 };
  await cdp.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [oldTouch] });
  await frame();
  const snap = await page.evaluate(() => window.__nt!.input_poll());
  const k = snap.dpr;
  expect(k).toBe(2);
  const held = snap.pointers[1];
  expect(held).toMatchObject({ active: 1, down: 1, x: 120 * k, y: 240 * k });
  await page.evaluate((oldId) => {
    const canvas = document.querySelector('canvas')!;
    // Capture runs before the engine's genuine pointerdown listener; the final listener polls after it.
    canvas.addEventListener('pointerdown', () => {
      canvas.dispatchEvent(new PointerEvent('pointermove', { pointerType: 'touch', pointerId: oldId, clientX: 333, clientY: 444, buttons: 1 }));
      canvas.blur();
      canvas.focus();
    }, { capture: true, once: true });
    canvas.addEventListener('pointerdown', () => {
      window.__blurTouch = window.__nt!.input_poll();
    }, { once: true });
  }, held.id);
  await cdp.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [oldTouch, newTouch] });
  await page.waitForFunction(() => window.__blurTouch !== undefined);
  const current = await page.evaluate(() => window.__blurTouch!);
  // The move before blur applies, then blur releases the old contact; the new one takes a free slot.
  expect(current.pointers[1]).toMatchObject({ id: held.id, active: 1, down: 0, released: 1, x: 333 * k, y: 444 * k });
  expect(current.pointers[2]).toMatchObject({ active: 1, down: 1, pressed: 1, released: 0, x: 350 * k, y: 300 * k });
  const newId = current.pointers[2].id;
  expect(newId).not.toBe(held.id);
  await cdp.send('Input.dispatchTouchEvent', { type: 'touchMove', touchPoints: [{ ...oldTouch, x: 130 }, { ...newTouch, x: 390, y: 320 }] });
  await frame();
  const moved = await page.evaluate(() => window.__nt!.input_poll());
  expect(moved.pointers.slice(1).filter((p) => p.active)).toMatchObject([{ id: newId, down: 1, x: 390 * k, y: 320 * k }]);
  expect(errors).toEqual([]);
});
});

test.describe('cursor lock at DPR 2', () => {
  test.use({ deviceScaleFactor: 2 }); // at DPR 1 the DPR bugs this test catches are invisible

  test('a locked mouse stays at the center, moves unscaled and is placed on unlock', async ({ page }) => {
    await page.goto('/index.html');
    await page.waitForFunction(() => window.__nt?.ready);
    await page.evaluate(() => window.__nt!.cursor_mode(2));
    await page.mouse.click(50, 50);
    await page.waitForFunction(() => window.__nt!.input_poll().lock === 2);
    const sample = await page.evaluateHandle(() => {
      const values: number[] = [];
      function moved(event: PointerEvent) {
        if (!event.movementX && !event.movementY) return;
        document.removeEventListener('pointermove', moved);
        const { dpr, dx, dy, relativeX, relativeY, pointers } = window.__nt!.input_poll();
        const rect = document.querySelector('canvas')!.getBoundingClientRect();
        values.push(dpr, dx, dy, relativeX, relativeY, event.movementX, event.movementY,
          pointers[0].x, pointers[0].y, rect.width / 2 * dpr, rect.height / 2 * dpr);
      }
      document.addEventListener('pointermove', moved);
      return values;
    });
    await page.mouse.move(90, 30, { steps: 4 });
    const [dpr, dx, dy, relativeX, relativeY, expectedX, expectedY, x, y, centerX, centerY] = await sample.jsonValue();
    expect(dpr).toBe(2);
    expect([dx, dy]).toEqual([0, 0]);
    expect([relativeX, relativeY]).toEqual([expectedX, expectedY]);
    expect([x, y]).toEqual([centerX, centerY]);

    // The first mouse event after the unlock places the mouse; Chromium on Linux sends one of its own.
    await page.evaluate(() => {
      const canvas = document.querySelector('canvas')!;
      canvas.addEventListener('pointermove', (event) => {
        const rect = canvas.getBoundingClientRect();
        window.__cursorFrame = window.__nt!.input_poll();
        window.__cursorAt = [(event.clientX - rect.left) * devicePixelRatio, (event.clientY - rect.top) * devicePixelRatio];
      }, { once: true });
      document.exitPointerLock();
    });
    await page.waitForFunction(() => !document.pointerLockElement);
    await page.mouse.move(150, 130);
    await page.waitForFunction(() => window.__cursorFrame);
    const [unlocked, at] = await page.evaluate(() => [window.__cursorFrame!, window.__cursorAt!] as const);
    expect(unlocked.lock).toBe(0); // the browser ended the lock: the mode is over
    expect([unlocked.pointers[0].x, unlocked.pointers[0].y]).toEqual(at);
    expect([unlocked.dx, unlocked.dy, unlocked.relativeX, unlocked.relativeY]).toEqual([0, 0, 0, 0]);
  });
});

test('a lock asked again while the engine still exits stays wanted', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready);
  await page.evaluate(() => window.__nt!.cursor_mode(2));
  await page.waitForFunction(() => document.pointerLockElement === document.querySelector('canvas'));
  await page.evaluate(() => new Promise<void>(resolve => {
    document.addEventListener('pointerlockchange', () => requestAnimationFrame(() => resolve()), { once: true });
    window.__nt!.cursor_mode(0);
    window.__nt!.cursor_mode(2);
  }));
  expect(await page.evaluate(() => window.__nt!.input_poll().lock)).not.toBe(0);
});

test('a keyboard lock places a still mouse at the center and drops the motion before it', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready);
  await page.mouse.move(40, 30);
  await page.evaluate(() => {
    const canvas = document.querySelector('canvas')!;
    Object.defineProperty(navigator, 'userActivation', { value: { isActive: false }, configurable: true });
    canvas.focus();
    // The app polls every frame: feed an unlocked move just before the lock and read the frame at the lock.
    window.addEventListener('pointerlockchange', () => (window as any).Module._nt_window_web_on_input(2, 57, 30, 0, 0, 17, 0), { capture: true, once: true });
    document.addEventListener('pointerlockchange', () => {
      const rect = canvas.getBoundingClientRect();
      (window as any).lockFrame = { ...window.__nt!.input_poll(), width: rect.width, height: rect.height };
    }, { once: true });
    window.__nt!.cursor_mode(2);
    delete (navigator as any).userActivation; // only the key press may ask
  });
  await page.keyboard.press('w');
  const frame = await (await page.waitForFunction(() => (window as any).lockFrame)).jsonValue();
  expect(frame.lock).toBe(2);
  expect([frame.relativeX, frame.relativeY]).toEqual([0, 0]);
  expect([frame.pointers[0].x, frame.pointers[0].y]).toEqual([frame.width / 2 * frame.dpr, frame.height / 2 * frame.dpr]);
});

// Playwright's page.evaluate carries user activation, as the frame after a click does.
test('a lock asked during user activation takes it without another gesture', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready);
  await page.evaluate(() => window.__nt!.cursor_mode(2));
  await page.waitForFunction(() => document.pointerLockElement === document.querySelector('canvas') && window.__nt!.input_poll().lock === 2);
});

test('a lock waits for a gesture, Escape is none, and a host exit ends the mode', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready);
  await page.evaluate(() => {
    const canvas = document.querySelector('canvas')!;
    const request = canvas.requestPointerLock.bind(canvas);
    Object.defineProperty(canvas, 'requestPointerLock', { value(options?: PointerLockOptions) {
      canvas.dataset.attempts = String(Number(canvas.dataset.attempts || 0) + 1);
      return request(options);
    } });
    Object.defineProperty(navigator, 'userActivation', { value: { isActive: false }, configurable: true });
    canvas.focus();
    window.__nt!.cursor_mode(2);
    delete (navigator as any).userActivation;
  });
  const canvas = page.locator('canvas');
  expect(await page.evaluate(() => window.__nt!.input_poll().lock)).toBe(1);
  await page.keyboard.press('Escape');
  await page.keyboard.press('Shift');
  expect(await canvas.getAttribute('data-attempts')).toBeNull(); // Escape and a lone Shift never ask
  await page.mouse.click(50, 50);
  await page.waitForFunction(() => document.pointerLockElement === document.querySelector('canvas') && window.__nt!.input_poll().lock === 2);
  await page.evaluate(() => document.exitPointerLock());
  await page.waitForFunction(() => window.__nt!.input_poll().lock === 0);
  await page.mouse.click(60, 60);
  expect(await canvas.getAttribute('data-attempts')).toBe('1'); // no silent re-lock: the game asks again
  await page.evaluate(() => window.__nt!.cursor_mode(2));
  await page.waitForFunction(() => window.__nt!.input_poll().lock === 2);
  expect(await canvas.getAttribute('data-attempts')).toBe('2');
});

test('a refused gesture ends the mode; a refused activation waits for a gesture', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready);
  await page.evaluate(() => {
    const canvas = document.querySelector('canvas')!;
    Object.defineProperty(canvas, 'requestPointerLock', { value() {
      canvas.dataset.attempts = String(Number(canvas.dataset.attempts || 0) + 1);
      document.dispatchEvent(new Event('pointerlockerror'));
      return Promise.reject(new DOMException('Permission denied', 'NotAllowedError'));
    } });
    Object.defineProperty(navigator, 'userActivation', { value: { isActive: true } });
    window.__nt!.cursor_mode(2);
  });
  const canvas = page.locator('canvas');
  expect(await canvas.getAttribute('data-attempts')).toBe('1');
  expect(await page.evaluate(() => window.__nt!.input_poll().lock)).toBe(1);
  await page.mouse.click(50, 50);
  expect(await canvas.getAttribute('data-attempts')).toBe('2');
  expect(await page.evaluate(() => window.__nt!.input_poll().lock)).toBe(0);
  await page.mouse.click(50, 50);
  expect(await canvas.getAttribute('data-attempts')).toBe('2');
});

test('a pending lock survives another element taking and releasing the lock', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready);
  await page.evaluate(() => {
    Object.defineProperty(navigator, 'userActivation', { value: { isActive: false }, configurable: true });
    window.__nt!.cursor_mode(2);
    delete (navigator as any).userActivation;
    const other = document.createElement('div');
    other.id = 'other';
    other.style.cssText = 'position:fixed;left:0;top:0;width:10px;height:10px';
    document.body.appendChild(other);
  });
  await page.evaluate(() => document.getElementById('other')!.requestPointerLock());
  await page.waitForFunction(() => document.pointerLockElement === document.getElementById('other'));
  await page.evaluate(() => document.exitPointerLock());
  await page.waitForFunction(() => !document.pointerLockElement);
  expect(await page.evaluate(() => window.__nt!.input_poll().lock)).toBe(1);
  await page.mouse.click(50, 50);
  await page.waitForFunction(() => window.__nt!.input_poll().lock === 2);
});

test('a late refusal of an old request does not end a new one', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready);
  await page.evaluate(() => {
    const canvas = document.querySelector('canvas')!;
    Object.defineProperty(canvas, 'requestPointerLock', { value() {
      setTimeout(() => document.dispatchEvent(new Event('pointerlockerror')), 300);
      return Promise.reject(new DOMException('Permission denied', 'NotAllowedError'));
    } });
    Object.defineProperty(navigator, 'userActivation', { value: { isActive: false }, configurable: true });
    window.__nt!.cursor_mode(2);
  });
  await page.mouse.click(50, 50); // a gesture request, refused 300 ms later
  await page.evaluate(() => {
    window.__nt!.cursor_mode(0);
    window.__nt!.cursor_mode(2);
  });
  await page.waitForTimeout(500);
  expect(await page.evaluate(() => window.__nt!.input_poll().lock)).toBe(1);
});

test('unlock during a drag delivers the release over a sibling iframe', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready);
  await page.evaluate(() => {
    const frame = document.createElement('iframe');
    frame.style.cssText = 'position:fixed;right:0;top:0;width:25%;height:100%;border:0';
    document.body.appendChild(frame);
    window.__nt!.cursor_mode(2);
  });
  const viewport = page.viewportSize()!;
  await page.mouse.click(viewport.width / 2, viewport.height / 2, { button: 'right' });
  await page.waitForFunction(() => document.pointerLockElement === document.querySelector('canvas'));
  await page.evaluate(() => {
    const canvas = document.querySelector('canvas')!;
    canvas.addEventListener('pointerdown', () => {
      canvas.dataset.lockedDown = String(window.__nt!.input_poll().pointers[0].down);
      window.__nt!.cursor_mode(0);
    }, { once: true });
  });
  await page.mouse.down();
  await expect(page.locator('canvas')).toHaveAttribute('data-locked-down', '1');
  await page.waitForFunction(() => !document.pointerLockElement);
  await page.mouse.move(viewport.width * 0.9, viewport.height / 2);
  await page.mouse.up();
  await expect.poll(() => page.evaluate(() => window.__nt!.mouse())).toEqual({ active: false, down: false });
});
