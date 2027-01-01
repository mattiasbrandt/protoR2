// bench-auto: fixture firmware.html
// The body's Firmware page uploads a firmware image and waits out the restart
// exactly as before its upload and wait moved into the shared update flow
// (data/update_flow.js, shared with the dome firmware's Update page, #638).
//
// PRECONDITION: the fixture droid (FIXTURE=1). The upload is answered here,
// in the browser, and never reaches a board; on a real droid this would flash
// it, so the script refuses to run there.
//
// WHAT IT PROVES.
//   a  Upload posts one multipart body to /upload/firmware with the image in
//      its `firmware` field.
//   b  After a 200 the page waits for /api/status, and on its answer reloads
//      and says the firmware was updated.
//   c  A refused upload shows the controller's own message, and the page does
//      not wait for a restart.
//
// RUN: make pw-fixture DIR=firmware
// Self-test: SELFTEST=nowait answers the upload 500; b must FAIL.
const lib = require('../_lib/checks.js');

const ARTIFACTS = 'output/playwright/firmware';
const IMAGE = { name: 'firmware.bin', mimeType: 'application/octet-stream', buffer: Buffer.alloc(4096, 0xe9) };

const upload = async (page, status, body) => {
  const posts = [];
  await page.route('**/upload/firmware', async (route) => {
    const request = route.request();
    posts.push({ type: request.headers()['content-type'] || '', body: request.postDataBuffer() || Buffer.alloc(0) });
    await route.fulfill({ status, contentType: 'application/json', body: JSON.stringify(body) });
  });
  await page.setInputFiles('#fw-file', IMAGE);
  await page.click('#upload-fw-button');
  await page.click('.question-yes');
  return posts;
};

lib.runCheck({
  rule: 'The Firmware page uploads and waits for the restart as before',
  artifactDir: ARTIFACTS,
  selftests: ['nowait'],
  precondition: async () => (process.env.FIXTURE === '1' ? null : 'an upload here would flash the droid; run it with FIXTURE=1'),
  run: async ({ page, report, selftest, openPage }) => {
    await lib.loadSurface(page, 'firmware');
    const okBody = { ok: true, result: 'ok', bytes: 4096, minHeapFree: 40000, durationMs: 900 };
    const posts = await upload(page, selftest === 'nowait' ? 500 : 200, selftest === 'nowait' ? { ok: false, error: 'update failed' } : okBody);
    await page.waitForTimeout(500);
    const sent = posts[0];
    const multipart = Boolean(sent) && sent.type.startsWith('multipart/form-data') &&
      sent.body.includes('name="firmware"; filename="firmware.bin"');
    report.add('a', 'One multipart POST to /upload/firmware, field firmware', lib.verdict(posts.length === 1 && multipart),
      `${posts.length} POST(s)${sent ? `, ${sent.type.split(';')[0]}` : ''}`);

    const updated = await page.waitForFunction(
      () => /Firmware updated successfully/.test((document.getElementById('fw-feedback') || {}).textContent || ''),
      null, { timeout: 15000 }).then(() => true, () => false);
    await page.screenshot({ path: `${ARTIFACTS}/after-upload.png` });
    report.add('b', 'Waits for /api/status, reloads, says it updated', lib.verdict(updated),
      updated ? 'reloaded with the success line' : 'no success line within 15 s');

    const second = await openPage();
    await lib.loadSurface(second.page, 'firmware');
    await upload(second.page, 413, { ok: false, error: 'firmware image is larger than the app partition', result: 'too long' });
    await second.page.waitForTimeout(500);
    const text = await second.page.textContent('#fw-feedback');
    const waiting = await second.page.textContent('#fw-status');
    report.add('c', 'A refusal shows its message and does not wait',
      lib.verdict(/larger than the app partition/.test(text) && !/Waiting|Reconnecting/.test(waiting || '')),
      `feedback "${(text || '').trim()}"`);
  },
});
