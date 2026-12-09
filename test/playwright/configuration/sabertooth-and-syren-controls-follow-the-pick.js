// bench-auto: fixture configuration.html
// Configuration on a firebeetle2 that carries the Sabertooth and the SyRen 10
// (#580): which Foot Drive controls show follows the Foot Drive picked, the
// Dome Rotation choice offers both dome products and the SyRen 10 its ways of
// being wired (#607), and a SyRen sharing the wire of a Foot Drive that is not
// fitted says so.
//
// THE DROID. The shared fixture droid is an artoo-esp32, which builds both
// products since #574 but not the Flipsky Mini V6 MK5, so this script answers
// as a firebeetle2 on top of it, in this browser only:
//   - GET /api/identity/components is the fixture's own answer (parsed from
//     include/component_registry.inc), with the rows the firebeetle2 builds
//     (the Flipsky Mini V6 MK5's and the Sabertooth's Board Capability Gates)
//     included and the Foot Drive and Dome Rotation families keyed, as
//     componentRegistryJson() reports them there.
//   - GET /api/config is the fixture's config with components.footDrive and
//     components.domeRotation's member and protocol as docs/api.md "GET
//     /api/config" has them on firebeetle2 (the Flipsky's protocol, ESC 2's
//     id, pole pairs).
//   - POST /api/config takes the Component Toggles, the two members, the
//     SyRen's way of being wired, the Foot Drive's Settings and guided
//     Setup's visit record, answers the config, and answers as configApply()
//     does (src/web/api_config_apply.cpp, docs/api.md): a footDriveBaud off
//     kSabertoothBauds (include/sabertooth_baud.h, read here) is refused with
//     out-of-range; a request that puts the SyRen 10 on the shared wire
//     without the Sabertooth is refused with conflict; and the Foot Drive
//     moved off the Sabertooth while the SyRen shares its wire is saved and
//     moves the SyRen to the dome pin (#607).
// Nothing reaches a droid: the fixture answers everything else.
//
// WHAT IT PROVES, by pressing the picker's cards and the rows' controls:
//   a  The Foot Drive picker offers the Sabertooth as a card that can be picked.
//   b  The hoverboard picked: none of the Foot Drive's Settings show.
//   c  The Sabertooth picked: baud, Swap and Reverse show, the connection and
//      VESC UART rows do not, and the Swap hint shown is the motor one.
//   d  The baud bar offers exactly the rates the droid takes, is lit at the
//      droid's value, and a press sends footDriveBaud and lights the press
//      once the droid has answered.
//   e  The Flipsky Mini V6 MK5 picked: the connection row shows and the baud
//      row does not, and the Swap hint shown is the ESC one.
//   f  The Dome Rotation picker offers the ISDT ESC70 and the SyRen 10.
//   g  The SyRen picked beside a Foot Drive that is not the Sabertooth is
//      saved on the dome pin, and its card offers only that way (#607).
//   h  Both steps say their change waits for the next start, once a pick
//      differs from what the droid started with.
//   k  Beside the Sabertooth the SyRen's card offers both ways, the dome pin
//      lit; a press of the shared wire saves it and lights it.
//   m  The SyRen sharing the wire, Dome Rotation set Not fitted, then the
//      SyRen picked again: the shared wire is still saved and lit, and the
//      pick sent no way (operator 2026-12-09: "it should always highlight the
//      current saved selection").
//   i  The SyRen sharing the wire and the Foot Drive Not fitted: the one line
//      shows; the Foot Drive fitted again: it goes.
//   l  The Foot Drive picked away from the Sabertooth while the SyRen shares
//      its wire: saved, the SyRen moves to the dome pin, and the rewire line
//      shows.
//   j  The Foot Drive saved Not fitted, then Wiring, then back: the picker
//      still lights Not fitted, the saved answer, and not the stored member
//      (operator 2026-12-09 on #606: "it should always highlight the current
//      saved selection"). Wiring hands the picker the config while this
//      page's markup is detached, and a toggle looked up by id there is not
//      found.
//
// WHY A REAL BROWSER. Visible is computed style and layout.
//
// RUN: make pw-fixture DIR=configuration
// Self-test: SELFTEST=rows flips the settings block's visibility; c must FAIL.
const fs = require('node:fs');
const path = require('node:path');
const lib = require('../_lib/checks.js');

