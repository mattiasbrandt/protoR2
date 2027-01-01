// The dome firmware's own pages (astropixels/web/, #638), offline: the files
// served from this checkout, /api/status and /upload/firmware answered in the
// browser, at desktop width. Nothing reaches a droid.
//
// WHAT IT PROVES.
//   a  Status shows the version, the uptime, the reset reason and the heap
//      numbers, and no servo controller line.
//   b  Update posts the image to /upload/firmware, field `firmware`, then
//      waits for /api/status and says which version the dome is back on, and
//      whether it is kept.
//   c  A refused upload reads in the dome's words (dome_words.js).
//   d  Update shows the chosen file's version from its marker, though its app
//      description says -dirty (#657).
//   e  Update refuses a body image, and one it cannot read, without sending it.
//   f  Go back appears only when canGoBack is true, and posts /api/update/revert.
//   g  Status shows pending (being proven) and proven (kept), and the previous version.
//   h  Update keeps Upload off while the image is being proven, says why, and
//      turns it on by itself once the image is kept.
//
// RUN:
//   NODE_PATH=$HOME/.npm/_npx/e41f203b7505f1fb/node_modules HEADLESS=true \
//     node test/playwright/dome-pages.js
// Screenshots land under output/playwright/dome-pages/.
const fs = require('node:fs');
const path = require('node:path');
const { chromium } = require('playwright');

const ROOT = path.resolve(__dirname, '..', '..');
const WEB = path.join(ROOT, 'astropixels', 'web');
const ARTIFACTS = path.join(ROOT, 'output', 'playwright', 'dome-pages');
const BASE = 'http://dome.fixture';
const HEADLESS = process.env.HEADLESS === 'true';
const TYPES = { '.html': 'text/html', '.css': 'text/css', '.js': 'application/javascript' };

const STATUS = {
  firmware: 'protor2astropixels', firmwareVersion: 'v1.11.1-60-gabc1234', uptimeMs: 3723000,
  resetReason: 'BROWNOUT', heapFree: 151552, heapMin: 120832, heapLargestBlock: 110592,
  heapLargest8bit: 110592, failedAllocs: 0, httpSocketsOpen: 1, sseClients: 0,
  refusedHeapFloor: 0, refusedHeapFloorDiag: 0, tcpAcceptRejectRate: 0, tcpAcceptRejectHeap: 0,
  refusedInflightCap: 0, busyRecoveryPagesServed: 0, responseDeadlineClosures: 0,
  uploadOutcome: 'none', update: { state: 'proven', previousVersion: '', canGoBack: false },
  loopMaxMs: 1, loopOverruns: 0,
};

// The first 4 KB of an image as the build lays it out (include/image_identity.h):
// the app description at 32 carrying the framework's -dirty version, and the
// marker at 288 carrying PA_FIRMWARE_VERSION.
const image = (firmware, version) => {
  const bytes = Buffer.alloc(4096, 0);
  bytes[0] = 0xe9;
  bytes.writeUInt32LE(0xabcd5432, 32);
  bytes.write('v1.11.1-76-g35c3d376-dirty', 48, 'latin1');
  if (firmware) bytes.write(`PA-FW:${firmware}\0${version}\0`, 288, 'latin1');
  return bytes;
};
const DOME_IMAGE = image('protor2astropixels', 'v1.12.0-4-gdef5678');

// The file a path is served from, as tools/embed_dome_pages.py maps them.
const source = (urlPath) => {
  if (urlPath === '/' ) return path.join(WEB, 'index.html');
  if (urlPath === '/update_flow.js') return path.join(ROOT, 'data', 'update_flow.js');
  if (urlPath.startsWith('/shared/')) return path.join(WEB, 'shared', urlPath.slice(8));
  return path.join(WEB, urlPath.slice(1));
};
const palette = () => fs.readFileSync(path.join(ROOT, 'data', 'style.css'), 'utf8').match(/^:root\s*\{[^}]*\}/m)[0];

const rows = [];
const add = (id, what, ok, detail) => rows.push({ id, what, verdict: ok ? 'PASS' : 'FAIL', detail });

