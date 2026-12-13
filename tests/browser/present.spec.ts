import { test, expect, type Page } from '@playwright/test';

type Hooks = { ready: boolean; programs_ready(): boolean; restore_frames(): number; present_probe(): number };

/* The probe returns 0 while the programs link (startup, restore); they link within a few frames. */
async function presentProbe(page: Page): Promise<number> {
  await page.waitForFunction(() => (window as unknown as { __nt: Hooks }).__nt.present_probe() !== 0);
  return page.evaluate(() => (window as unknown as { __nt: Hooks }).__nt.present_probe());
}

test('copy and FXAA compile under WebGL 2, FXAA softens a slanted edge and keeps the rest, both survive a restore', async ({ page }) => {
  test.setTimeout(120_000);
  const errors: string[] = [];
  page.on('pageerror', error => errors.push(error.message));
  await page.goto('/');
  await page.waitForFunction(() => {
    const hooks = (window as unknown as { __nt?: Hooks }).__nt;
    return hooks?.ready && hooks.programs_ready();
  });
  // 1 the copy is exact, 2 edge pixels blended, 4 pixels away from the edge and every alpha unchanged.
  expect(await presentProbe(page)).toBe(7);

  await page.evaluate(() => {
    const gl = document.querySelector('canvas')!.getContext('webgl2')!;
    const extension = gl.getExtension('WEBGL_lose_context')!;
    extension.loseContext();
    setTimeout(() => extension.restoreContext(), 100);
  });
  await page.waitForFunction(() => {
    const hooks = (window as unknown as { __nt: Hooks }).__nt;
    return hooks.restore_frames() > 0 && hooks.programs_ready();
  });
  expect(await presentProbe(page)).toBe(7);
  expect(errors).toEqual([]);
});
