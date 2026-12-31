// Writes examples/<name>/site_promo/{cover.webp,preview.mp4} from the published examples.
// Usage: node scripts/capture_previews.mjs [name...]   (SITE_URL overrides the source site)
// A name without a recipe below is captured as it runs by itself.
// Needs ffmpeg on PATH and Playwright installed in tests/browser.
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import { createRequire } from 'node:module';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('../../', import.meta.url));
const { chromium } = createRequire(path.join(root, 'tests/browser/'))('playwright');
const site = process.env.SITE_URL ?? 'https://neotolis-engine.dev';
const CLIP_MS = 6000;
const FPS = 30;

async function dragTo(page, [x0, y0], [x1, y1], ms = 300) {
  await page.mouse.move(x0, y0);
  await page.mouse.down();
  const start = Date.now();
  for (let t = 0; t < 1;) {
    await page.waitForTimeout(8);
    t = Math.min(1, (Date.now() - start) / ms);
    await page.mouse.move(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t);
  }
  await page.mouse.up();
  await page.waitForTimeout(60); // the example polls once a frame and must see the release before the next drag
}

const drag = (page, dx, dy, ms) => dragTo(page, [640 - dx / 2, 400 - dy / 2], [640 + dx / 2, 400 + dy / 2], ms);

// Turns the camera one way and back, so the clip loops without a jump.
async function sway(page, dx) {
  await drag(page, dx, 0, 2800);
  await drag(page, -dx, 0, 2800);
}

// A pad in slot 0 whose sticks circle and whose buttons go down one after another.
function fakeGamepad() {
  navigator.getGamepads = () => {
    const t = performance.now() / 1000;
    const buttons = Array.from({ length: 17 }, (_, i) => {
      const pressed = Math.floor(t * 4) % 16 === i || (i === 0 && t % 1 < 0.6);
      const value = i === 6 || i === 7 ? 0.5 + 0.5 * Math.sin(t * 3 + i) : Number(pressed);
      return { pressed: value > 0.5, touched: value > 0, value };
    });
    const axes = [Math.cos(t * 3), Math.sin(t * 3), Math.cos(t * 2) * 0.7, -Math.sin(t * 2) * 0.7];
    return [{ id: 'Xbox Wireless Controller', index: 0, connected: true, mapping: 'standard', timestamp: performance.now(), buttons, axes }, null, null, null];
  };
}

// setup runs before the clip, play during it; cover is the time of the still in seconds;
// crop is the [x, y, width] of the 16:9 part of the 1280x720 frame that is kept.
const EXAMPLES = {
  asteroids: { load: 12000, crop: [80, 90, 1120], play: (p) => drag(p, 400, 0, 5600) },
  sponza: {
    load: 20000,
    setup: async (p) => { for (let i = 0; i < 6; i++) await drag(p, 600, 0, 400); },
    play: (p) => sway(p, 90),
    cover: 0,
  },
  skeletal_showcase: {
    load: 5000,
    crop: [240, 250, 800],
    setup: async (p) => {
      await p.mouse.click(533, 41);
      await p.waitForTimeout(600);
      await p.mouse.click(470, 229);
      await p.waitForTimeout(2500);
      await p.mouse.click(759, 41);
      await p.mouse.move(640, 450);
      for (let i = 0; i < 8; i++) {
        await p.mouse.wheel(0, 100);
        await p.waitForTimeout(80);
      }
    },
    play: (p) => drag(p, 300, 0, 5600),
  },
  bunnymark: {
    crop: [220, 60, 1060],
    setup: async (p) => { for (let i = 0; i < 6; i++) await p.mouse.click(700, 400); await p.waitForTimeout(4000); },
  },
  ui_showcase: { setup: (p) => p.mouse.click(117, 595) },
  text: { load: 12000, play: (p) => sway(p, 70), cover: 0 },
  ui_3d_demo: { crop: [366, 0, 530], cover: 0 },
  bench_shapes: { play: (p) => drag(p, 360, 0, 5600) },
  aa_showcase: {
    crop: [18, 6, 820],
    setup: (p) => dragTo(p, [768, 57], [480, 57]),
    play: async (p) => {
      for (const x of [158, 242, 326, 410, 75]) {
        await p.waitForTimeout(1000);
        await p.mouse.click(x, 44);
      }
    },
  },
  rtt_showcase: {},
  gamepad_showcase: { init: fakeGamepad },
  atlas: { load: 6000, crop: [260, 135, 760] },
  slice9_demo: {},
  spinning_cube: {
    load: 3000,
    setup: (p) => p.focus('canvas'),
    play: async (p) => {
      for (let i = 0; i < 6; i++) {
        await p.keyboard.press('d', { delay: 80 });
        await p.waitForTimeout(820);
      }
    },
  },
  textured_quad: {},
};