const ARTIFACTS = 'output/playwright/configuration';
const REPO = path.resolve(__dirname, '..', '..', '..');

// The rates the droid takes, from the header the firmware builds them from.
const BAUDS = (() => {
  const source = fs.readFileSync(path.join(REPO, 'include', 'sabertooth_baud.h'), 'utf8');
  const match = /kSabertoothBauds\[\]\s*=\s*\{([^}]*)\}/.exec(source);
  if (!match) throw new Error('include/sabertooth_baud.h: kSabertoothBauds not found');
  return match[1].split(',').map((rate) => rate.trim()).filter(Boolean);
})();
// What the mocked droid says when it refuses the SyRen, as a sentinel: the
// page shows the droid's sentence as the droid said it (#587), and no row
// should ever reach it, since the page offers the shared wire only beside the
// Sabertooth (#607). The firmware's own sentences are its copy
// (src/web/api_config_apply.cpp) and are never written into a web test (#587,
// #601): a sentinel proves the relay without pinning their words.
const DOME_REFUSAL = 'droid sentence: dome refused';
const FIREBEETLE_GATES = ['PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC', 'PA_CAP_DRIVE_BACKEND_SABERTOOTH'];
const KEYED = { foot_drive: 'ftd_member', dome_rotation: 'drot_member' };

const shown = (page, selector) => page.evaluate((sel) => {
  const el = document.querySelector(sel);
  if (!el) return null;
  const box = el.getBoundingClientRect();
  return !el.closest('[hidden], .hidden') && getComputedStyle(el).display !== 'none' && box.width > 0 && box.height > 0;
}, selector);

const card = (family, option) =>
  `.component-picker[data-component-family="${family}"] .component-plate[data-option="${option}"] .component-card`;

// A refusal in the droid's envelope.
const refuse = (route, field, reason, error, accepts = null) => route.fulfill({
  status: 400,
  json: { ok: false, error, field, reason, ...(accepts ? { accepts } : {}) },
});

// The firebeetle2 on top of the fixture's answers.
const installDroid = async (page) => {
  const lineup = (await lib.readJson(page, '/api/identity/components')).json;
  const config = (await lib.readJson(page, '/api/config')).json;
  if (!lineup?.parts || !config?.components) throw new Error('the fixture answered no lineup or no config');
  lineup.parts.forEach((part) => {
    if (FIREBEETLE_GATES.includes(part.board_capability)) part.included = true;
  });
  lineup.categories.forEach((category) => {
    if (KEYED[category.id]) category.member_key = KEYED[category.id];
  });
  config.components.footDrive = {
    member: 'hoverboard', activeMember: 'hoverboard', protocol: 'rc_pwm', esc2CanId: 255, polePairs: 15, baud: BAUDS[0],
  };
  config.components.domeRotation = {
    ...config.components.domeRotation, enabled: true, member: 'isdt_esc70', activeMember: 'isdt_esc70',
    protocol: 'de_packet_serial', activeProtocol: 'rc_pwm',
  };
  config.drive = { ...config.drive, footSwap: false, footReverseLeft: false, footReverseRight: false };
  const posts = [];

  await page.route('**/api/identity/components', (route) => route.fulfill({ json: lineup }));
  await page.route('**/api/config', async (route) => {
    const request = route.request();
    if (request.method() === 'GET') return route.fulfill({ json: config });
    const form = lib.formOf(request.postData());
    posts.push(form);
    const foot = config.components.footDrive;
    const dome = config.components.domeRotation;
    const nextFoot = form.footDriveMember ?? foot.member;
    const nextDome = form.domeRotationMember ?? dome.member;
    let nextWire = form.domeRotationProtocol ?? dome.protocol;
    if (form.footDriveBaud !== undefined && !BAUDS.includes(form.footDriveBaud)) {
      return refuse(route, 'footDriveBaud', 'out-of-range', `footDriveBaud ${form.footDriveBaud} is not one this droid takes.`, BAUDS.join(','));
    }
    if (nextDome === 'syren10' && nextWire === 'de_packet_serial' && nextFoot !== 'sabertooth_2x32') {
      const domeSent = form.domeRotationMember !== undefined || form.domeRotationProtocol !== undefined;
      if (domeSent) return refuse(route, 'domeRotationProtocol', 'conflict', DOME_REFUSAL);
      if (form.footDriveMember !== undefined) nextWire = 'rc_pwm';
    }
    foot.member = nextFoot;
    dome.member = nextDome;
    dome.protocol = nextWire;
    if (form.footDriveBaud !== undefined) foot.baud = form.footDriveBaud;
    if (form.footDriveProtocol !== undefined) foot.protocol = form.footDriveProtocol;
    ['footSwap', 'footReverseLeft', 'footReverseRight'].forEach((field) => {
      if (form[field] !== undefined) config.drive[field] = form[field] === 'true';
    });
    Object.entries(form).forEach(([field, value]) => {
      if (!field.startsWith('enable')) return;
      const key = field.charAt(6).toLowerCase() + field.slice(7);
      if (config.components[key]) config.components[key].enabled = value === 'true';
    });
    return route.fulfill({ json: config });
  });
  return { config, posts };
};

