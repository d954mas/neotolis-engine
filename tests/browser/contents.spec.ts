import { test, expect, type Page } from '@playwright/test';

type ContentsHooks = {
  ready: boolean;
  programs_ready(): boolean;
  contents_probe?: () => number;
  contents_value(index: number): number;
  contents_lost_probe?: () => number;
  contents_budget_probe?: () => number;
  contents_array_probe?: () => number;
};

/* Result slots of contents_probe.c: 1 = CAPTURED with exactly the expected bytes, -status otherwise
 * (-3 UNSUPPORTED), at most -100 for a missing record or other bytes (see the probe), 0 = the case did not run;
 * same_pixels: 1 equal, -1 different. */
const SLOT = {
  rgba8_levels: 0, rgb8: 1, rg8: 2, r8: 3, srgb8_alpha8: 4, rg16ui: 5, rgba16f: 6, srgb8: 7, compressed: 8,
  depth_pass_end: 9, half_pass_end: 10, vertex_buffer: 11, index_buffer: 12, window_pass_end: 13, same_pixels: 14, rgba8_pass_end: 15,
  window_depth_pass_end: 16, window_alpha_bits: 17, window_depth_bits: 18, window_samples: 19,
};
const UNSUPPORTED = -3;
const NOT_READY = 0x80000000;
const NO_CAPTURE = 0x40000000;

/* Loads the app and polls the probe until its programs link; skips a build without capture. Page errors land in errors. */
async function runProbe(page: Page, name: 'contents_probe' | 'contents_lost_probe' | 'contents_budget_probe' | 'contents_array_probe', errors: string[]): Promise<number> {
  page.on('pageerror', error => errors.push(error.message));
  await page.goto('/');
  await page.waitForFunction(() => {
    const hooks = (window as unknown as { __nt?: ContentsHooks }).__nt;
    return hooks?.ready && hooks.programs_ready();
  });
  const probe = () =>
    page.evaluate(n => {
      const fn = (window as unknown as { __nt?: ContentsHooks }).__nt?.[n];
      return fn ? fn() >>> 0 : -1;
    }, name);
  let result = NOT_READY;
  await expect.poll(async () => (result = await probe())).not.toBe(NOT_READY);
  test.skip(result === NO_CAPTURE, 'a build without capture records no contents');
  return result;
}

test('replay-frame contents narrow WebGL2 reads exactly and leave the next frame unchanged', async ({ page }) => {
  test.setTimeout(120_000);
  const errors: string[] = [];
  const sampled = await runProbe(page, 'contents_probe', errors);
  expect(sampled).toBeGreaterThanOrEqual(8); /* -1: the probe hook is missing */
  const v = await page.evaluate(count => {
    const hooks = (window as unknown as { __nt: ContentsHooks }).__nt;
    return Array.from({ length: count }, (_, i) => hooks.contents_value(i));
  }, 20);
  const floatTargets = v[SLOT.half_pass_end] !== 0;
  expect.soft(v[SLOT.rgba8_levels], 'RGBA8, four levels').toBe(1);
  expect.soft(v[SLOT.rgb8], 'RGB8 narrowed from RGBA').toBe(1);
  expect.soft(v[SLOT.rg8], 'RG8 narrowed from RGBA').toBe(1);
  expect.soft(v[SLOT.r8], 'R8 narrowed from RGBA').toBe(1);
  expect.soft(v[SLOT.srgb8_alpha8], 'SRGB8_ALPHA8 stored bytes, not decoded').toBe(1);
  expect.soft(v[SLOT.rg16ui], 'RG16UI narrowed from RGBA_INTEGER').toBe(1);
  expect.soft(v[SLOT.rgba16f], 'RGBA16F halves from FLOAT').toBe(floatTargets ? 1 : UNSUPPORTED);
  expect.soft(v[SLOT.srgb8], 'SRGB8 is not color-renderable').toBe(UNSUPPORTED);
  if (sampled > 8) {
    expect.soft(v[SLOT.compressed], 'compressed blocks are not readable').toBe(UNSUPPORTED);
  }
  expect.soft(v[SLOT.depth_pass_end], 'depth is not readable').toBe(UNSUPPORTED);
  expect.soft(v[SLOT.rgba8_pass_end], 'RGBA8 target at its pass end').toBe(1);
  if (floatTargets) {
    expect.soft(v[SLOT.half_pass_end], 'RGBA16F target: -0, largest finite, subnormal').toBe(1);
  }
  expect.soft(v[SLOT.vertex_buffer], 'vertex buffer').toBe(1);
  expect.soft(v[SLOT.index_buffer], 'index buffer').toBe(1);
  expect.soft(v[SLOT.window_pass_end], 'window color at its pass end').toBe(1);
  expect.soft(v[SLOT.window_depth_pass_end], 'window depth is not readable').toBe(UNSUPPORTED);
  const reported = await page.evaluate(() => {
    const gl = document.querySelector('canvas')!.getContext('webgl2')!; /* the app's context: a canvas has one */
    return [gl.getParameter(gl.ALPHA_BITS), gl.getParameter(gl.DEPTH_BITS), gl.getParameter(gl.SAMPLES)];
  });
  expect.soft([v[SLOT.window_alpha_bits], v[SLOT.window_depth_bits], v[SLOT.window_samples]], 'the snapshot names the window format the context reports').toEqual(reported);
  expect.soft(v[SLOT.same_pixels], 'the frame after a replay frame').toBe(1);
  expect(errors).toEqual([]);
});

test('a context lost before the replay frame executes reports LOST, not zeros', async ({ page }) => {
  test.setTimeout(60_000);
  const errors: string[] = [];
  const result = await runProbe(page, 'contents_lost_probe', errors);
  const LOST = 5;
  expect(result & 0xff, 'the sampled texture').toBe(LOST);
  expect(result >>> 8, 'the window at its pass end').toBe(LOST);
  expect(errors).toEqual([]);
});

test('a WebGL2 mip chain read needs room for the largest sum of a level offset and its read', async ({ page }) => {
  test.setTimeout(60_000);
  const errors: string[] = [];
  const result = await runProbe(page, 'contents_budget_probe', errors);
  expect(result & 0xff, 'RGB8 1024x1, 11 levels, room at least the need: CAPTURED with the uploaded bytes').toBe(1);
  expect(result >>> 8, 'room below the need: BUDGET').toBe(4);
  expect(errors).toEqual([]);
});

test('a 2D array takes a write per layer and level and samples through sampler2DArray', async ({ page }) => {
  test.setTimeout(60_000);
  const errors: string[] = [];
  const result = await runProbe(page, 'contents_array_probe', errors);
  expect(result, 'pixels that differ from the written layers and levels or from the generated mipmaps').toBe(0);
  expect(errors).toEqual([]);
});
