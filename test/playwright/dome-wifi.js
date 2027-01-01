// The dome firmware's WiFi page (astropixels/web/wifi.html, #639), offline:
// the files served from this checkout, the WiFi routes and /api/status
// answered in the browser, at desktop width. Nothing reaches a droid.
//
// WHAT IT PROVES.
//   a  The page lists the stubbed scan results, strongest first, after the
//      dome first answers that it is scanning.
//   b  Save posts the picked network with a body address, and again without
//      one (an empty bodyIp, which clears it).
//   c  No password is ever shown: the password fields stay empty after load
//      and after a save, and no saved password appears anywhere on the page.
//   d  With apPasswordIsDefault true the default-password line shows on the
//      WiFi and Status pages; with false it does not.
//   e  A 7-character apPassword answers `bad value`, in the dome's words.
//   f  On the builder's network, the normal case, WiFi and Status name the
//      network, the address and the signal.
//   g  A wrong password reads as one on both pages.
//   h  Recovery reads as hosting, in recovery.
//
// RUN:
//   NODE_PATH=$HOME/.npm/_npx/e41f203b7505f1fb/node_modules HEADLESS=true \
//     node test/playwright/dome-wifi.js
// Screenshots land under output/playwright/dome-wifi/.
const fs = require('node:fs');
const path = require('node:path');
const { chromium } = require('playwright');

const ROOT = path.resolve(__dirname, '..', '..');
const WEB = path.join(ROOT, 'astropixels', 'web');
const ARTIFACTS = path.join(ROOT, 'output', 'playwright', 'dome-wifi');
const BASE = 'http://dome.fixture';
const HEADLESS = process.env.HEADLESS === 'true';
const TYPES = { '.html': 'text/html', '.css': 'text/css', '.js': 'application/javascript' };
const DEFAULT_LINE = "The dome's own network still has the default password. Change it on the WiFi page.";
// Stand-ins for what the dome stores; the routes never return them.
const SAVED_PASSWORDS = ['workshop-secret-1', 'Astromech'];

// The status the dome would send for the saved settings and the radio's state.
const statusOf = (wifi, radio) => {
  const station = wifi.mode === 'station' && !radio.recovery;
  const joined = station && radio.lastError === 'none';
  return {
  firmware: 'protor2astropixels', firmwareVersion: 'v1.12.0-10-gabc1234', uptimeMs: 60000,
  resetReason: 'POWERON', heapFree: 151552, heapMin: 120832, heapLargestBlock: 110592,
  heapLargest8bit: 110592, failedAllocs: 0, httpSocketsOpen: 1, sseClients: 0,
  uploadOutcome: 'none', update: { state: 'proven', previousVersion: '', canGoBack: false },
  loopMaxMs: 1, loopOverruns: 0,
  wifi: {
    mode: radio.recovery ? 'recovery' : wifi.mode, ssid: station ? wifi.ssid : 'AstroPixels',
    ip: station ? (joined ? '10.0.0.30' : '') : '192.168.4.1', rssi: joined ? -55 : 0,
    lastError: station ? radio.lastError : 'none', apPasswordIsDefault: wifi.apPasswordIsDefault, reconnects: 0,
  },
  wifiConnected: !station || joined, wifiClientConnected: !station, wifiRssi: joined ? -55 : 0,
  };
};

const source = (urlPath) => {
  if (urlPath === '/') return path.join(WEB, 'index.html');
  if (urlPath.startsWith('/shared/')) return path.join(WEB, 'shared', urlPath.slice(8));
  return path.join(WEB, urlPath.slice(1));
};
const palette = () => fs.readFileSync(path.join(ROOT, 'data', 'style.css'), 'utf8').match(/^:root\s*\{[^}]*\}/m)[0];
const answer = (result) => JSON.stringify(result === 'ok'
  ? { ok: true, recognized: true, result }
  : { ok: false, recognized: true, result });

const rows = [];
const add = (id, what, ok, detail) => rows.push({ id, what, verdict: ok ? 'PASS' : 'FAIL', detail });

