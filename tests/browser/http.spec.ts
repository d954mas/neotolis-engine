import { test, expect, type Page } from '@playwright/test';

// nt_http acceptance in a real Chromium (issue #384): the wasm build POSTs a binary body
// (with embedded NUL bytes) through nt_http_request_ex to the static server's /echo endpoint;
// the C side verifies the echoed body byte-exact. Also: response headers/status surfaced, and
// a non-2xx response completes as DONE with its status (not FAILED).
declare global {
  interface Window {
    __nt?: {
      ready: boolean;
      http_post_echo(): void;
      http_get_404(): void;
      http_get_slow_timeout(idle: boolean): void;
      http_get_slow(): void;
      http_get_drip(): void;
      http_state(): number; // nt_http_state_t: 3 = DONE, 4 = FAILED
      http_status(): number;
      http_total(): number;
      http_headers(): string;
      http_verify_echo(): number; // 1 exact, 0 mismatch, -1 not DONE
      http_free(): void;
      pack_open(status: number): void;
      pack_state(): number;
      pack_progress(wantTotal: number): number;
    };
  }
}

const DONE = 3;
const FAILED = 4;
const PACK_READY = 2; // nt_pack_state_t
const PACK_FAILED = 3;

test('http: POST body arrives verbatim, headers/status surface, 404 is DONE', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });

  // POST /echo: method + body + Content-Type + custom header through fetch()
  await page.evaluate(() => window.__nt!.http_post_echo());
  await expect
    .poll(() => page.evaluate(() => window.__nt!.http_state()), { timeout: 10_000 })
    .toBe(DONE);

  expect(await page.evaluate(() => window.__nt!.http_status())).toBe(200);
  const headers = await page.evaluate(() => window.__nt!.http_headers());
  // The server echoes what it received back into response headers (lowercased names on our side).
  expect(headers).toContain('x-echo-content-type: application/json');
  expect(headers).toContain('x-echo-x-nt-test: neotolis');
  // Byte-exact echo verified in C (memcmp against the sent buffer).
  expect(await page.evaluate(() => window.__nt!.http_verify_echo())).toBe(1);

  // Non-2xx: a full response is DONE with its status — the caller decides.
  await page.evaluate(() => window.__nt!.http_get_404());
  await expect
    .poll(() => page.evaluate(() => window.__nt!.http_state()), { timeout: 10_000 })
    .toBe(DONE);
  expect(await page.evaluate(() => window.__nt!.http_status())).toBe(404);
  await page.evaluate(() => window.__nt!.http_free());
});

test('http: idle timeout resets on body bytes', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  await page.evaluate(() => window.__nt!.http_get_drip());
  await expect.poll(() => page.evaluate(() => window.__nt!.http_state()), { timeout: 10_000 }).toBe(DONE);
  expect(await page.evaluate(() => window.__nt!.http_total())).toBe(6);
  await page.evaluate(() => window.__nt!.http_free());
});

// Requests seen by /pack-<status> since the last call.
const takePackAttempts = (page: Page) => page.evaluate(async () => await (await fetch('/pack-attempts')).json());
const packState = (page: Page) => page.evaluate(() => window.__nt!.pack_state());

test('resource: a pack answered with 503 twice loads on the third attempt', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  await takePackAttempts(page);
  await page.evaluate(() => window.__nt!.pack_open(503));
  await expect.poll(() => packState(page), { timeout: 10_000 }).toBe(PACK_READY);
  expect(await takePackAttempts(page)).toEqual({ '/pack-503': 3 });
  const size = await page.evaluate(async () => (await (await fetch('/assets/basis_fixture.ntpack')).arrayBuffer()).byteLength);
  expect(await page.evaluate(() => [window.__nt!.pack_progress(0), window.__nt!.pack_progress(1)])).toEqual([size, size]);
});

test('resource: a pack answered with 404 fails at once', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  await takePackAttempts(page);
  await page.evaluate(() => window.__nt!.pack_open(404));
  await expect.poll(() => packState(page), { timeout: 10_000 }).toBe(PACK_FAILED);
  expect(await takePackAttempts(page)).toEqual({ '/pack-404': 1 });
});

test('resource: a finished and a cancelled pack request both free their HTTP slot', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });
  for (let i = 0; i < 9; i++) { // one more than NT_HTTP_MAX_REQUESTS
    await page.evaluate(() => {
      window.__nt!.pack_open(200);
      window.__nt!.pack_open(200); // unloads the first one while it is in flight
    });
    await expect.poll(() => packState(page), { timeout: 10_000 }).toBe(PACK_READY);
  }
});

test('http: timeout aborts to FAILED; free mid-download cancels and the slot is reusable', async ({ page }) => {
  await page.goto('/index.html');
  await page.waitForFunction(() => window.__nt?.ready === true, null, { timeout: 30_000 });

  // /slow stalls for 5 s: timeout_ms=300 goes through the AbortController, idle_timeout_ms=300 through nt_http_update.
  for (const idle of [false, true]) {
    await page.evaluate((i) => window.__nt!.http_get_slow_timeout(i), idle);
    await expect
      .poll(() => page.evaluate(() => window.__nt!.http_state()), { timeout: 4_000 })
      .toBe(FAILED);
    await page.evaluate(() => window.__nt!.http_free());
  }

  // /slow sends its headers (Content-Length: 2) at once and stalls the body: once the headers
  // reached C as the progress total, the status still stays 0 until completion.
  await page.evaluate(() => window.__nt!.http_get_slow());
  await expect
    .poll(() => page.evaluate(() => window.__nt!.http_total()), { timeout: 10_000 })
    .toBe(2);
  expect(await page.evaluate(() => window.__nt!.http_state())).toBeLessThan(DONE);
  expect(await page.evaluate(() => window.__nt!.http_status())).toBe(0);

  // Free mid-flight and let frames pass: the frame pump must skip the freed slot.
  await page.evaluate(() => window.__nt!.http_free());
  await page.evaluate(() => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r))));

  // Cancel and reuse the slot at once: the aborted fetch's late handlers must not touch the new request.
  await page.evaluate(() => {
    window.__nt!.http_get_slow();
    window.__nt!.http_free();
    window.__nt!.http_post_echo();
  });
  await expect
    .poll(() => page.evaluate(() => window.__nt!.http_state()), { timeout: 10_000 })
    .toBe(DONE);
  expect(await page.evaluate(() => window.__nt!.http_verify_echo())).toBe(1);
});
