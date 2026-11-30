#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// OnAir Web end to end through REAL Cloudflare: onair-server (test signal) shares through a deployed relay, lists itself on a deployed directory,
// and a headless browser opens the directory page, clicks Listen and gets a waterfall and audio. It fails if any hop is broken.
//   node tests/web/web_staging_e2e.mjs <onair-server>
// Environment (defaults: the staging Workers on workers.dev, which need no token: the test only reads and signs with a throw-away key):
//   ONAIR_E2E_RELAY       wss://.../relay/v1/host
//   ONAIR_E2E_DIRECTORY   https://... (the directory's address)
//   ONAIR_E2E_PLAYWRIGHT  a playwright or playwright-core module (default: require('playwright'))
//   ONAIR_E2E_CHANNEL     a browser channel (e.g. chrome); empty: Playwright's own Chromium
//   ONAIR_E2E_SHOT        where to write a screenshot of the directory page with the test receiver
// The server's settings are the ones Share on web writes (app/webshare/webshare_core.cpp buildServerConf): app_home=0, app_public=1, app_public_tune=0.
import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
const SERVER = path.resolve(process.argv[2] || 'build/onair-server');
const RELAY = process.env.ONAIR_E2E_RELAY || 'wss://onair-relay-staging.kristijonasvr.workers.dev/relay/v1/host';
const DIRECTORY = (process.env.ONAIR_E2E_DIRECTORY || 'https://onair-directory-staging.kristijonasvr.workers.dev').replace(/\/+$/, '');
if (!fs.existsSync(SERVER)) { console.log('FAIL: no onair-server at ' + SERVER); process.exit(1); }
const { chromium } = require(process.env.ONAIR_E2E_PLAYWRIGHT || 'playwright');

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
let fails = 0;
const check = (ok, what) => { console.log((ok ? 'PASS: ' : 'FAIL: ') + what); if (!ok) fails++; return ok; };
const T = fs.mkdtempSync(path.join(os.tmpdir(), 'onair-stg-'));
const NAME = 'OnAir e2e ' + crypto.randomBytes(3).toString('hex');
const env = { ...process.env, DECT2_DATA_DIR: T + '/data', HOME: T };
const procs = [];
const until = async (fn, ms, step = 500) => { const t = Date.now(); while (Date.now() - t < ms) { const v = await fn(); if (v) return v; await sleep(step); } return null; };
const getJson = async (u) => { try { const r = await fetch(u, { headers: { 'cache-control': 'no-cache' } }); return r.ok ? await r.json() : null; } catch { return null; } };

// the settings Share on web writes for the default link (relay first), plus the test signal
const ports = { web: await freePort(), api: await freePort() };
const conf = `web=1\nweb_port=${ports.web}\nweb_bind=127.0.0.1\nweb_name=${NAME}\nport=${ports.api}\nlan=0\nweb_trust_proxy=1\nweb_relay=1\nweb_relay_url=${RELAY}\n` +
  `app_home=0\napp_public=1\napp_public_tune=0\napp_public_max=8\nweb_directory_key=${T}/web_directory.key\n` +
  `device=test\nmode=fm\nfreq_mhz=100\nrate_msps=2.4\nautostart=1\nweb_max_users=8\nweb_max_per_ip=8\nweb_spectrum=1\nweb_auth=open\nweb_demods=am,nfm,wfm,usb,lsb,cw\n`;
const dirConf = (url, ack) => `web=1\nweb_port=${ports.web}\nweb_name=${NAME}\nweb_max_users=8\nweb_public_url=${url}\nweb_directory=1\nweb_directory_url=${DIRECTORY}\n` +
  `web_directory_key=${T}/web_directory.key\nweb_directory_freq=98.8-101.2\nweb_directory_radio=Test signal\nweb_directory_desc=OnAir staging end-to-end test\nweb_directory_reach=0\nweb_directory_ack=${ack}\n`;

function startServer(tag) {
  fs.writeFileSync(T + '/server.conf', conf);
  try { fs.rmSync(T + '/web_relay_status.json'); } catch { /* first run */ }
  const log = fs.openSync(`${T}/server-${tag}.log`, 'w');
  const p = spawn(SERVER, ['--config', T + '/server.conf'], { stdio: ['ignore', log, log], env });
  procs.push(p);
  return p;
}
async function relayUrl() {
  const st = await until(() => { try { const j = JSON.parse(fs.readFileSync(T + '/web_relay_status.json', 'utf8')); return j.state === 'online' && j.url ? j : null; } catch { return null; } }, 40000);
  return st ? st.url : '';
}
const stop = async (p) => { if (p.exitCode === null) { p.kill('SIGTERM'); await until(() => p.exitCode !== null, 8000, 100); if (p.exitCode === null) p.kill('SIGKILL'); } };

