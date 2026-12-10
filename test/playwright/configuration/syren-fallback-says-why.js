// bench-auto: fixture configuration.html
// Configuration on a droid whose SyRen 10 is stored sharing the Sabertooth's
// wire in a pair the boot will not run (#614): the boot ran it on the dome
// pin (domeRotationBindMember(), #612), and GET /api/config says why
// (components.domeRotation.activeFallback) beside the same rule over the saved
// Settings (components.domeRotation.fallback, docs/api.md).
//
// THE DROID. The shared fixture droid is an artoo-esp32, which carries the
// Sabertooth and the SyRen 10 since #574. This script answers on top of it,
// in this browser only:
//   - GET /api/identity/components is the fixture's own answer, with the Foot
//     Drive and Dome Rotation families keyed, as componentRegistryJson()
//     reports them where a member Setting exists.
//   - GET /api/config is the fixture's config with components.footDrive and
//     components.domeRotation as the state under test sets them.
//   - POST /api/config saves footDriveBaud and answers the config, with
//     `fallback` judged again over what is saved, as sendConfigSnapshot()
//     does: a SyRen on the shared wire beside no Sabertooth, or above 38400.
//     The mock holds the rule because the droid does; the page under test
//     must not.
// Nothing reaches a droid: the fixture answers everything else.
//
// WHAT IT PROVES:
//   a  Booted on the dome pin for the baud: the Dome Rotation step is not
//      waiting for a restart, and the note says why, naming the saved rate.
//   b  38400 pressed: the note goes and the step waits for a restart.
//   c  Booted on the dome pin with no Sabertooth: not waiting, the note shows.
//   d  No fallback, the SyRen pressed onto the shared wire since the boot:
//      the step waits for a restart and the note does not show.
//
// WHY A REAL BROWSER. Visible is computed style and layout.
//
// RUN: make pw-fixture DIR=configuration
// Self-test: SELFTEST=waiting drops activeFallback from the droid's answer;
// a must FAIL.
const lib = require('../_lib/checks.js');

const ARTIFACTS = 'output/playwright/configuration';
const KEYED = { foot_drive: 'ftd_member', dome_rotation: 'drot_member' };

const shown = (page, selector) => page.evaluate((sel) => {
  const el = document.querySelector(sel);
  if (!el) return null;
  const box = el.getBoundingClientRect();
  return !el.closest('[hidden], .hidden') && getComputedStyle(el).display !== 'none' && box.width > 0 && box.height > 0;
}, selector);

// The droid's rule over the saved pair, as the mock's answer to a save.
const savedVerdict = (config) => {
  const { footDrive, domeRotation } = config.components;
  if (domeRotation.member !== 'syren10' || domeRotation.protocol !== 'de_packet_serial') return undefined;
  if (footDrive.member !== 'sabertooth_2x32') return 'no_sabertooth';
  return Number(footDrive.baud) > 38400 ? 'baud_too_fast' : undefined;
};

const installDroid = async (page, selftest) => {
  const lineup = (await lib.readJson(page, '/api/identity/components')).json;
  const base = (await lib.readJson(page, '/api/config')).json;
  if (!lineup?.parts || !base?.components) throw new Error('the fixture answered no lineup or no config');
  lineup.categories.forEach((category) => {
    if (KEYED[category.id]) category.member_key = KEYED[category.id];
  });
  const droid = { config: null };
  // One boot: what is saved, and what the droid started with.
  droid.boot = ({ foot, baud, wire, activeProtocol, activeFallback }) => {
    const config = structuredClone(base);
    // Dome Rotation and the Foot Drive fitted, and started fitted: no toggle
    // waits, so the step's notice is the wire's alone.
    config.activeToggles = [...new Set([...(config.activeToggles || []), 'drive', 'domeRotation'])];
    config.components.drive = { ...config.components.drive, enabled: true };
    config.components.footDrive = { member: foot, activeMember: foot, baud };
    config.components.domeRotation = {
      ...config.components.domeRotation, enabled: true, member: 'syren10', activeMember: 'syren10',
      protocol: wire, activeProtocol,
    };
    if (activeFallback && selftest !== 'waiting') config.components.domeRotation.activeFallback = activeFallback;
    const fallback = savedVerdict(config);
    if (fallback) config.components.domeRotation.fallback = fallback;
    droid.config = config;
  };
  await page.route('**/api/identity/components', (route) => route.fulfill({ json: lineup }));
  await page.route('**/api/config', async (route) => {
    const request = route.request();
    const config = droid.config;
    if (request.method() === 'GET') return route.fulfill({ json: config });
    const form = lib.formOf(request.postData());
    if (form.footDriveBaud !== undefined) config.components.footDrive.baud = form.footDriveBaud;
    delete config.components.domeRotation.fallback;
    const fallback = savedVerdict(config);
    if (fallback) config.components.domeRotation.fallback = fallback;
    return route.fulfill({ json: config });
  });
  return droid;
};

