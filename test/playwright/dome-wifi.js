// The dome firmware's WiFi page (astropixels/web/wifi.html, #639), offline:
// the files served from this checkout, the WiFi routes and /api/status
// answered in the browser, at desktop width. Nothing reaches a droid.
//
// It asserts state - what is shown or hidden, which fields a Save sends - and
// takes any wording it compares from the page's own module (dome_words.js),
// never from a copy here. The stub answers in the dome's shapes and by its
// rules (astropixels/src/net/wifi_rules.cpp), so the page meets what the
// dome would send.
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
//      network and the address.
//   g  A wrong password reads as one on both pages, in the dome's words.
//   h  Recovery reads as recovery on both pages.
//   i  The line saying what happens next shows only when Save will move the
//      dome, and after such a Save the page stops showing the old network as
//      the current one.
//   j  A failed scan is not shown as an empty list, and is not asked again.
//   k  When a Save that should move the dome leaves it answering where it
//      was, the page reads it again after about 3 s and shows where it is.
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
// Stand-ins for what the dome stores; the routes never return them.
const SAVED_PASSWORDS = ['workshop-secret-1', 'Astromech'];

// The stub dome: what apx_net holds, with no password in the answers.
const saved = { mode: 'ap', ssid: '', staPasswordSet: false, apPasswordSet: false, bodyIp: '' };
// The radio: the posture it runs, and the state of the join.
const radio = { posture: 'ap', ip: '192.168.4.1', lastError: 'none', apStations: 1 };

const wifiAnswer = () => ({
  mode: saved.mode, ssid: saved.ssid, lastError: radio.lastError, bodyIp: saved.bodyIp,
  staPasswordSet: saved.staPasswordSet, apPasswordSet: saved.apPasswordSet,
  apPasswordIsDefault: !saved.apPasswordSet,
});

// domeWifiStatusOf(): hosting with an address is connected, a station with
// one is connected, and the signal is the station's alone.
const statusAnswer = () => {
  const hosting = radio.posture !== 'station';
  const apEnabled = hosting && radio.ip !== '';
  const staConnected = !hosting && radio.ip !== '';
  const rssi = staConnected ? -55 : 0;
  return {
    firmware: 'protor2astropixels', firmwareVersion: 'v1.12.0-10-gabc1234', uptimeMs: 60000,
    resetReason: 'POWERON', heapFree: 151552, heapMin: 120832, heapLargestBlock: 110592,
    heapLargest8bit: 110592, failedAllocs: 0, httpSocketsOpen: 1, sseClients: 0,
    uploadOutcome: 'none', update: { state: 'proven', previousVersion: '', canGoBack: false },
    loopMaxMs: 1, loopOverruns: 0,
    wifi: {
      mode: radio.posture, ssid: hosting ? 'AstroPixels' : saved.ssid, ip: radio.ip, rssi,
      lastError: radio.lastError, apPasswordIsDefault: !saved.apPasswordSet, reconnects: 0,
    },
    wifiConnected: apEnabled || staConnected, wifiClientConnected: apEnabled && radio.apStations > 0,
    wifiRssi: rssi,
  };
};

