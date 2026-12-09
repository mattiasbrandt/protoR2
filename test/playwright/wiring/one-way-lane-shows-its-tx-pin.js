// bench-auto: fixture wiring.html
// On Wiring, a lane whose product reads nothing back shows its TX pin only,
// and a Dome Rotation product on packet serial is on the Foot Drive's lane
// (#582). The rule is read off the fitted product's Component Protocol
// (data/wiring.js loomRows(), fittedProducts()), never off its id.
//
// THE DROID. The shared fixture droid (../_lib/fixture_routes.js) is an
// artoo-esp32, which builds the Sabertooth 2x32 and the SyRen 10 (#574). This
// script answers GET /api/config itself, in this browser only, so it can pick
// the Foot Drive and the Dome Rotation product and reload between them. The
// board is the staged image's: an image carrying the product wiring cards is
// the default set, firebeetle2, and there the drive lane's pins are
// firebeetle2's; an image with none is the legacy set, artoo-esp32. Both
// boards' pins are read from include/config.h, never typed here.
//
// WHAT IT PROVES, with the Sabertooth and the SyRen 10 fitted, then the
// hoverboard and the ISDT ESC70:
//   a  The drawing's drive wire names the TX pin and no RX pin, and is drawn
//      as one line, not a pair.
//   b  The links table's drive row names the TX pin and no RX pin.
//   c  (cards image only) The Sabertooth's card Pins name the TX pin only.
//   d  (cards image only) The SyRen's links row is on the drive lane's
//      output, not Dome Rotation's own, and names the TX pin only.
//   e  (cards image only) The SyRen's card Pins name the TX pin only.
//   f  The hoverboard fitted: the drive wire and row name both pins again,
//      drawn as a pair.
//   g  (cards image only) The ISDT ESC70 fitted: its links row is on Dome
//      Rotation's own output.
//   h  The Sabertooth and the SyRen 10 fitted: the drive wire forks to two
//      boxes, the Sabertooth at address 128 and the SyRen at 129, and the
//      line under the wire names both products (#606).
//   i  The Foot Drive not fitted with the SyRen bound: the drive wire is still
//      drawn, to the SyRen only, with no address on its one box, and its note
//      says what the SyRen's links row says (cards image; the legacy image
//      has no such row, and there the note is only required) (#606).
//
// RUN, the default set: make pw-fixture DIR=wiring
// The legacy set:
//   python3 tools/stage_fsdata.py --set legacy --out /tmp/stage-legacy --serve <port>
//   NODE_PATH=$HOME/.npm/_npx/e41f203b7505f1fb/node_modules FIXTURE=1 HEADLESS=true \
//     BASE_URL=http://127.0.0.1:<port> node test/playwright/wiring/one-way-lane-shows-its-tx-pin.js
// Self-tests: SELFTEST=rx writes an RX pin into the drive wire, and a must
// FAIL; SELFTEST=fork drops the SyRen's box from the forked wire, and h must
// FAIL.
const fs = require('node:fs');
const path = require('node:path');
const lib = require('../_lib/checks.js');

const ARTIFACTS = 'output/playwright/wiring';
const REPO = path.resolve(__dirname, '..', '..', '..');

// The drive lane's pins per board, from the header the firmware builds them
// from: each PIN_DRIVE_* belongs to the PA_BOARD branch above it.
const DRIVE_PINS = (() => {
  const source = fs.readFileSync(path.join(REPO, 'include', 'config.h'), 'utf8');
  const pins = {};
  for (const match of source.matchAll(/constexpr uint8_t PIN_DRIVE_(TX|RX) = (\d+);/g)) {
    const before = source.slice(0, match.index);
    const branch = [...before.matchAll(/PA_BOARD == PA_BOARD_(ARTOO_ESP32|FIREBEETLE2)/g)].pop();
    if (!branch) throw new Error(`include/config.h: PIN_DRIVE_${match[1]} sits under no board`);
    const board = branch[1] === 'ARTOO_ESP32' ? 'artoo_esp32' : 'firebeetle2';
    pins[board] = { ...pins[board], [match[1].toLowerCase()]: Number(match[2]) };
  }
  ['artoo_esp32', 'firebeetle2'].forEach((board) => {
    if (!Number.isInteger(pins[board]?.tx) || !Number.isInteger(pins[board]?.rx)) {
      throw new Error(`include/config.h: no drive pins for ${board}`);
    }
  });
  return pins;
})();

const KEYED = { foot_drive: 'ftd_member', dome_rotation: 'drot_member' };

