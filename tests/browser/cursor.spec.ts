import { test, expect, type Page } from '@playwright/test';

// Window hooks of tests/browser/app/main.c. cursor_image registers a 6x4 image, byte i = i * 37 + seed,
// hotspot (5, 3), shown 4 CSS pixels wide.
type Hooks = {
  ready: boolean;
  cursor_mode(mode: number): void;
  cursor(cursor: number): void;
  cursor_image(cursor: number, seed: number): void;
  display_scale(): number;
};

const GAME = 6; // NT_CURSOR_GAME
const HIDDEN = 1;
const LOCKED = 2;

async function boot(page: Page) {
  await page.goto('/index.html');
  await page.waitForFunction(() => (window as any).__nt?.ready);
}

function run(page: Page, body: (nt: Hooks, arg: number) => void, arg = 0): Promise<string> {
  return page.evaluate(([source, value]) => {
    (0, eval)(`(${source})`)((window as any).__nt, value);
    return document.querySelector('canvas')!.style.cursor;
  }, [body.toString(), arg] as const);
}

function blobUrl(css: string): string {
  return /url\("(blob:[^"]+)"\)/.exec(css)![1];
}

test('system shapes map to CSS and a repeated choice writes nothing', async ({ page }) => {
  await boot(page);
  const shown: string[] = [];
  for (let i = 1; i < GAME; i++) shown.push(await run(page, (nt, n) => nt.cursor(n), i));
  shown.push(await run(page, (nt) => nt.cursor(0)));
  expect(shown).toEqual(['pointer', 'crosshair', 'text', 'move', 'not-allowed', 'default']);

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
  expect(await run(page, (nt, n) => nt.cursor_image(n, 1), GAME + 15)).toBe(''); // filling chooses nothing
  const css = await run(page, (nt, n) => nt.cursor(n), GAME + 15);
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

  const replaced = await run(page, (nt, n) => nt.cursor_image(n, 2), GAME + 15); // the shown slot
  expect(blobUrl(replaced)).not.toBe(blobUrl(css));
  const alive = (url: string) => page.evaluate((u) => fetch(u).then(() => true, () => false), url);
  expect(await alive(blobUrl(css))).toBe(false);
  expect(await alive(blobUrl(replaced))).toBe(true);
});

test('hidden mode hides every choice and gives it back; a lock keeps it', async ({ page }) => {
  await boot(page);
  await run(page, (nt, n) => nt.cursor_image(n, 1), GAME);
  expect(await run(page, (nt, mode) => nt.cursor_mode(mode), HIDDEN)).toBe('none');
  expect(await run(page, (nt, n) => nt.cursor(n), GAME)).toBe('none');
  expect(await run(page, (nt, n) => nt.cursor_image(n, 2), GAME)).toBe('none');
  const css = await run(page, (nt) => nt.cursor_mode(0));
  expect(css).toContain('image-set(');

  await run(page, (nt, mode) => nt.cursor_mode(mode), LOCKED);
  await page.waitForFunction(() => document.pointerLockElement);
  await run(page, (nt) => nt.cursor(2));
  await page.evaluate(() => document.exitPointerLock());
  await page.waitForFunction(() => !document.pointerLockElement);
  expect(await page.evaluate(() => document.querySelector('canvas')!.style.cursor)).toBe('crosshair');
});

test.describe('at devicePixelRatio 3', () => {
  test.use({ deviceScaleFactor: 3 });
  test('display_scale is not capped by max_dpr', async ({ page }) => {
    await boot(page);
    expect(await page.evaluate(() => (window as any).__nt.display_scale())).toBe(3);
  });
});
