import { test, expect } from '@playwright/test';

type BankHooks = {
  ready: boolean;
  programs_ready(): boolean;
  skeletal_bank_probe?: () => number;
  skeletal_v1_multipass_probe?: () => number;
  skeletal_v1_restore_probe?: (step: number) => number;
};

const NOT_READY = 0x80000000;

function attachErrorCollector(page: import('@playwright/test').Page, allowContextLost = false): string[] {
  const errors: string[] = [];
  page.on('pageerror', error => errors.push(error.message));
  page.on('console', message => {
    const text = message.text();
    if (allowContextLost && text === 'ERROR [gfx] WebGL context lost') return;
    if (message.type() === 'error' || /\b(abort(?:ed)?|(?:GL_)?INVALID_\w+|(?:GL_)?OUT_OF_MEMORY)\b/i.test(text)) {
      errors.push(text);
    }
  });
  return errors;
}

test('skeletal bank covers row-crossing, static clip, loop wrap and reverse playback in WebGL2', async ({ page }) => {
  const errors = attachErrorCollector(page);
  await page.goto('/');
  await page.waitForFunction(() => {
    const hooks = (window as unknown as { __nt?: BankHooks }).__nt;
    return hooks?.ready && hooks.programs_ready();
  });

  /* 0x80000000: programs still linking. Bits 0..3: row-crossing, static 1-frame,
   * forward wrap, reverse wrap+clamp; bit 4: all 4 instances in 1 instanced draw call. */
  const probe = () =>
    page.evaluate(() => {
      const fn = (window as unknown as { __nt?: BankHooks }).__nt?.skeletal_bank_probe;
      return fn ? fn() >>> 0 : -1;
    });
  let mask = NOT_READY;
  await expect.poll(async () => (mask = await probe())).not.toBe(NOT_READY);
  expect(mask).toBe(0x1f);
  expect(errors).toEqual([]);
});

test('skeletal v1 sequential depth-only + color multipass reuses prepared bindings in WebGL2', async ({ page }) => {
  const errors = attachErrorCollector(page);
  await page.goto('/');
  await page.waitForFunction(() => {
    const hooks = (window as unknown as { __nt?: BankHooks }).__nt;
    return hooks?.ready && hooks.programs_ready();
  });

  /* Bits 0..1: color pass matches CPU ref (CPU palette, RGBA16F bank).
   * Bits 2..3: sequential DEPTH24-only pass matches CPU depth ref (CPU, Bank).
   * Bit 4: exactly 1 glTexSubImage2D upload across prepare + Depth + Color. */
  const probe = () =>
    page.evaluate(() => {
      const fn = (window as unknown as { __nt?: BankHooks }).__nt?.skeletal_v1_multipass_probe;
      return fn ? fn() >>> 0 : -1;
    });
  let mask = NOT_READY;
  await expect.poll(async () => (mask = await probe())).not.toBe(NOT_READY);
  expect(mask).toBe(0x1f);
  expect(errors).toEqual([]);
});

test('skeletal v1 gpu and baked bank recover after real WEBGL_lose_context in WebGL2', async ({ page }) => {
  test.setTimeout(90_000);
  const errors = attachErrorCollector(page, true);
  await page.goto('/');
  await page.waitForFunction(() => {
    const hooks = (window as unknown as { __nt?: BankHooks }).__nt;
    return hooks?.ready && hooks.programs_ready();
  });

  const runRestoreStep = (step: number) =>
    page.evaluate(s => {
      const fn = (window as unknown as { __nt?: BankHooks }).__nt?.skeletal_v1_restore_probe;
      return fn ? fn(s) >>> 0 : -1;
    }, step);

  let baseline = NOT_READY;
  await expect.poll(async () => (baseline = await runRestoreStep(0))).not.toBe(NOT_READY);
  expect(baseline).toBe(0x03);

  const hasExt = await page.evaluate(() => {
    const gl = document.querySelector('canvas')!.getContext('webgl2')!;
    const ext = gl.getExtension('WEBGL_lose_context') ?? undefined;
    (window as unknown as { __ntLossExt?: WEBGL_lose_context }).__ntLossExt = ext;
    ext?.loseContext();
    return ext !== undefined;
  });
  expect(hasExt).toBe(true);
  await page.waitForFunction(
    () => {
      const gl = document.querySelector('canvas')!.getContext('webgl2')!;
      const hooks = (window as unknown as { __nt?: BankHooks }).__nt;
      return gl.isContextLost() && !hooks?.programs_ready();
    },
    null,
    { timeout: 10_000 }
  );

  await page.evaluate(() => (window as unknown as { __ntLossExt?: WEBGL_lose_context }).__ntLossExt!.restoreContext());
  await page.waitForFunction(
    () => {
      const hooks = (window as unknown as { __nt?: BankHooks }).__nt;
      return hooks?.programs_ready();
    },
    null,
    { timeout: 30_000 }
  );

  let restored = NOT_READY;
  await expect.poll(async () => (restored = await runRestoreStep(1)), { timeout: 15_000 }).not.toBe(NOT_READY);
  expect(restored).toBe(0x0f);

  expect(await runRestoreStep(2)).toBe(1);
  expect(errors).toEqual([]);
});