const installDroid = async (page) => {
  const cards = await page.evaluate(() => document.getElementById('wiring-product-cards') !== null);
  const board = cards ? 'firebeetle2' : 'artoo_esp32';
  const identity = (await lib.readJson(page, '/api/identity')).json;
  const lineup = (await lib.readJson(page, '/api/identity/components')).json;
  const config = (await lib.readJson(page, '/api/config')).json;
  if (!identity?.board_lanes?.drive || !lineup?.parts || !config?.components) {
    throw new Error('the fixture answered no drive lane, no lineup or no config');
  }
  identity.board = board;
  identity.board_lanes.drive = { ...identity.board_lanes.drive, ...DRIVE_PINS[board] };
  lineup.categories.forEach((category) => {
    if (KEYED[category.id]) category.member_key = KEYED[category.id];
  });
  config.components.drive.enabled = true;
  config.components.domeRotation.enabled = true;
  const pick = (foot, dome, { feetFitted = true } = {}) => {
    config.components.drive.enabled = feetFitted;
    config.components.footDrive = { ...config.components.footDrive, member: foot, activeMember: foot };
    config.components.domeRotation = { ...config.components.domeRotation, member: dome, activeMember: dome };
  };
  await page.route('**/api/identity', (route) => route.fulfill({ json: identity }));
  await page.route('**/api/identity/components', (route) => route.fulfill({ json: lineup }));
  await page.route('**/api/config', (route) =>
    (route.request().method() === 'GET' ? route.fulfill({ json: config }) : route.fallback()));
  return { board, cards, pins: DRIVE_PINS[board], pick };
};

// What the page says about the drive lane, the SyRen's row and both cards.
const read = (page) => page.evaluate(() => {
  const text = (el) => (el ? el.textContent.replace(/\s+/g, ' ').trim() : null);
  const wire = document.querySelector('.wd-link[data-wire="drive"]');
  const row = (key) => document.querySelector(`#wiring-parts-table tr[data-link="${key}"]`);
  const cells = (key) => (row(key) ? [...row(key).children].map(text) : null);
  const pins = (id) => text(document.querySelector(`#wiring-products .wcard[data-product="${id}"] .wcard-pins`));
  // A pair has an arrow back to the board besides one per box; a wire that
  // forks to two boxes has two arrows and is still one line (#606).
  const boxes = wire ? [...wire.querySelectorAll('.wd-box')].map((box) => {
    const name = box.nextElementSibling;
    return `${text(name)} | ${text(name?.nextElementSibling)}`;
  }) : [];
  return {
    wire: text(wire?.querySelector('.wd-bus')),
    pair: wire ? wire.querySelectorAll('.wd-arrow').length > boxes.length : null,
    boxes,
    fork: wire ? wire.querySelectorAll('.wd-fork').length : 0,
    notes: wire ? [...wire.querySelectorAll('.wd-note')].map(text) : [],
    drive: cells('drive'),
    syren: cells('product:syren10'),
    // The SyRen's links row as paper joins it (partsSheetHtml()): its wire
    // cell, then the note under its output.
    syrenSays: row('product:syren10')
      ? [text(row('product:syren10').children[2]), text(row('product:syren10').children[1]?.querySelector('.parts-detail'))]
        .filter(Boolean).join(' · ')
      : null,
    esc70: cells('product:isdt_esc70'),
    sabertoothPins: pins('sabertooth_2x32'),
    syrenPins: pins('syren10'),
  };
});

const txOnly = (said, pins) => typeof said === 'string'
  && new RegExp(`\\bTX ${pins.tx}\\b`).test(said) && !/\bRX\b/.test(said) && !new RegExp(`\\b${pins.rx}\\b`).test(said);
const bothWays = (said, pins) => typeof said === 'string'
  && new RegExp(`\\bTX ${pins.tx}\\b`).test(said) && new RegExp(`\\bRX ${pins.rx}\\b`).test(said);

