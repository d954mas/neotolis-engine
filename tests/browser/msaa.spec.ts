import { test, expect } from '@playwright/test';

type Hooks = { ready: boolean; programs_ready(): boolean; msaa_probe(samples: number): number; restore_frames(): number };
type Probe = { active: boolean; calls: { name: string; target: number }[]; errors: number[] };

test('passes resolve or copy color, an R8 mask and depth whole, invalidate the read framebuffer after the blit, and survive a restore', async ({ page }) => {
  test.setTimeout(120_000);
  const errors: string[] = [];
  page.on('pageerror', error => errors.push(error.message));
  await page.addInitScript(() => {
    const probe: Probe = { active: false, calls: [], errors: [] };
    (window as unknown as { msaaProbe: Probe }).msaaProbe = probe;
    const proto = WebGL2RenderingContext.prototype;
    for (const name of ['blitFramebuffer', 'invalidateFramebuffer'] as const) {
      const original = proto[name] as (...args: unknown[]) => unknown;
      (proto as unknown as Record<string, unknown>)[name] = function (this: WebGL2RenderingContext, ...args: unknown[]) {
        const result = original.apply(this, args);
        if (probe.active) {
          probe.calls.push({ name, target: name === 'invalidateFramebuffer' ? (args[0] as number) : 0 });
          const error = this.getError();
          if (error !== this.NO_ERROR) probe.errors.push(error);
        }
        return result;
      };
    }
  });
  await page.goto('/');
  await page.waitForFunction(() => {
    const hooks = (window as unknown as { __nt?: Hooks }).__nt;
    return hooks?.ready && hooks.programs_ready();
  });
  // The same passes with and without multisampling, then with it again after a restore.
  for (const [cycle, samples] of [4, 1, 4].entries()) {
    const run = await page.evaluate(samples => {
      const hooks = (window as unknown as { __nt: Hooks }).__nt;
      const probe = (window as unknown as { msaaProbe: Probe }).msaaProbe;
      probe.calls = [];
      probe.errors = [];
      probe.active = true;
      const result = hooks.msaa_probe(samples);
      probe.active = false;
      return { result, calls: probe.calls, errors: probe.errors };
    }, samples);
    // Every WebGL 2 device supports 4x for RGBA8, R8 and DEPTH24 (MAX_SAMPLES >= 4); bits 8 and 16 need partial edge coverage with 4x only.
    expect(run.result).toBe(31);
    expect(run.errors).toEqual([]);
    // Each resolve is a blit followed directly by an invalidate of the read framebuffer (the ANGLE Vulkan fast path);
    // the depth prepass, second here, keeps its samples for the mask and color passes.
    const READ_FRAMEBUFFER = 0x8ca8;
    expect(run.calls).toEqual([
      { name: 'blitFramebuffer', target: 0 }, { name: 'invalidateFramebuffer', target: READ_FRAMEBUFFER },
      { name: 'blitFramebuffer', target: 0 },
      { name: 'blitFramebuffer', target: 0 }, { name: 'invalidateFramebuffer', target: READ_FRAMEBUFFER },
      { name: 'blitFramebuffer', target: 0 }, { name: 'invalidateFramebuffer', target: READ_FRAMEBUFFER },
    ]);
    if (cycle === 1) {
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
    }
  }
  expect(errors).toEqual([]);
});
