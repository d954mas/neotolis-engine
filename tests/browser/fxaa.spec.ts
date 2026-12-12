import { test, expect, type Page } from '@playwright/test';

type Hooks = { ready: boolean; programs_ready(): boolean; restore_frames(): number; fxaa_probe(): number };

/* The probe returns 0 while the FXAA program links (startup, restore); it links within a few frames. */
async function fxaaProbe(page: Page): Promise<number> {
  await page.waitForFunction(() => (window as unknown as { __nt: Hooks }).__nt.fxaa_probe() !== 0);
  return page.evaluate(() => (window as unknown as { __nt: Hooks }).__nt.fxaa_probe());
}

test('FXAA compiles under WebGL 2, softens a slanted edge, keeps the rest, and survives a restore', async ({ page }) => {
  test.setTimeout(120_000);
  const errors: string[] = [];
  page.on('pageerror', error => errors.push(error.message));
  await page.goto('/');
  await page.waitForFunction(() => {
    const hooks = (window as unknown as { __nt?: Hooks }).__nt;
    return hooks?.ready && hooks.programs_ready();
  });
  // 1 drawn, 2 edge pixels blended, 4 pixels away from the edge and every alpha unchanged.
  expect(await fxaaProbe(page)).toBe(7);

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
  expect(await fxaaProbe(page)).toBe(7);
  expect(errors).toEqual([]);
});