lib.runCheck({
  rule: 'The Sabertooth and SyRen controls follow the products picked',
  artifactDir: ARTIFACTS,
  selftests: ['rows'],
  run: async ({ page, report, selftest }) => {
    await lib.landNeutral(page);
    const droid = await installDroid(page);
    await lib.loadSurface(page, 'configuration');
    const settled = () => page.waitForTimeout(600);
    const pick = async (family, option) => {
      await page.locator(card(family, option)).click();
      await settled();
    };
    const rows = async () => ({
      block: await shown(page, '#foot-drive-settings'),
      connection: await shown(page, '#foot-drive-protocol'),
      baud: await shown(page, '#foot-drive-baud'),
      swap: await shown(page, '#foot-swap'),
      reverse: (await shown(page, '#foot-reverse-left')) && (await shown(page, '#foot-reverse-right')),
      uart: await shown(page, '#foot-pole-pairs'),
      escHint: await shown(page, '#foot-drive-settings .hint[data-foot-drive-connection]'),
      motorHint: await shown(page, '#foot-drive-settings .hint[data-foot-drive-serial]'),
    });

    const sabertooth = page.locator(card('foot_drive', 'sabertooth_2x32'));
    const offered = (await sabertooth.count()) === 1 && await sabertooth.isEnabled();
    report.add('a', 'the Foot Drive picker offers the Sabertooth to pick', lib.verdict(offered), `card=${await sabertooth.count()} enabled=${offered}`);

    const onHoverboard = await rows();
    report.add('b', 'the hoverboard picked: no Foot Drive Settings show', lib.verdict(onHoverboard.block === false),
      JSON.stringify(onHoverboard));

    await pick('foot_drive', 'sabertooth_2x32');
    if (selftest === 'rows') {
      await page.evaluate(() => {
        const el = document.getElementById('foot-drive-settings');
        el.hidden = !el.hidden;
      });
    }
    const onSabertooth = await rows();
    report.add('c', 'the Sabertooth picked: baud, Swap and Reverse show, the connection does not, the motor hint',
      lib.verdict(onSabertooth.block && onSabertooth.baud && onSabertooth.swap && onSabertooth.reverse
        && !onSabertooth.connection && !onSabertooth.uart && onSabertooth.motorHint && !onSabertooth.escHint),
      JSON.stringify(onSabertooth));
    await page.locator('[data-setup-step="drive"]').screenshot({ path: `${ARTIFACTS}/sabertooth-picked.png` });

    const lit = () => page.evaluate(() => [...document.querySelectorAll('#foot-drive-baud button[aria-checked="true"]')]
      .map((button) => button.dataset.value));
    const offeredBauds = await page.evaluate(() => [...document.querySelectorAll('#foot-drive-baud button')]
      .map((button) => button.dataset.value));
    const before = await lit();
    const target = BAUDS[2];
    const sentBefore = droid.posts.length;
    await page.locator(`#foot-drive-baud button[data-value="${target}"]`).click();
    await settled();
    const after = await lit();
    const sent = droid.posts.slice(sentBefore).some((form) => form.footDriveBaud === target);
    report.add('d', 'the baud bar offers the droid\'s rates, is lit at its value, and a press saves and lights the rate',
      lib.verdict(offeredBauds.join() === BAUDS.join() && before.join() === BAUDS[0] && sent && after.join() === target),
      `offered=${offeredBauds} bauds=${BAUDS} before=${before} sent=${sent} after=${after}`);

    await pick('foot_drive', 'flipsky_vesc');
    const onFlipsky = await rows();
    report.add('e', 'the Flipsky Mini V6 MK5 picked: the connection shows, the baud does not, the ESC hint',
      lib.verdict(onFlipsky.block && onFlipsky.connection && !onFlipsky.baud && onFlipsky.swap && onFlipsky.escHint && !onFlipsky.motorHint),
      JSON.stringify(onFlipsky));

    const esc70 = page.locator(card('dome_rotation', 'isdt_esc70'));
    const syren = page.locator(card('dome_rotation', 'syren10'));
    const both = (await esc70.count()) === 1 && (await syren.count()) === 1 && await syren.isEnabled();
    report.add('f', 'the Dome Rotation picker offers the ISDT ESC70 and the SyRen 10', lib.verdict(both),
      `esc70=${await esc70.count()} syren=${await syren.count()}`);

    // The SyRen's way of being wired, as its card shows it.
    const ways = () => page.evaluate(() => {
      const plate = document.querySelector('.component-picker[data-component-family="dome_rotation"] .component-plate[data-option="syren10"]');
      const block = plate?.querySelector('.component-sub');
      return {
        offered: [...(block?.querySelectorAll('button[data-variant]') || [])].map((button) => button.dataset.variant),
        lit: block?.querySelector('button[data-variant][aria-checked="true"]')?.dataset.variant ?? null,
      };
    });
    const domeLine = () => page.evaluate(() => {
      const line = document.querySelector('[data-pick-feedback="domerot"]');
      return { text: line.textContent, error: line.classList.contains('error') };
    });

    await pick('dome_rotation', 'syren10');
    const onFlipskyWays = await ways();
    const onFlipskyLine = await domeLine();
    const onFlipskyDome = { ...droid.config.components.domeRotation };
    report.add('g', 'the SyRen beside another Foot Drive saves on the dome pin, offering only that way',
      lib.verdict(onFlipskyDome.member === 'syren10' && onFlipskyDome.protocol === 'rc_pwm'
        && onFlipskyWays.offered.length === 0
        && !onFlipskyLine.error),
      `saved=${onFlipskyDome.member}/${onFlipskyDome.protocol} ways=${JSON.stringify(onFlipskyWays)} line="${onFlipskyLine.text}"`);
    await page.locator('[data-setup-step="domerot"]').screenshot({ path: `${ARTIFACTS}/syren-dome-pin-only.png` });

    await pick('foot_drive', 'sabertooth_2x32');
    const waits = await page.evaluate(() => ['drive', 'domerot'].map((step) => {
      const note = document.querySelector(`[data-setup-step="${step}"] [data-apply-timing]`);
      return Boolean(note && !note.classList.contains('hidden') && note.dataset.applies === 'at-reboot'
        && note.dataset.pending === 'true' && note.textContent.trim() !== '');
    }));
    report.add('h', 'both steps say the pick waits for the next start', lib.verdict(waits.every(Boolean)),
      `drive=${waits[0]} domerot=${waits[1]}`);

    const besideSabertooth = await ways();
    const sentBeforeWay = droid.posts.length;
    // Centred first: scrolled only into view, the button sits under the
    // shell's sticky status bar, which takes the click.
    const sharedWay = page.locator('.component-picker[data-component-family="dome_rotation"] button[data-variant="de_packet_serial"]');
    await sharedWay.evaluate((el) => el.scrollIntoView({ block: 'center' }));
    await sharedWay.click();
    await settled();
    const sentWay = droid.posts.slice(sentBeforeWay).some((form) => form.domeRotationProtocol === 'de_packet_serial');
    const afterPress = await ways();
    report.add('k', 'beside the Sabertooth both ways show, the dome pin lit, and a press saves and lights the shared wire',
      lib.verdict(besideSabertooth.offered.length === 2 && besideSabertooth.offered.includes('de_packet_serial')
        && besideSabertooth.lit === 'rc_pwm'
        && sentWay && afterPress.lit === 'de_packet_serial'),
      `before=${JSON.stringify(besideSabertooth)} sent=${sentWay} after=${JSON.stringify(afterPress)}`);
    await page.locator('[data-setup-step="domerot"]').screenshot({ path: `${ARTIFACTS}/syren-both-ways.png` });

    await pick('dome_rotation', 'not-fitted');
    const domeOff = droid.config.components.domeRotation.enabled === false;
    const sentBeforeRefit = droid.posts.length;
    await pick('dome_rotation', 'syren10');
    const refitSentWay = droid.posts.slice(sentBeforeRefit).some((form) => form.domeRotationProtocol !== undefined);
    const refit = { ...droid.config.components.domeRotation };
    const refitWays = await ways();
    report.add('m', 'the sharing SyRen set Not fitted and picked again keeps the shared wire, saved and lit',
      lib.verdict(domeOff && refit.enabled === true && refit.member === 'syren10' && refit.protocol === 'de_packet_serial'
        && !refitSentWay && refitWays.lit === 'de_packet_serial'),
      `off=${domeOff} saved=${refit.member}/${refit.protocol} sentWay=${refitSentWay} lit=${refitWays.lit}`);

    const lineBefore = await shown(page, '#dome-rotation-needs-feet');
    await pick('foot_drive', 'not-fitted');
    const lineOn = await shown(page, '#dome-rotation-needs-feet');
    await page.locator('#dome-rotation-needs-feet').screenshot({ path: `${ARTIFACTS}/syren-without-feet.png` });
    await pick('foot_drive', 'sabertooth_2x32');
    const lineAfter = await shown(page, '#dome-rotation-needs-feet');
    report.add('i', 'the SyRen sharing the wire with the Foot Drive not fitted says so, and only then',
      lib.verdict(lineBefore === false && lineOn === true && lineAfter === false),
      `fitted=${lineBefore} notFitted=${lineOn} fittedAgain=${lineAfter}`);

    const rewireBefore = await shown(page, '#dome-rotation-rewire');
    await pick('foot_drive', 'hoverboard');
    const moved = { ...droid.config.components.domeRotation };
    const rewireOn = await shown(page, '#dome-rotation-rewire');
    const movedWays = await ways();
    report.add('l', 'the Foot Drive moved off the Sabertooth moves the sharing SyRen to the dome pin and says to rewire it',
      lib.verdict(droid.config.components.footDrive.member === 'hoverboard' && moved.protocol === 'rc_pwm'
        && rewireBefore === false && rewireOn === true && movedWays.offered.length === 0),
      `foot=${droid.config.components.footDrive.member} wire=${moved.protocol} rewire=${rewireBefore}->${rewireOn} ways=${JSON.stringify(movedWays)}`);
    await page.locator('[data-setup-step="domerot"]').screenshot({ path: `${ARTIFACTS}/syren-moved-to-pin.png` });

    const litIn = (family) => page.evaluate((fam) =>
      document.querySelector(`.component-picker[data-component-family="${fam}"] .component-plate.is-chosen`)?.dataset.option ?? null, family);
    await pick('foot_drive', 'not-fitted');
    const savedOff = droid.config.components.drive.enabled === false;
    const litBefore = await litIn('foot_drive');
    await lib.openSurface(page, 'wiring');
    await page.waitForFunction(() => /wire/.test(document.querySelector('#wiring-wires-summary')?.textContent || ''), null, { timeout: 15000 });
    await lib.openSurface(page, 'configuration');
    await settled();
    const litBack = await litIn('foot_drive');
    report.add('j', 'the Foot Drive saved Not fitted still lights Not fitted after Wiring and back',
      lib.verdict(savedOff && litBefore === 'not-fitted' && litBack === 'not-fitted'),
      `saved enabled=${droid.config.components.drive.enabled} before=${litBefore} back=${litBack}`);
  },
  allow: (entry) => entry.method === 'POST' && entry.path === '/api/config',
});