lib.runCheck({
  rule: 'Configuration says why the SyRen 10 runs on the dome pin, and owes no restart for it',
  artifactDir: ARTIFACTS,
  selftests: ['waiting'],
  run: async ({ page, report, selftest }) => {
    await lib.landNeutral(page);
    const droid = await installDroid(page, selftest);
    const settled = () => page.waitForTimeout(600);
    const step = '[data-setup-step="domerot"]';
    const state = async () => ({
      note: await shown(page, '#dome-rotation-rewire'),
      text: (await page.locator('#dome-rotation-rewire').textContent()).trim(),
      waiting: await page.evaluate((sel) => {
        const timing = document.querySelector(`${sel} [data-apply-timing]`);
        return Boolean(timing && !timing.classList.contains('hidden') && timing.dataset.pending === 'true');
      }, step),
    });
    const shot = async (name) => {
      const box = page.locator(step);
      // Clear of the shell's sticky status bar, which would cover the
      // step's top, where its restart notice sits.
      await box.evaluate((el) => window.scrollTo(0, el.getBoundingClientRect().top + window.scrollY - 120));
      await box.screenshot({ path: `${ARTIFACTS}/${name}.png` });
    };

    droid.boot({ foot: 'sabertooth_2x32', baud: '115200', wire: 'de_packet_serial', activeProtocol: 'rc_pwm', activeFallback: 'baud_too_fast' });
    await lib.loadSurface(page, 'configuration');
    await settled();
    const tooFast = await state();
    report.add('a', 'booted on the dome pin for the baud: not waiting, the note says why with the saved rate',
      lib.verdict(tooFast.note === true && tooFast.text.includes('115200') && !tooFast.waiting),
      JSON.stringify(tooFast));
    await shot('syren-fallback-baud');

    const slower = page.locator('#foot-drive-baud button[data-value="38400"]');
    await slower.evaluate((el) => el.scrollIntoView({ block: 'center' }));
    await slower.click();
    await settled();
    const fixed = await state();
    report.add('b', '38400 saved: the note goes and the step waits for a restart',
      lib.verdict(droid.config.components.footDrive.baud === '38400' && fixed.note === false && fixed.waiting),
      JSON.stringify(fixed));
    await shot('syren-fallback-fixed');

    droid.boot({ foot: 'hoverboard', baud: '9600', wire: 'de_packet_serial', activeProtocol: 'rc_pwm', activeFallback: 'no_sabertooth' });
    await page.reload();
    await settled();
    const noSabertooth = await state();
    report.add('c', 'booted on the dome pin with no Sabertooth: not waiting, the note shows',
      lib.verdict(noSabertooth.note === true && noSabertooth.text !== '' && !noSabertooth.waiting),
      JSON.stringify(noSabertooth));
    await shot('syren-fallback-no-sabertooth');

    droid.boot({ foot: 'sabertooth_2x32', baud: '9600', wire: 'de_packet_serial', activeProtocol: 'rc_pwm' });
    await page.reload();
    await settled();
    const rewired = await state();
    report.add('d', 'no fallback, the shared wire saved since the boot: waiting, no note',
      lib.verdict(rewired.note === false && rewired.waiting),
      JSON.stringify(rewired));
    await shot('syren-no-fallback');
  },
  allow: (entry) => entry.method === 'POST' && entry.path === '/api/config',
});