let server = startServer('a'), dirRun = null, browser = null, url = '';
try {
  // ---- hop 1: the host link to the relay
  url = await relayUrl();
  if (!check(!!url, 'the server is online at the relay: ' + url)) throw new Error('relay');
  const info = await until(() => getJson(url + 'web/v1/info'), 20000, 1000);
  check(info && info.name === NAME && typeof info.proto === 'number', 'the public address answers through the relay (/web/v1/info)');
  const home = await fetch(url).then(async (r) => ({ s: r.status, t: await r.text() })).catch(() => ({ s: 0, t: '' }));
  check(home.s === 200 && home.t.includes('id="audioBtn"'), 'the public address serves the listener page at "/" (no redirect to a login)');
  const pub = await getJson(url + 'app/v1/info');
  check(!!pub && pub.role === 'viewer' && pub.public === true && pub.publicTune === false, 'the browser app lets internet visitors watch without a password' + (pub ? ' (' + JSON.stringify({ role: pub.role, public: pub.public }) + ')' : ''));

  // ---- hop 2: stable address (B4): the same installation gets the same address after a restart
  await stop(server);
  server = startServer('b');
  const url2 = await relayUrl();
  check(url2 === url, 'the relay address is the same after a restart (' + url2 + ')');

  // ---- hop 3: the listing, as Share on web does it in the same click: preview, confirm, heartbeat
  fs.writeFileSync(T + '/dir.conf', dirConf(url, ''));
  const pv = spawnSync(SERVER, ['--config', T + '/dir.conf', '--directory-preview'], { encoding: 'utf8', timeout: 30000, env });
  const ack = /^ack=(\S+)/.exec(pv.stdout || '');
  check(!!ack, 'the directory preview gives the confirmation code');
  fs.writeFileSync(T + '/dir.conf', dirConf(url, ack ? ack[1] : ''));
  dirRun = spawn(SERVER, ['--config', T + '/dir.conf', '--directory-run'], { stdio: ['ignore', fs.openSync(T + '/dir.log', 'w'), fs.openSync(T + '/dir.err', 'w')], env });
  procs.push(dirRun);
  const listed = await until(async () => { const j = await getJson(DIRECTORY + '/api/v1/servers?q=' + encodeURIComponent(NAME)); return j && (j.servers || []).find((s) => s.url === url); }, 60000, 2000);
  if (!check(!!listed, 'the directory lists the test receiver with its relay address')) { console.log(fs.readFileSync(T + '/dir.log', 'utf8').slice(-600)); throw new Error('listing'); }
  console.log('DIRECTORY_JSON: ' + JSON.stringify({ id: listed.id, name: listed.name, url: listed.url, users: listed.users, capacity: listed.capacity, freq: listed.freq }));

  // ---- hop 4: a real browser: the directory page, Listen, waterfall and audio
  browser = await chromium.launch({ headless: true, channel: process.env.ONAIR_E2E_CHANNEL || undefined, args: ['--mute-audio', '--autoplay-policy=no-user-gesture-required'] });
  const ctx = await browser.newContext({ viewport: { width: 1280, height: 860 } });
  // counters with no change to the page: binary spectrum frames (type 0x10) on the WebSocket, PCM handed to the audio worklet (and its RMS)
  await ctx.addInitScript(() => {
    const E = (window.__e2e = { spec: 0, audioFrames: 0, pcm: 0, sumSq: 0 });
    const W = window.WebSocket;
    window.WebSocket = class extends W {
      constructor(...a) {
        super(...a);
        this.addEventListener('message', (ev) => {
          const d = ev.data;
          const first = (b) => { const u = new Uint8Array(b, 0, 1); if (u[0] === 0x10) E.spec++; else if (u[0] === 0x20) E.audioFrames++; };
          if (d instanceof ArrayBuffer && d.byteLength) first(d);
          else if (d instanceof Blob && d.size) d.slice(0, 1).arrayBuffer().then(first);
        });
      }
    };
    const pm = MessagePort.prototype.postMessage;
    MessagePort.prototype.postMessage = function (m, ...r) {
      if (m && m.pcm instanceof Float32Array) { for (let i = 0; i < m.pcm.length; i++) E.sumSq += m.pcm[i] * m.pcm[i]; E.pcm += m.pcm.length; }
      return pm.call(this, m, ...r);
    };
  });
  const cspErrors = [];
  const page = await ctx.newPage();
  page.on('console', (m) => { if (m.type() === 'error' && /Content Security Policy|Refused to/i.test(m.text())) cspErrors.push(m.text()); });
  await page.goto(DIRECTORY + '/', { waitUntil: 'domcontentloaded' });
  const link = page.locator(`a.listen[href="${url}"]`).first();
  const seen = await link.waitFor({ state: 'visible', timeout: 30000 }).then(() => true).catch(() => false);
  check(seen, 'browser: the directory page shows the test receiver with a Listen link');
  await page.locator('#tools input').first().press('Enter').catch(() => {});
  await sleep(500);
  check(page.url().replace(/\/$/, '') === DIRECTORY, 'browser: Enter in the search box does not reload the directory page');
  if (process.env.ONAIR_E2E_SHOT) { await page.screenshot({ path: process.env.ONAIR_E2E_SHOT, fullPage: false }); console.log('SCREENSHOT: ' + process.env.ONAIR_E2E_SHOT); }
  check(cspErrors.length === 0, 'browser: no CSP errors on the directory page' + (cspErrors.length ? ': ' + cspErrors[0].slice(0, 200) : ''));
  if (!seen) throw new Error('directory page');
  const [rx] = await Promise.all([ctx.waitForEvent('page', { timeout: 15000 }), link.click()]);
  const rxCsp = [];
  rx.on('console', (m) => { if (m.type() === 'error' && /Content Security Policy/i.test(m.text())) rxCsp.push(m.text()); });
  await rx.waitForURL((u) => u.href.startsWith(url), { timeout: 20000 }).catch(() => {});
  check(rx.url().startsWith(url), 'browser: Listen opens the receiver at its relay address (' + rx.url() + ')');
  const appUp = await rx.locator('#app').waitFor({ state: 'visible', timeout: 30000 }).then(() => true).catch(() => false);
  check(appUp && !(await rx.locator('#login').isVisible()), 'browser: the receiver page opens without a login');
  const ok = rx.locator('#noticeOk');
  if (await ok.isVisible().catch(() => false)) await ok.click();
  await rx.locator('#audioBtn').click();
  await sleep(6000);
  const e = await rx.evaluate(() => window.__e2e);
  const rms = e.pcm ? Math.sqrt(e.sumSq / e.pcm) : 0;
  check(e.spec > 10, `browser: waterfall frames arrive (${e.spec} in 6 s)`);
  check(e.audioFrames > 10 && e.pcm > 8000, `browser: audio frames arrive (${e.audioFrames} frames, ${e.pcm} samples to the player)`);
  check(rms > 1e-4, `browser: the audio is not silent (RMS ${rms.toExponential(2)})`);
  const colours = await rx.evaluate(() => {
    const c = document.getElementById('wf'); if (!c || !c.width || !c.height) return 0;
    const d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data, set = new Set();
    for (let i = 0; i < d.length && set.size < 64; i += 4 * 97) set.add((d[i] << 16) | (d[i + 1] << 8) | d[i + 2]);
    return set.size;
  });
  check(colours > 4, `browser: the waterfall is drawn (${colours} distinct colours)`);
  const f0 = await rx.locator('#freq').getAttribute('aria-valuenow');
  const box = await rx.locator('#wf').boundingBox();
  if (box) await rx.mouse.click(box.x + box.width * 0.3, box.y + box.height * 0.5);
  const f1 = await until(async () => { const v = await rx.locator('#freq').getAttribute('aria-valuenow'); return v !== f0 ? v : null; }, 5000, 200);
  check(!!f1, `browser: a click on the waterfall tunes the listener's own channel (${f0} -> ${f1})`);
  check(rxCsp.length === 0, 'browser: no CSP errors on the receiver page' + (rxCsp.length ? ': ' + rxCsp[0].slice(0, 200) : ''));
} catch (err) {
  check(false, 'stopped early: ' + err.message);
} finally {
  if (browser) await browser.close().catch(() => {});
  // ---- teardown: a signed delete, the server stops, the row goes
  if (dirRun) await stop(dirRun);
  if (url) {
    const rm = spawnSync(SERVER, ['--config', T + '/dir.conf', '--directory-remove'], { encoding: 'utf8', timeout: 60000, env });
    const rmOut = (rm.stdout || '') + (rm.stderr || '') + ` [exit ${rm.status}${rm.signal ? ' ' + rm.signal : ''}]`;
    // what the program says is checked by tests/server/test_web_directory.cpp (4.8 and older misread HTTP/2 answers); here the hop counts: the row must go
    console.log('INFO: --directory-remove said: ' + rmOut.trim().split('\n').pop());
    const gone = await until(async () => { const j = await getJson(DIRECTORY + '/api/v1/servers?q=' + encodeURIComponent(NAME)); return j && !(j.servers || []).some((s) => s.url === url); }, 60000, 2000);
    check(!!gone, 'teardown: the signed delete removes the row from the directory');
  }
  for (const p of procs) await stop(p);
  if (fails) for (const f of fs.readdirSync(T).filter((n) => n.endsWith('.log'))) console.log('--- ' + f + '\n' + fs.readFileSync(path.join(T, f), 'utf8').slice(-1200));
  fs.rmSync(T, { recursive: true, force: true });
  console.log(fails ? `STAGING E2E FAILED (${fails})` : 'STAGING E2E PASSED');
  process.exit(fails ? 1 : 0);
}