(async () => {
  fs.mkdirSync(ARTIFACTS, { recursive: true });
  const browser = await chromium.launch({ headless: HEADLESS });
  try {
    const context = await browser.newContext({ viewport: { width: 1440, height: 900 } });
    let wifi = { mode: 'ap', ssid: '', lastError: 'none', bodyIp: '', staPasswordSet: false,
      apPasswordSet: false, apPasswordIsDefault: true };
    const radio = { lastError: 'none', recovery: false };
    let scans = 0;
    const posts = [];
    await context.route(`${BASE}/**`, async (route) => {
      const request = route.request();
      const url = new URL(request.url());
      const json = (body) => route.fulfill({ status: 200, contentType: 'application/json', body });
      if (url.pathname === '/api/status') return json(JSON.stringify(statusOf(wifi, radio)));
      if (url.pathname === '/api/wifi/scan') {
        scans++;
        if (scans === 1) return json('{"scanning":true}');
        return json(JSON.stringify({ scanning: false, ageMs: 800, networks: [
          { ssid: 'Workshop', rssi: -48 }, { ssid: 'Garage "2"', rssi: -63 }, { ssid: 'Neighbour', rssi: -81 }] }));
      }
      if (url.pathname === '/api/wifi' && request.method() === 'POST') {
        const form = new URLSearchParams(request.postData() || '');
        posts.push(form);
        // The dome's own rule (wifi_rules.h domeNetChangeParse()).
        const ap = form.get('apPassword');
        if (ap && (ap.length < 8 || ap.length > 63)) return json(answer('bad value'));
        if (form.get('mode') === 'station') wifi = { ...wifi, mode: 'station', ssid: form.get('ssid'), staPasswordSet: true };
        wifi = { ...wifi, bodyIp: form.get('bodyIp') || '' };
        if (ap) wifi = { ...wifi, apPasswordSet: true, apPasswordIsDefault: false };
        return json(answer('ok'));
      }
      if (url.pathname === '/api/wifi') return json(JSON.stringify(wifi));
      if (url.pathname === '/palette.css') return route.fulfill({ status: 200, contentType: 'text/css', body: palette() });
      const file = source(url.pathname);
      if (!fs.existsSync(file)) return route.fulfill({ status: 404, contentType: 'application/json', body: answer('unknown') });
      return route.fulfill({ status: 200, contentType: TYPES[path.extname(file)] || 'text/plain', body: fs.readFileSync(file) });
    });

    const page = await context.newPage();
    const errors = [];
    page.on('pageerror', (error) => errors.push(String(error)));
    const noPasswordShown = async () => {
      const fields = await page.evaluate(() => [document.getElementById('password').value,
        document.getElementById('ap-password').value]);
      const html = await page.content();
      return fields.every((v) => v === '') && SAVED_PASSWORDS.every((p) => !html.includes(p));
    };

    // d (true), on the Status page first.
    await page.goto(`${BASE}/`);
    await page.waitForFunction(() => document.getElementById('status-word').textContent === 'answering', null, { timeout: 5000 });
    const statusLine = await page.isVisible('#status-default-pw') ? await page.textContent('#status-default-pw') : '';
    await page.screenshot({ path: path.join(ARTIFACTS, 'status-default-password.png'), fullPage: true });

    // a: the page starts on the saved posture; picking Join lists the networks.
    await page.goto(`${BASE}/wifi.html`);
    await page.waitForFunction(() => document.getElementById('mode-ap').checked, null, { timeout: 5000 });
    const wifiLine = await page.isVisible('#wifi-default-pw') ? await page.textContent('#wifi-default-pw') : '';
    await page.screenshot({ path: path.join(ARTIFACTS, 'wifi-own-network.png'), fullPage: true });
    add('d1', 'apPasswordIsDefault true: the default-password line shows on Status and WiFi',
      statusLine === DEFAULT_LINE && wifiLine === DEFAULT_LINE, `status "${statusLine}" wifi "${wifiLine}"`);
    const cleanAtLoad = await noPasswordShown();

    await page.click('label:has(#mode-station)');
    await page.waitForFunction(() => document.querySelectorAll('#nets li').length === 3, null, { timeout: 10000 }).catch(() => {});
    const listed = await page.$$eval('#nets li', (items) => items.map((li) => li.innerText.replace(/\s+/g, ' ').trim()));
    await page.screenshot({ path: path.join(ARTIFACTS, 'wifi-networks.png'), fullPage: true });
    add('a', 'the page lists the stubbed scan results, strongest first, after a first "scanning" answer',
      scans >= 2 && listed.join(' | ') === 'Workshop -48 dBm | Garage "2" -63 dBm | Neighbour -81 dBm',
      `${scans} scan request(s); ${listed.join(' | ')}`);

    // b: save with a body address, then without one.
    await page.click('#nets li:nth-child(1) label');
    await page.fill('#password', 'workshop-secret-1');
    await page.fill('#body-ip', '10.0.0.5');
    const nextLine = await page.textContent('#wifi-next');
    await page.click('#wifi-save');
    await page.waitForFunction(() => document.getElementById('wifi-feedback').classList.contains('done'), null, { timeout: 5000 }).catch(() => {});
    const saidWith = await page.textContent('#wifi-feedback');
    await page.screenshot({ path: path.join(ARTIFACTS, 'wifi-saved.png'), fullPage: true });
    const cleanAfterSave = await noPasswordShown();
    const first = posts[0];
    await page.fill('#body-ip', '');
    await page.click('#wifi-save');
    await page.waitForFunction((n) => document.getElementById('wifi-feedback').classList.contains('done') && n, posts.length, { timeout: 5000 }).catch(() => {});
    await page.waitForTimeout(200);
    const second = posts[1];
    add('b', 'Save posts the picked network with a body address, then with an empty one',
      first && first.get('mode') === 'station' && first.get('ssid') === 'Workshop'
        && first.get('password') === 'workshop-secret-1' && first.get('bodyIp') === '10.0.0.5'
        && !first.has('apPassword')
        && second && second.get('ssid') === 'Workshop' && second.get('bodyIp') === '' && !second.has('password')
        && saidWith === 'Done.' && nextLine.startsWith('The dome joins Workshop and leaves this network.'),
      `${posts.length} post(s); first ${first}; second ${second}; said "${saidWith}"; next "${nextLine}"`);
    add('c', 'no password is shown, after load or after a save',
      cleanAtLoad && cleanAfterSave && await noPasswordShown(), `at load ${cleanAtLoad}, after save ${cleanAfterSave}`);

    // e: a 7-character apPassword.
    await page.fill('#ap-password', 'Short77');
    await page.click('#wifi-save');
    await page.waitForFunction(() => document.getElementById('wifi-feedback').classList.contains('refused'), null, { timeout: 5000 }).catch(() => {});
    const refusal = await page.textContent('#wifi-feedback');
    const wording = await page.evaluate(() => window.PADomeWords.sentence('bad value'));
    await page.screenshot({ path: path.join(ARTIFACTS, 'wifi-bad-ap-password.png'), fullPage: true });
    add('e', 'a 7-character apPassword answers bad value, in the dome\'s words',
      posts[posts.length - 1].get('apPassword') === 'Short77' && refusal === wording, `"${refusal}"`);

    // d (false): a password of the builder's own hides the line on both pages.
    await page.fill('#ap-password', 'long-enough-1');
    await page.click('#wifi-save');
    await page.waitForFunction(() => document.getElementById('wifi-default-pw').hidden, null, { timeout: 5000 }).catch(() => {});
    const wifiHidden = await page.isHidden('#wifi-default-pw');
    await page.screenshot({ path: path.join(ARTIFACTS, 'wifi-own-password.png'), fullPage: true });
    await page.goto(`${BASE}/`);
    await page.waitForFunction(() => document.getElementById('status-word').textContent === 'answering', null, { timeout: 5000 });
    const statusHidden = await page.isHidden('#status-default-pw');
    await page.screenshot({ path: path.join(ARTIFACTS, 'status-own-password.png'), fullPage: true });
    add('d2', 'apPasswordIsDefault false: the line shows on neither page', wifiHidden && statusHidden,
      `wifi hidden ${wifiHidden}, status hidden ${statusHidden}`);

    // f, g, h: what both pages say in each posture.
    const readBoth = async (shot) => {
      await page.goto(`${BASE}/`);
      await page.waitForFunction(() => document.getElementById('status-word').textContent === 'answering', null, { timeout: 5000 });
      const status = `${await page.textContent('#status-wifi')} / ${await page.textContent('#status-wifi-detail')}`;
      await page.screenshot({ path: path.join(ARTIFACTS, `status-${shot}.png`), fullPage: true });
      await page.goto(`${BASE}/wifi.html`);
      await page.waitForFunction(() => document.getElementById('wifi-now-text').textContent !== '-', null, { timeout: 5000 });
      const now = await page.textContent('#wifi-now-text');
      await page.screenshot({ path: path.join(ARTIFACTS, `wifi-${shot}.png`), fullPage: true });
      return { status, now };
    };
    const joined = await readBoth('station');
    add('f', 'on the builder\'s network, both pages name it, with address and signal',
      joined.status === 'Workshop / 10.0.0.30 \u00b7 -55 dBm' && joined.now === 'on Workshop \u00b7 10.0.0.30',
      `status "${joined.status}" wifi "${joined.now}"`);
    radio.lastError = 'wrong_password';
    const wrong = await readBoth('wrong-password');
    add('g', 'a wrong password reads as one on both pages',
      wrong.status === 'Workshop / wrong password' && wrong.now === 'joining Workshop \u00b7 wrong password',
      `status "${wrong.status}" wifi "${wrong.now}"`);
    radio.lastError = 'none';
    radio.recovery = true;
    const recovery = await readBoth('recovery');
    add('h', 'recovery reads as hosting, in recovery',
      recovery.status === 'AstroPixels / hosting \u00b7 recovery'
        && recovery.now === 'hosting AstroPixels \u00b7 recovery',
      `status "${recovery.status}" wifi "${recovery.now}"`);
    add('x', 'no page error', errors.length === 0, errors.join('; ') || 'none');
  } finally {
    await browser.close();
  }
  for (const row of rows) console.log(`${row.verdict.padEnd(5)} ${row.id}  ${row.what}  -  ${row.detail}`);
  process.exit(rows.every((row) => row.verdict === 'PASS') ? 0 : 1);
})().catch((error) => {
  console.error(error);
  process.exit(1);
});
