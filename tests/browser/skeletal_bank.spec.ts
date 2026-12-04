import { test, expect } from '@playwright/test';

type BankHooks = {
  ready: boolean;
  programs_ready(): boolean;
  skeletal_bank_probe?: () => number;
};

test('skeletal bank covers row-crossing, static clip, loop wrap and reverse playback in WebGL2', async ({ page }) => {
  const errors: string[] = [];
  page.on('pageerror', error => errors.push(error.message));
  await page.goto('/');
  await page.waitForFunction(() => {
    const hooks = (window as unknown as { __nt?: BankHooks }).__nt;
    return hooks?.ready && hooks.programs_ready();
  });

  /* 0x80000000: programs still linking. Bits 0..3: row-crossing, static 1-frame,
   * forward wrap, reverse wrap+clamp; bit 4: all 4 instances in 1 instanced draw call. */
  const NOT_READY = 0x80000000;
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
