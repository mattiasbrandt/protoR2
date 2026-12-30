// bench-auto: droid
// Configuration on a firebeetle2: the Flipsky Mini V6 MK5's Settings show
// only while it is the Foot Drive picked, its VESC UART rows only on VESC
// UART, and its picker card carries the heads-up. Introduced by #545 (rows,
// note) on #541/#543/#544/#547's Settings; added by #546, whose runs on a
// faked droid were the only browser evidence before.
//
// PRECONDITION: GET /api/config declares components.footDrive (firebeetle2)
// and the Foot Drive Component Toggle is on (data/configuration.js
// paintFootSettings: the rows need both). NOT ASSESSED otherwise. Writes
// nothing: the guard lets no write through, and nothing is pressed.
//
// WHAT IT PROVES, against the droid's own GET /api/config:
//   a  The MK5's connection row is visible exactly when the saved Foot Drive
//      member is flipsky_vesc. The block around it also shows for the
//      Sabertooth (#580), whose rows sabertooth-and-syren-controls-follow-
//      the-pick.js proves.
//   b  While it is visible, the [data-foot-drive-uart] rows (ESC 2's CAN id,
//      pole pairs, maximum duty) are visible exactly when footDrive.protocol
//      is vesc_uart.
//   c  While those show, ESC 2's id box reads empty with "find" when the
//      saved id is 255, the find value, and the number otherwise.
//   d  The heads-up "Built from the spec. Not yet run on a droid." is on
//      screen in the Component Picker.
//
// WHY A REAL BROWSER. Visible is computed style and layout.
//
// RUN:
//   NODE_PATH=$HOME/.npm/_npx/e41f203b7505f1fb/node_modules \
//     node test/playwright/configuration/foot-drive-settings-follow-the-member.js
//   BASE_URL=http://<board>   (default http://10.0.0.22)   HEADLESS=true   no window
// Self-test: SELFTEST=rows flips the settings block's visibility; a must FAIL.
const lib = require('../_lib/checks.js');

const ARTIFACTS = 'output/playwright/configuration';
const NOTE = 'Built from the spec. Not yet run on a droid.';
const ESC2_CAN_ID_FIND = 255;

let footDrive = null;

const shown = (page, selector) => page.evaluate((sel) => {
  const el = document.querySelector(sel);
  if (!el) return null;
  const box = el.getBoundingClientRect();
  return !el.closest('[hidden]') && getComputedStyle(el).display !== 'none' && box.width > 0 && box.height > 0;
}, selector);

lib.runCheck({
  rule: 'The Flipsky Mini V6 MK5 Settings follow the Foot Drive picked',
  artifactDir: ARTIFACTS,
  selftests: ['rows'],
  precondition: async ({ page }) => {
    const config = await lib.readJson(page, '/api/config');
    footDrive = config?.json?.components?.footDrive || null;
    if (!footDrive || typeof footDrive.protocol !== 'string') return 'GET /api/config declares no components.footDrive.protocol (not a firebeetle2 image)';
    if (config.json?.components?.drive?.enabled !== true) return 'the Foot Drive Component Toggle is off, so the rows are meant to be hidden';
    return null;
  },
  run: async ({ page, report, selftest }) => {
    await lib.loadSurface(page, 'configuration');
    if (selftest === 'rows') {
      await page.evaluate(() => {
        const el = document.getElementById('foot-drive-settings');
        el.hidden = !el.hidden;
      });
    }
    const picked = footDrive.member === 'flipsky_vesc';
    const settings = await shown(page, '#foot-drive-protocol');
    report.add('a', 'the MK5 Settings show exactly when flipsky_vesc is the saved member',
      lib.verdict(settings === picked), `member=${footDrive.member} shown=${settings}`);

    const uart = footDrive.protocol === 'vesc_uart';
    if (settings) {
      const esc2 = await shown(page, '#foot-esc2-can-id');
      const poles = await shown(page, '#foot-pole-pairs');
      const duty = await shown(page, '#foot-max-duty');
      report.add('b', 'the VESC UART rows show exactly on vesc_uart',
        lib.verdict(esc2 === uart && poles === uart && duty === uart),
        `protocol=${footDrive.protocol} esc2=${esc2} poles=${poles} duty=${duty}`);
      if (uart) {
        const box = await page.evaluate(() => {
          const el = document.getElementById('foot-esc2-can-id');
          return { value: el.value, placeholder: el.placeholder };
        });
        const want = footDrive.esc2CanId === ESC2_CAN_ID_FIND ? '' : String(footDrive.esc2CanId);
        report.add('c', 'ESC 2\'s id box reads the saved id, empty with "find" for 255',
          lib.verdict(box.value === want && box.placeholder === 'find'),
          `saved=${footDrive.esc2CanId} value="${box.value}" placeholder="${box.placeholder}"`);
      }
    }

    const note = await page.getByText(NOTE, { exact: true }).first();
    const noteShown = (await note.count()) > 0 && await note.isVisible();
    report.add('d', 'the picker carries the heads-up note', lib.verdict(noteShown), `visible=${noteShown}`);
  },
});