(async () => {
  fs.mkdirSync(ARTIFACTS, { recursive: true });
  const browser = await chromium.launch({ headless: HEADLESS });
  try {
    const context = await browser.newContext({ viewport: { width: 1440, height: 900 } });
    const uploads = [];
    let uploadAnswer = { status: 200, body: { ok: true, result: 'ok', bytes: 4096 } };
    let statusAsked = 0;
    let status = STATUS;
    const reverts = [];
    await context.route(`${BASE}/**`, async (route) => {
      const url = new URL(route.request().url());
      if (url.pathname === '/api/status') {
        statusAsked++;
        return route.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify(status) });
      }
      if (url.pathname === '/api/update/revert') {
        reverts.push(route.request().method());
        return route.fulfill({ status: 200, contentType: 'application/json', body: '{"ok":true,"recognized":true,"result":"ok"}' });
      }
      if (url.pathname === '/upload/firmware') {
        const request = route.request();
        uploads.push({ type: request.headers()['content-type'] || '', body: request.postDataBuffer() || Buffer.alloc(0) });
        return route.fulfill({ status: uploadAnswer.status, contentType: 'application/json', body: JSON.stringify(uploadAnswer.body) });
      }
      if (url.pathname === '/palette.css') return route.fulfill({ status: 200, contentType: 'text/css', body: palette() });
      const file = source(url.pathname);
      if (!fs.existsSync(file)) return route.fulfill({ status: 404, contentType: 'application/json', body: '{"ok":false,"recognized":false,"result":"unknown"}' });
      return route.fulfill({ status: 200, contentType: TYPES[path.extname(file)] || 'text/plain', body: fs.readFileSync(file) });
    });

    const page = await context.newPage();
    const errors = [];
    page.on('pageerror', (error) => errors.push(String(error)));
    await page.goto(`${BASE}/`);
    await page.waitForFunction(() => document.getElementById('status-word').textContent === 'answering', null, { timeout: 5000 });
    const shown = await page.evaluate(() => document.querySelector('main').innerText);
    await page.screenshot({ path: path.join(ARTIFACTS, 'status.png'), fullPage: true });
    const wanted = ['v1.11.1-60-gabc1234', '1 h 2 min', 'BROWNOUT', '148.0 KB', 'lowest 118.0 KB', 'largest block 108.0 KB'];
    const missing = wanted.filter((text) => !shown.includes(text));
    add('a', 'Status shows version, uptime, reset reason, heap numbers; no servo controller line',
      missing.length === 0 && !/controller|servo|PCA9685/i.test(shown),
      missing.length ? `missing ${missing.join(', ')}` : 'all shown');

    await page.goto(`${BASE}/update.html`);
    await page.setInputFiles('#fw-file', { name: 'firmware.bin', mimeType: 'application/octet-stream', buffer: DOME_IMAGE });
    const chosen = await page.waitForFunction(() => document.getElementById('fw-chosen').textContent, null, { timeout: 5000 })
      .then(() => page.textContent('#fw-chosen'), () => '');
    add('d', 'Update shows the chosen file\'s version from its marker, not the -dirty app description',
      chosen === 'protoR2astropixels v1.12.0-4-gdef5678', `"${chosen}"`);
    const backHidden = await page.isHidden('#fw-back');
    const before = statusAsked;
    await page.screenshot({ path: path.join(ARTIFACTS, 'update.png'), fullPage: true });
    await page.click('#fw-upload');
    const updated = await page.waitForFunction(
      (version) => document.getElementById('fw-feedback').textContent === `The dome is back, running ${version}, kept.`,
      STATUS.firmwareVersion, { timeout: 12000 }).then(() => true, () => false);
    const sent = uploads[0];
    const multipart = Boolean(sent) && sent.type.startsWith('multipart/form-data') && sent.body.includes('name="firmware"; filename="firmware.bin"');
    add('b', 'Update posts /upload/firmware (field firmware) and waits for /api/status',
      uploads.length === 1 && multipart && updated && statusAsked > before,
      `${uploads.length} upload(s), ${statusAsked - before} status read(s) after, ${updated ? 'says it is back and what it runs' : 'no back line'}`);

    await page.waitForLoadState('load');
    uploadAnswer = { status: 413, body: { ok: false, error: 'firmware image is larger than the app partition', result: 'too long' } };
    await page.goto(`${BASE}/update.html`);
    await page.setInputFiles('#fw-file', { name: 'big.bin', mimeType: 'application/octet-stream', buffer: DOME_IMAGE });
    await page.click('#fw-upload');
    await page.waitForFunction(() => document.getElementById('fw-feedback').textContent !== '', null, { timeout: 5000 }).catch(() => {});
    const refusal = await page.textContent('#fw-feedback');
    const wording = await page.evaluate(() => window.PADomeWords.sentence('too long'));
    await page.screenshot({ path: path.join(ARTIFACTS, 'update-refused.png'), fullPage: true });
    add('c', 'A refusal reads in the dome words', refusal === wording, `"${refusal}"`);

    // e: the body's image, and a file with no marker, are refused in the page.
    const sentBefore = uploads.length;
    const refusals = [];
    for (const [name, buffer] of [['body.bin', image('protor2', 'v1.12.0')], ['other.bin', image('', '')]]) {
      await page.goto(`${BASE}/update.html`);
      await page.setInputFiles('#fw-file', { name, mimeType: 'application/octet-stream', buffer });
      await page.click('#fw-upload');
      await page.waitForFunction(() => document.getElementById('fw-feedback').textContent !== '', null, { timeout: 5000 }).catch(() => {});
      refusals.push(`${await page.textContent('#fw-chosen')} / ${await page.textContent('#fw-feedback')}`);
      if (name === 'body.bin') await page.screenshot({ path: path.join(ARTIFACTS, 'update-body-image.png'), fullPage: true });
    }
    add('e', 'Update refuses a body image and an unknown one without sending either',
      uploads.length === sentBefore && refusals[0].startsWith("This is the body's firmware.") &&
        refusals[1].startsWith('This is not protoR2astropixels firmware.'),
      `${uploads.length - sentBefore} sent; ${refusals.join(' | ')}`);

    // f: Go back, only when the dome says it can.
    status = { ...STATUS, update: { state: 'proven', previousVersion: 'v1.11.0-9-g1234abc', canGoBack: true } };
    await page.goto(`${BASE}/update.html`);
    await page.waitForFunction(() => !document.getElementById('fw-back').hidden, null, { timeout: 5000 }).catch(() => {});
    const backLabel = await page.textContent('#fw-back-button');
    await page.screenshot({ path: path.join(ARTIFACTS, 'update-go-back.png'), fullPage: true });
    await page.click('#fw-back-button');
    await page.waitForFunction(() => /The dome is back/.test(document.getElementById('fw-feedback').textContent), null, { timeout: 12000 }).catch(() => {});
    add('f', 'Go back appears only when canGoBack is true, and posts /api/update/revert',
      backHidden && backLabel === 'Go back to v1.11.0-9-g1234abc' && reverts.length === 1 && reverts[0] === 'POST',
      `hidden without it: ${backHidden}; "${backLabel}"; ${reverts.length} revert(s)`);

    // g: Status, pending then proven.
    status = { ...STATUS, update: { state: 'pending', previousVersion: 'v1.11.0-9-g1234abc', canGoBack: true } };
    await page.goto(`${BASE}/`);
    await page.waitForFunction(() => document.getElementById('status-update').textContent === 'being proven', null, { timeout: 5000 }).catch(() => {});
    const pending = `${await page.textContent('#status-update')} / ${await page.textContent('#status-update-detail')}`;
    await page.screenshot({ path: path.join(ARTIFACTS, 'status-pending.png'), fullPage: true });
    status = { ...STATUS, update: { state: 'proven', previousVersion: 'v1.11.0-9-g1234abc', canGoBack: true } };
    await page.goto(`${BASE}/`);
    await page.waitForFunction(() => document.getElementById('status-update').textContent === 'kept', null, { timeout: 5000 }).catch(() => {});
    const proven = `${await page.textContent('#status-update')} / ${await page.textContent('#status-update-detail')}`;
    await page.screenshot({ path: path.join(ARTIFACTS, 'status-proven.png'), fullPage: true });
    add('g', 'Status shows pending (being proven) and proven, with the previous version',
      pending === 'being proven / previous v1.11.0-9-g1234abc' && proven === 'kept / previous v1.11.0-9-g1234abc',
      `${pending} | ${proven}`);

    // h: Upload waits while the image is being proven.
    status = { ...STATUS, update: { state: 'pending', previousVersion: 'v1.11.0-9-g1234abc', canGoBack: true } };
    await page.goto(`${BASE}/update.html`);
    await page.waitForFunction(() => !document.getElementById('fw-held').hidden, null, { timeout: 5000 }).catch(() => {});
    const heldOff = await page.isDisabled('#fw-upload');
    const heldLine = await page.isVisible('#fw-held') ? await page.textContent('#fw-held') : '';
    await page.screenshot({ path: path.join(ARTIFACTS, 'update-held.png'), fullPage: true });
    status = { ...STATUS, update: { state: 'proven', previousVersion: 'v1.11.0-9-g1234abc', canGoBack: true } };
    const reopened = await page.waitForFunction(() => !document.getElementById('fw-upload').disabled
      && document.getElementById('fw-held').hidden, null, { timeout: 8000 }).then(() => true, () => false);
    add('h', 'Upload is off while the image is being proven, says why, and comes back by itself once kept',
      heldOff && heldLine.startsWith('Upload opens once the dome has kept its new firmware') && reopened,
      `off: ${heldOff}; "${heldLine.slice(0, 60)}..."; back on: ${reopened}`);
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
