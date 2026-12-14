import { test, expect } from '@playwright/test';

declare global {
  interface Window {
    __gpOffCalls?: number;
    __nt?: {
      ready: boolean;
      gamepad_enabled?: boolean;
      input_poll(): { gamepads?: unknown };
    };
  }
}

test('NT_INPUT_MAX_GAMEPADS=0: zero getGamepads calls and zero gamepad glue in bundle', async ({ page, request }) => {
  const errors: string[] = [];
  page.on('pageerror', (err) => errors.push(err.message));

  await page.addInitScript(() => {
    window.__gpOffCalls = 0;
    Object.defineProperty(navigator, 'getGamepads', {
      configurable: true,
      value() {
        window.__gpOffCalls = (window.__gpOffCalls || 0) + 1;
        return [];
      },
    });
  });

  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });

  const enabled = await page.evaluate(() => !!window.__nt?.gamepad_enabled);
  if (process.env.NT_EXPECT_GAMEPADS === '0') {
    expect(enabled).toBe(false);
  } else {
    test.skip(enabled, 'gamepad_off spec only applies to NT_INPUT_MAX_GAMEPADS=0 builds');
  }

  const res = await page.evaluate(() => {
    const bootCalls = window.__gpOffCalls || 0;
    let hasGamepadsField = false;
    for (let i = 0; i < 10; i++) {
      if ('gamepads' in window.__nt!.input_poll()) hasGamepadsField = true;
    }
    const input = document.createElement('input');
    document.body.appendChild(input);
    input.focus();
    window.__nt!.input_poll();
    input.blur();
    window.__nt!.input_poll();
    return { bootCalls, totalCalls: window.__gpOffCalls || 0, hasGamepadsField };
  });

  expect(res.bootCalls).toBe(0);
  expect(res.totalCalls).toBe(0);
  expect(res.hasGamepadsField).toBe(false);

  // Verify the compiled OFF JS loader contains the real window bridge (positive control) and omits gamepad glue.
  const jsRes = await request.get('/index.js');
  expect(jsRes.ok()).toBe(true);
  const jsText = await jsRes.text();
  expect(jsText).toContain('ntSetCursorMode');
  expect(jsText).not.toContain('ntPollGamepads');
  expect(jsText).not.toContain('_nt_window_web_on_gamepad_');
  expect(jsText).not.toContain('gamepadconnected');
  expect(jsText).not.toContain('gamepaddisconnected');
  expect(jsText).not.toContain('getGamepads');
  expect(errors).toEqual([]);
});