// domeNetChangeParse() and domeNetChangeApply(): lengths in bytes, an empty
// field keeps what is saved, a new name with no password is an open network.
const saveAnswer = (form) => {
  const bytes = (v) => Buffer.byteLength(v || '', 'utf8');
  const ap = form.get('apPassword') || '';
  const mode = form.get('mode') || '';
  if ((mode && mode !== 'station' && mode !== 'ap') || bytes(form.get('ssid')) > 32
      || bytes(form.get('password')) > 63 || (ap && (bytes(ap) < 8 || bytes(ap) > 63))) {
    return 'bad value';
  }
  if (mode) saved.mode = mode;
  const name = form.get('ssid') || '';
  const pass = form.get('password') || '';
  if (name && name !== saved.ssid) {
    saved.ssid = name;
    saved.staPasswordSet = pass !== '';
  } else if (pass) {
    saved.staPasswordSet = true;
  }
  if (ap) saved.apPasswordSet = true;
  if (form.has('bodyIp')) saved.bodyIp = form.get('bodyIp');
  return 'ok';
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
    let scans = 0;
    let scanFails = false;
    const posts = [];
    await context.route(`${BASE}/**`, async (route) => {
      const request = route.request();
      const url = new URL(request.url());
      const json = (body) => route.fulfill({ status: 200, contentType: 'application/json', body });
      if (url.pathname === '/api/status') return json(JSON.stringify(statusAnswer()));
      if (url.pathname === '/api/wifi/scan') {
        scans++;
        if (scanFails) {
          return json(JSON.stringify({ scanning: false, failed: true, ageMs: 30000,
            networks: [{ ssid: 'Workshop', rssi: -48 }] }));
        }
        if (scans === 1) return json('{"scanning":true}');
        return json(JSON.stringify({ scanning: false, ageMs: 800, networks: [
          { ssid: 'Workshop', rssi: -48 }, { ssid: 'Garage "2"', rssi: -63 }, { ssid: 'Neighbour', rssi: -81 }] }));
      }
      if (url.pathname === '/api/wifi' && request.method() === 'POST') {
        const form = new URLSearchParams(request.postData() || '');
        posts.push(form);
        return json(answer(saveAnswer(form)));
      }
      if (url.pathname === '/api/wifi') return json(JSON.stringify(wifiAnswer()));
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
    const statusPage = async () => {
      await page.goto(`${BASE}/`);
      await page.waitForFunction(() => document.getElementById('status-word').textContent === 'answering', null, { timeout: 5000 });
    };
    const wifiPage = async () => {
      await page.goto(`${BASE}/wifi.html`);
      await page.waitForFunction(() => document.getElementById('wifi-now-text').textContent !== '-', null, { timeout: 5000 });
    };
    const saveAndWait = async () => {
      const before = posts.length;
      await page.evaluate(() => { document.getElementById('wifi-feedback').className = 'feedback'; });
      await page.click('#wifi-save');
      await page.waitForFunction(() => /done|refused/.test(document.getElementById('wifi-feedback').className), null, { timeout: 5000 }).catch(() => {});
      return posts[before];
    };
    const nextShown = async () => (await page.textContent('#wifi-next')).trim() !== '';

    // d (true), on the Status page first.
    await statusPage();
    const statusLineShown = await page.isVisible('#status-default-pw');
    await page.screenshot({ path: path.join(ARTIFACTS, 'status-default-password.png'), fullPage: true });

    // a: the page starts on the saved posture; picking Join lists the networks.
    await wifiPage();
    const wifiLineShown = await page.isVisible('#wifi-default-pw');
    await page.screenshot({ path: path.join(ARTIFACTS, 'wifi-own-network.png'), fullPage: true });
    add('d1', 'apPasswordIsDefault true: the default-password line shows on Status and WiFi',
      statusLineShown && wifiLineShown, `status ${statusLineShown}, wifi ${wifiLineShown}`);
    const cleanAtLoad = await noPasswordShown();
    const nextOnOwnNetwork = await nextShown();

    await page.click('label:has(#mode-station)');
    await page.waitForFunction(() => document.querySelectorAll('#nets li').length === 3, null, { timeout: 10000 }).catch(() => {});
    const listed = await page.$$eval('#nets .net-name', (names) => names.map((n) => n.textContent));
    await page.screenshot({ path: path.join(ARTIFACTS, 'wifi-networks.png'), fullPage: true });
    add('a', 'the page lists the stubbed scan results, strongest first, after a first "scanning" answer',
      scans === 2 && listed.join('|') === 'Workshop|Garage "2"|Neighbour', `${scans} scan request(s); ${listed.join(' | ')}`);

    // b: save with a body address (the dome moves), then without one.
    await page.click('#nets li:nth-child(1) label');
    await page.fill('#password', 'workshop-secret-1');
    await page.fill('#body-ip', '10.0.0.5');
    const nextBeforeMove = await nextShown();
    const first = await saveAndWait();
    const doneWord = await page.evaluate(() => window.PADomeWords.sentence('ok'));
    const saidWith = await page.textContent('#wifi-feedback');
    const nowAfterMove = await page.getAttribute('#wifi-now', 'data-state');
    await page.screenshot({ path: path.join(ARTIFACTS, 'wifi-saved.png'), fullPage: true });
    const cleanAfterSave = await noPasswordShown();
    // k: the stub dome has not moved yet, and still answers.
    await page.waitForFunction(() => document.getElementById('wifi-now').dataset.state === undefined, null, { timeout: 6000 }).catch(() => {});
    const nowAfterRecheck = await page.getAttribute('#wifi-now', 'data-state');
    const recheckText = await page.textContent('#wifi-now-text');
    add('k', 'a dome still answering after a moving Save is read again and shown where it is',
      nowAfterMove === 'changing' && nowAfterRecheck === null && recheckText.includes('AstroPixels'),
      `after Save ${nowAfterMove}, 3 s later ${nowAfterRecheck} "${recheckText}"`);
    // The dome joined Workshop.
    Object.assign(radio, { posture: 'station', ip: '10.0.0.30', lastError: 'none' });
    await wifiPage();
    await page.waitForFunction(() => document.querySelectorAll('#nets li').length === 3, null, { timeout: 10000 }).catch(() => {});
    const nextOnSameNetwork = await nextShown();
    await page.fill('#body-ip', '');
    const second = await saveAndWait();
    add('b', 'Save posts the picked network with a body address, then with an empty one',
      first && first.get('mode') === 'station' && first.get('ssid') === 'Workshop'
        && first.get('password') === 'workshop-secret-1' && first.get('bodyIp') === '10.0.0.5' && !first.has('apPassword')
        && second && second.get('ssid') === 'Workshop' && second.get('bodyIp') === '' && !second.has('password')
        && saidWith === doneWord && saved.bodyIp === '',
      `${posts.length} post(s); first ${first}; second ${second}`);
    add('c', 'no password is shown, after load or after a save',
      cleanAtLoad && cleanAfterSave && await noPasswordShown(), `at load ${cleanAtLoad}, after save ${cleanAfterSave}`);
    add('i', 'the next-step line shows only when Save moves the dome, and the old network is not shown as current after',
      !nextOnOwnNetwork && nextBeforeMove && nowAfterMove === 'changing' && !nextOnSameNetwork,
      `own network, nothing changed: ${nextOnOwnNetwork}; another network picked: ${nextBeforeMove}; `
        + `after that Save: ${nowAfterMove}; on that network, nothing changed: ${nextOnSameNetwork}`);

    // e: a 7-character apPassword.
    const before7 = posts.length;
    await page.fill('#ap-password', 'Short77');
    await saveAndWait();
    const refusal = await page.textContent('#wifi-feedback');
    const wording = await page.evaluate(() => window.PADomeWords.sentence('bad value'));
    await page.screenshot({ path: path.join(ARTIFACTS, 'wifi-bad-ap-password.png'), fullPage: true });
    add('e', 'a 7-character apPassword answers bad value, in the dome\'s words',
      posts.length === before7 + 1 && posts[before7].get('apPassword') === 'Short77' && refusal === wording
        && !saved.apPasswordSet, `"${refusal}"`);

    // d (false): a password of the builder's own hides the line on both pages.
    await page.fill('#ap-password', 'long-enough-1');
    await saveAndWait();
    await wifiPage();
    const wifiHidden = await page.isHidden('#wifi-default-pw');
    await page.screenshot({ path: path.join(ARTIFACTS, 'wifi-own-password.png'), fullPage: true });
    await statusPage();
    const statusHidden = await page.isHidden('#status-default-pw');
    add('d2', 'apPasswordIsDefault false: the line shows on neither page', wifiHidden && statusHidden,
      `wifi hidden ${wifiHidden}, status hidden ${statusHidden}`);

    // f, g, h: what both pages show in each posture.
    const readBoth = async (shot) => {
      await statusPage();
      const status = `${await page.textContent('#status-wifi')} ${await page.textContent('#status-wifi-detail')}`;
      await page.screenshot({ path: path.join(ARTIFACTS, `status-${shot}.png`), fullPage: true });
      await wifiPage();
      const now = await page.textContent('#wifi-now-text');
      await page.screenshot({ path: path.join(ARTIFACTS, `wifi-${shot}.png`), fullPage: true });
      return { status, now };
    };
    const joined = await readBoth('station');
    add('f', 'on the builder\'s network, both pages name it and its address',
      [joined.status, joined.now].every((t) => t.includes('Workshop') && t.includes('10.0.0.30')),
      `status "${joined.status}" wifi "${joined.now}"`);
    Object.assign(radio, { ip: '', lastError: 'wrong_password' });
    const wrong = await readBoth('wrong-password');
    const wrongWord = await page.evaluate(() => window.PADomeWords.wifiError('wrong_password'));
    add('g', 'a wrong password reads as one on both pages, in the dome\'s words',
      [wrong.status, wrong.now].every((t) => t.includes(wrongWord) && !t.includes('10.0.0.30')),
      `status "${wrong.status}" wifi "${wrong.now}"`);
    Object.assign(radio, { posture: 'recovery', ip: '192.168.4.1', lastError: 'none' });
    const recovery = await readBoth('recovery');
    add('h', 'recovery reads as recovery on both pages',
      [recovery.status, recovery.now].every((t) => t.includes('AstroPixels') && t.includes('recovery')),
      `status "${recovery.status}" wifi "${recovery.now}"`);

    // j: a failed scan.
    Object.assign(radio, { posture: 'station', ip: '', lastError: 'none' });
    scanFails = true;
    const scansBefore = scans;
    await wifiPage();
    await page.waitForFunction(() => document.getElementById('scan-state').dataset.state === 'failed', null, { timeout: 5000 }).catch(() => {});
    const scanState = await page.getAttribute('#scan-state', 'data-state');
    await page.waitForTimeout(3500);
    const asked = scans - scansBefore;
    const kept = await page.$$eval('#nets li', (l) => l.length);
    await page.screenshot({ path: path.join(ARTIFACTS, 'wifi-scan-failed.png'), fullPage: true });
    add('j', 'a failed scan is not an empty list, keeps the last list, and is not asked again',
      scanState === 'failed' && asked === 1 && kept === 1, `state ${scanState}, ${asked} request(s) in 3.5 s, ${kept} listed`);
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