const names = process.argv.length > 2 ? process.argv.slice(2) : Object.keys(EXAMPLES);
const browser = await chromium.launch({ channel: 'chromium', args: ['--enable-gpu', '--ignore-gpu-blocklist'] });

for (const name of names) {
  const { load = 4000, init, setup, play, cover = 1, crop: [x, y, width] = [0, 0, 1280] } = EXAMPLES[name] ?? {};
  const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
  if (init) await page.addInitScript(init);
  const response = await page.goto(`${site}/wasm/${name}/`);
  if (!response.ok()) throw new Error(`${response.url()}: ${response.status()}`);
  await page.waitForTimeout(load);
  await setup?.(page);
  await page.waitForTimeout(500);

  // Frames are kept in memory and encoded after the clip: an encoder running beside the example drops frames.
  const clip = page.evaluate(async ({ ms, fps, x, y, width }) => {
    const [track] = document.querySelector('canvas').captureStream().getVideoTracks();
    const reader = new MediaStreamTrackProcessor({ track }).readable.getReader();
    const options = { resizeWidth: 640, resizeHeight: 360, resizeQuality: 'high' };
    window.frames_ = [];
    setTimeout(() => track.stop(), ms);
    for (let first; ;) {
      const { value: frame, done } = await reader.read();
      if (done) break;
      first ??= frame.timestamp;
      const index = Math.floor(((frame.timestamp - first) * fps) / 1e6);
      if (!window.frames_[index]) window.frames_[index] = createImageBitmap(frame, x, y, width, (width * 9) / 16, options);
      await window.frames_[index];
      frame.close();
    }
    return window.frames_.length;
  }, { ms: CLIP_MS, fps: FPS, x, y, width });
  await play?.(page);
  const count = await clip;
  const pngs = await page.evaluate(async () => {
    const canvas = new OffscreenCanvas(640, 360);
    const context = canvas.getContext('2d');
    const out = [];
    for (const bitmap of window.frames_) {
      if (bitmap) context.drawImage(await bitmap, 0, 0);
      const bytes = new Uint8Array(await (await canvas.convertToBlob()).arrayBuffer());
      let text = '';
      for (let i = 0; i < bytes.length; i += 32768) text += String.fromCharCode(...bytes.subarray(i, i + 32768));
      out.push(btoa(text));
    }
    return out;
  });
  await page.close();

  const out = path.join(root, 'examples', name, 'site_promo');
  const ffmpeg = (input, ...args) => execFileSync('ffmpeg', ['-v', 'error', '-y', '-f', 'image2pipe', '-framerate', String(FPS), '-i', '-', ...args],
    { input, stdio: ['pipe', 'inherit', 'inherit'] });
  const images = pngs.map((png) => Buffer.from(png, 'base64'));
  ffmpeg(Buffer.concat(images), '-c:v', 'libx264', '-preset', 'veryslow', '-crf', '28', '-maxrate', '900k', '-bufsize', '1800k', '-pix_fmt', 'yuv420p', '-movflags', '+faststart',
    path.join(out, 'preview.mp4'));
  ffmpeg(images[Math.min(Math.round(cover * FPS), count - 1)], '-frames:v', '1', '-quality', '82', path.join(out, 'cover.webp'));
  console.log(name, ...['preview.mp4', 'cover.webp'].map((f) => `${f} ${Math.round(fs.statSync(path.join(out, f)).size / 1024)} KB`));
}
await browser.close();
