// Smoke test for the OnAir web build: opens the page in headless Chromium and checks that the app starts and draws.
// Usage: node smoke.mjs   (env: SMOKE_URL default http://127.0.0.1:8080/, SMOKE_OUT default ./smoke-out)
// Writes <SMOKE_OUT>/smoke.png and <SMOKE_OUT>/console.log. Exit 1 on abort text, page errors, console errors or no frames.
import { chromium } from 'playwright';
import { mkdir, writeFile } from 'node:fs/promises';
import { join } from 'node:path';

const URL_ = process.env.SMOKE_URL ?? 'http://127.0.0.1:8080/';
const OUT = process.env.SMOKE_OUT ?? 'smoke-out';
const START_TIMEOUT_MS = 90_000;   // whole run budget
const GRACE_MS = 30_000;           // app has this long to start before frames are judged
const FRAME_WINDOW_MS = 5_000;     // frames must advance by MIN_FRAMES within this window
const MIN_FRAMES = 3;
const ABORT_RE = /RuntimeError|Aborted|abort\(/;

const t0 = Date.now();
const elapsed = () => ((Date.now() - t0) / 1000).toFixed(1);
const log = [];
const pageErrors = [];
const consoleErrors = [];
const note = (line) => { const s = `[+${elapsed()}s] ${line}`; log.push(s); console.log(s); };

await mkdir(OUT, { recursive: true });
const browser = await chromium.launch({
  headless: true,
  args: ['--enable-unsafe-swiftshader', '--use-gl=angle', '--use-angle=swiftshader'],
});
let verdict = 'FAIL';
let reason = 'not run';
try {
  const context = await browser.newContext({ viewport: { width: 1280, height: 800 } });
  // rAF counter: proves the page's main loop is drawing, independent of what the app reports.
  await context.addInitScript(() => {
    window.__smokeFrames = 0;
    const tick = () => { window.__smokeFrames++; requestAnimationFrame(tick); };
    requestAnimationFrame(tick);
  });
  const page = await context.newPage();
  page.on('console', (m) => {
    const line = `console.${m.type()}: ${m.text()}`;
    note(line);
    if (m.type() === 'error') consoleErrors.push(line);
  });
  page.on('pageerror', (e) => {
    const line = `pageerror: ${e.message}`;
    note(line);
    pageErrors.push(line);
  });
  page.on('crash', () => note('page crashed'));

  note(`opening ${URL_}`);
  await page.goto(URL_, { waitUntil: 'load', timeout: START_TIMEOUT_MS });

  let framesAtWindow = null;
  let windowStart = 0;
  let ok = false;
  while (Date.now() - t0 < START_TIMEOUT_MS) {
    await page.waitForTimeout(1000);
    const st = await page.evaluate((abortSrc) => {
      const c = document.querySelector('canvas');
      return {
        isolated: window.crossOriginIsolated === true,
        canvas: c ? [c.width, c.height] : null,
        frames: window.__smokeFrames ?? 0,
        abort: new RegExp(abortSrc).test(document.body?.innerText ?? ''),
      };
    }, ABORT_RE.source).catch((e) => ({ error: String(e) }));
    if (st.error) { reason = `evaluate failed: ${st.error}`; break; }
    if (st.abort) { reason = 'abort text on the page'; break; }
    if (pageErrors.length) { reason = 'page error'; break; }
    if (consoleErrors.some((l) => ABORT_RE.test(l))) { reason = 'abort in console'; break; }
    if (!st.isolated) { reason = 'crossOriginIsolated is false'; break; }
    const elapsedMs = Date.now() - t0;
    if (elapsedMs >= GRACE_MS) {
      const drawing = st.canvas && st.canvas[0] > 0 && st.canvas[1] > 0;
      if (framesAtWindow === null) {
        framesAtWindow = st.frames;
        windowStart = Date.now();
      } else if (drawing && st.frames - framesAtWindow >= MIN_FRAMES) {
        ok = true;
        note(`frames advancing (${framesAtWindow} -> ${st.frames}), canvas ${st.canvas.join('x')}`);
        break;
      } else if (Date.now() - windowStart >= FRAME_WINDOW_MS) {
        // no progress in this window: restart the window and keep waiting until the run budget ends
        framesAtWindow = st.frames;
        windowStart = Date.now();
      }
    }
  }
  if (ok) {
    await page.waitForTimeout(1000);
    const bad = pageErrors.length + consoleErrors.length;
    if (bad) { verdict = 'FAIL'; reason = `${bad} error(s) logged`; }
    else { verdict = 'PASS'; reason = 'app started and drew frames'; }
  } else if (reason === 'not run') {
    reason = 'no frames within 90 s';
  }
  await page.screenshot({ path: join(OUT, 'smoke.png') }).catch((e) => note(`screenshot failed: ${e}`));
} catch (e) {
  reason = `exception: ${e?.message ?? e}`;
} finally {
  await browser.close().catch(() => {});
  note(`${verdict}: ${reason}`);
  await writeFile(join(OUT, 'console.log'), log.join('\n') + '\n');
}
process.exitCode = verdict === 'PASS' ? 0 : 1;
