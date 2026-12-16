import { test, expect, type Page } from '@playwright/test';

const HIDDEN = 6; // NT_CURSOR_HIDDEN
const GAME = 7; // NT_CURSOR_GAME

async function boot(page: Page) {
  await page.goto('/index.html');
  await page.waitForFunction(() => (window as any).__nt?.ready);
}

// Call a hook of tests/browser/app/main.c and read the canvas cursor. cursor_image(slot, seed) registers a
// 6x4 image, byte i = i * 37 + seed, hotspot (5, 3), shown 4 CSS pixels wide.
function call(page: Page, hook: string, ...args: number[]): Promise<string> {
  return page.evaluate(([name, values]) => {
    (window as any).__nt[name](...values);
    return document.querySelector('canvas')!.style.cursor;
  }, [hook, args] as const);
}

function blobUrl(css: string): string {
  return /url\("(blob:[^"]+)"\)/.exec(css)![1];
}

test('system shapes map to CSS and a repeated choice writes nothing', async ({ page }) => {
  await boot(page);
  const shown: string[] = [];
  for (let i = 1; i <= HIDDEN; i++) shown.push(await call(page, 'cursor', i));
  shown.push(await call(page, 'cursor', 0));
  expect(shown).toEqual(['pointer', 'crosshair', 'text', 'move', 'not-allowed', 'none', 'default']);

  const writes = await page.evaluate(async () => {
    const nt = (window as any).__nt;
    nt.cursor(1);
    const canvas = document.querySelector('canvas')!;
    const observer = new MutationObserver(() => {});
    observer.observe(canvas, { attributes: true, attributeFilter: ['style'] });
    for (let i = 0; i < 10; i++) nt.cursor(1);
    return observer.takeRecords().length;
  });
  expect(writes).toBe(0);
});

test('an image keeps its bytes, scale and hotspot, and a replacement drops the old one', async ({ page }) => {
  await boot(page);
  expect(await call(page, 'cursor_image', GAME + 15, 1)).toBe(''); // filling chooses nothing
  const css = await call(page, 'cursor', GAME + 15);
  expect(css).toContain('image-set(');
  expect(css).toMatch(/1\.5(x|dppx)/);
  expect(css).toMatch(/\) 3 2, default$/); // 5 / 1.5 and 3 / 1.5, rounded down

  const pixels = await page.evaluate(async (url) => {
    const blob = await (await fetch(url)).blob();
    const bitmap = await createImageBitmap(blob, { premultiplyAlpha: 'none', colorSpaceConversion: 'none' });
    const gl = document.createElement('canvas').getContext('webgl2')!;
    gl.bindTexture(gl.TEXTURE_2D, gl.createTexture());
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, bitmap);
    gl.bindFramebuffer(gl.FRAMEBUFFER, gl.createFramebuffer());
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, gl.getParameter(gl.TEXTURE_BINDING_2D), 0);
    const out = new Uint8Array(6 * 4 * 4);
    gl.readPixels(0, 0, 6, 4, gl.RGBA, gl.UNSIGNED_BYTE, out);
    return { width: bitmap.width, height: bitmap.height, out: [...out] };
  }, blobUrl(css));
  expect(pixels).toEqual({ width: 6, height: 4, out: Array.from({ length: 96 }, (_, i) => (i * 37 + 1) & 255) });

  const replaced = await call(page, 'cursor_image', GAME + 15, 2); // the shown slot
  expect(blobUrl(replaced)).not.toBe(blobUrl(css));
  const alive = (url: string) => page.evaluate((u) => fetch(u).then(() => true, () => false), url);
  expect(await alive(blobUrl(css))).toBe(false);
  expect(await alive(blobUrl(replaced))).toBe(true);
});

test('the first choice overrides the cursor the page gave the canvas', async ({ page }) => {
  await boot(page);
  expect(await call(page, 'cursor', 0)).toBe('default');
});

test('a replaced slot stays unseen while the cursor is hidden; a lock keeps the choice', async ({ page }) => {
  await boot(page);
  await call(page, 'cursor_image', GAME, 1);
  await call(page, 'cursor', GAME);
  expect(await call(page, 'cursor', HIDDEN)).toBe('none');
  expect(await call(page, 'cursor_image', GAME, 2)).toBe('none');
  await call(page, 'mouse_lock', 1);
  await page.waitForFunction(() => document.pointerLockElement);
  expect(await call(page, 'cursor', GAME)).toContain('image-set(');
  expect(await call(page, 'mouse_lock', 0)).toContain('image-set(');
});

test.describe('at devicePixelRatio 3', () => {
  test.use({ deviceScaleFactor: 3 });
  test('display_scale is not capped by max_dpr', async ({ page }) => {
    await boot(page);
    expect(await page.evaluate(() => (window as any).__nt.display_scale())).toBe(3);
  });
});