lib.runCheck({
  rule: 'Wiring: a one-way lane shows its TX pin only, and the SyRen 10 on packet serial is on the Foot Drive\'s lane',
  artifactDir: ARTIFACTS,
  selftests: ['rx', 'fork'],
  run: async ({ page, report, selftest }) => {
    await lib.landNeutral(page);
    await lib.loadSurface(page, 'wiring');
    const droid = await installDroid(page);
    const painted = async () => {
      await page.reload({ waitUntil: 'domcontentloaded' });
      await page.waitForFunction(() => /wire/.test(document.querySelector('#wiring-wires-summary')?.textContent || ''), null, { timeout: 15000 });
      await page.waitForSelector('#wiring-parts-table tr[data-link="drive"]', { timeout: 15000 });
      await page.waitForTimeout(400);
    };
    const notHere = 'this image carries no product wiring cards (legacy set)';

    droid.pick('sabertooth_2x32', 'syren10');
    await painted();
    if (selftest === 'rx') {
      await page.evaluate((rx) => {
        const bus = document.querySelector('.wd-link[data-wire="drive"] .wd-bus');
        bus.appendChild(document.createTextNode(` / RX ${rx}`));
      }, droid.pins.rx);
    }
    if (selftest === 'fork') {
      await page.evaluate(() => {
        const boxes = document.querySelectorAll('.wd-link[data-wire="drive"] .wd-box');
        boxes[boxes.length - 1]?.remove();
      });
    }
    const serial = await read(page);
    await page.locator('#wiring-wires').screenshot({ path: `${ARTIFACTS}/one-way-lane-${droid.board}.png` });
    report.add('h', 'the drive wire forks to the Sabertooth at 128 and the SyRen 10 at 129, and names both',
      lib.verdict(serial.fork === 1 && serial.boxes.length === 2
        && /^Sabertooth.*address 128$/.test(serial.boxes[0]) && /^SyRen 10.*address 129$/.test(serial.boxes[1])
        && /Sabertooth 2x32/.test(serial.notes[0]) && /SyRen 10/.test(serial.notes[0])),
      `boxes=${JSON.stringify(serial.boxes)} fork=${serial.fork} notes=${JSON.stringify(serial.notes)}`);
    const pinWord = `${droid.board} TX ${droid.pins.tx}`;
    report.add('a', `the drive wire names its TX pin only, one line (${pinWord})`,
      lib.verdict(txOnly(serial.wire, droid.pins) && serial.pair === false), `wire="${serial.wire}" pair=${serial.pair}`);
    report.add('b', 'the drive row names its TX pin only',
      lib.verdict(txOnly(serial.drive?.[2], droid.pins)), `row=${JSON.stringify(serial.drive)}`);
    if (droid.cards) {
      report.add('c', 'the Sabertooth\'s card Pins name its TX pin only',
        lib.verdict(txOnly(serial.sabertoothPins, droid.pins)), `pins="${serial.sabertoothPins}"`);
      report.add('d', 'the SyRen\'s row is on the drive lane\'s output, TX pin only',
        lib.verdict(serial.syren !== null && serial.syren[1] === serial.drive?.[1] && txOnly(serial.syren[2], droid.pins)),
        `syren=${JSON.stringify(serial.syren)} drive=${JSON.stringify(serial.drive)}`);
      report.add('e', 'the SyRen\'s card Pins name the drive lane\'s TX pin only',
        lib.verdict(txOnly(serial.syrenPins, droid.pins)), `pins="${serial.syrenPins}"`);
    } else {
      ['c', 'd', 'e'].forEach((id) => report.add(id, 'product wiring cards', lib.NOT_ASSESSED, notHere));
    }

    droid.pick('sabertooth_2x32', 'syren10', { feetFitted: false });
    await painted();
    const stops = await read(page);
    await page.locator('#wiring-wires').screenshot({ path: `${ARTIFACTS}/stops-only-${droid.board}.png` });
    const saysAsTable = droid.cards
      ? stops.syrenSays !== null && stops.notes.length === 1 && stops.notes[0] === stops.syrenSays
      : stops.notes.length === 1 && stops.notes[0] !== '';
    report.add('i', 'the Foot Drive not fitted: the drive wire goes to the SyRen only, as its links row reads',
      lib.verdict(txOnly(stops.wire, droid.pins) && stops.fork === 0 && stops.boxes.length === 1
        && /^SyRen 10 \| /.test(stops.boxes[0]) && !/address/.test(stops.boxes[0]) && saysAsTable),
      `wire="${stops.wire}" boxes=${JSON.stringify(stops.boxes)} notes=${JSON.stringify(stops.notes)} row="${stops.syrenSays}"`);

    droid.pick('hoverboard', 'isdt_esc70');
    await painted();
    const twoWay = await read(page);
    report.add('f', 'the hoverboard fitted: the drive wire and row name both pins, drawn as a pair',
      lib.verdict(bothWays(twoWay.wire, droid.pins) && bothWays(twoWay.drive?.[2], droid.pins) && twoWay.pair === true),
      `wire="${twoWay.wire}" pair=${twoWay.pair} row=${JSON.stringify(twoWay.drive)}`);
    if (droid.cards) {
      report.add('g', 'the ISDT ESC70 fitted: its row is on Dome Rotation\'s own output',
        lib.verdict(twoWay.esc70 !== null && twoWay.esc70[1] !== twoWay.drive?.[1] && twoWay.esc70[1] !== ''),
        `esc70=${JSON.stringify(twoWay.esc70)}`);
    } else {
      report.add('g', 'product wiring cards', lib.NOT_ASSESSED, notHere);
    }
  },
});
