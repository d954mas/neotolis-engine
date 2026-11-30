import { expect, test } from '@playwright/test';

test('mouselook has the same turn at DPR 1 and 2 and stops on Escape', async ({ browser, baseURL }) => {
  let firstTurn: string | undefined;
  for (const dpr of [1, 2]) {
    // Equal framebuffer sizes let us compare the rendered room directly.
    const page = await browser.newPage({ baseURL, deviceScaleFactor: dpr, viewport: { width: 800 / dpr, height: 600 / dpr } });
    try {
      await page.goto('/ui_3d_demo/index.html', { waitUntil: 'networkidle' });
      const scene = () => page.evaluate(() => new Promise<string>(resolve => requestAnimationFrame(() => {
        const patch = document.createElement('canvas');
        patch.width = 240;
        patch.height = 184;
        patch.getContext('2d')!.drawImage(document.querySelector('canvas')!, 280, 200, 240, 184, 0, 0, 240, 184);
        resolve(patch.toDataURL());
      })));
      // The game asks for the lock in its frame; the browser grants it at the release, the next gesture.
      const capture = async () => {
        await page.mouse.move(80, 70);
        await page.mouse.down({ button: 'right' });
        await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
        await page.mouse.up({ button: 'right' });
        await page.waitForFunction(() => document.pointerLockElement === document.querySelector('canvas'));
      };
      await capture();
      await page.keyboard.press('4'); // Freeze the rotating object.
      await page.keyboard.press('r'); // Reset any motion the browser sent while acquiring the lock.
      const before = await scene();
      await page.evaluate(() => document.querySelector('canvas')!.dispatchEvent(new PointerEvent('pointermove', {
        pointerType: 'mouse', pointerId: 1, movementX: 32, movementY: -14, bubbles: true,
      })));
      const turned = await scene();
      expect(turned !== before).toBe(true);
      if (firstTurn) expect(turned === firstTurn).toBe(true);
      firstTurn = turned;

      await page.keyboard.press('Escape');
      await page.waitForFunction(() => !document.pointerLockElement);
      await page.mouse.move(150, 120);
      expect((await scene()) === turned).toBe(true);
      await capture();
    } finally {
      await page.close();
    }
  }
});
