// bench-auto: fixture configuration.html
// Configuration's Maximum duty (#629): the Flipsky Mini V6 MK5's row is on
// screen and saves while its connection is VESC UART, and is hidden on R/C
// PWM, where the ESC sets its own. Added by #630, the epic's Closing Ticket.
// foot-drive-settings-follow-the-member.js checks the one connection a droid
// has; this one changes the connection in one run, so both show.
//
// THE DROID. The fixture's flipsky droid (_lib/fixture_routes.js): the artoo
// droid with the Flipsky Mini V6 MK5's Board Capability Gate on and that
// product as its Foot Drive, saved on R/C PWM, Maximum duty at its default
// 100. It takes the Foot Drive Settings on
// POST /api/config and answers the whole config. FIXTURE=1 only: on a droid
// this script would save a connection that waits for the next start.
//
// WHAT IT PROVES, by pressing the connection's buttons:
//   a  On R/C PWM the connection row shows and Maximum duty does not.
//   b  VESC UART pressed and saved: Maximum duty shows, reading the droid's
//      saved 100.
//   c  A new Maximum duty typed and left saves footDriveMaxDutyPct alone,
//      the droid keeps it and the box reads it back.
//   d  R/C PWM pressed again and saved: Maximum duty is hidden again.
//
// WHY A REAL BROWSER. Visible is computed style and layout.
//
// RUN: make pw-fixture DIR=configuration
// Self-test: SELFTEST=duty hides the row after the VESC UART press; b must
// FAIL.
const lib = require('../_lib/checks.js');

const ARTIFACTS = 'output/playwright/configuration';
const DUTY = '#foot-max-duty';
const TYPED_DUTY = '40';

const shown = (page, selector) => page.evaluate((sel) => {
  const el = document.querySelector(sel);
  if (!el) return null;
  const box = el.getBoundingClientRect();
  return !el.closest('[hidden], .hidden') && getComputedStyle(el).display !== 'none' && box.width > 0 && box.height > 0;
}, selector);

const until = async (page, test, timeoutMs = 4000) => {
  const end = Date.now() + timeoutMs;
  while (Date.now() < end) {
    if (await test()) return true;
    await page.waitForTimeout(50);
  }
  return test();
};

lib.runCheck({
  rule: 'Maximum duty shows and saves on VESC UART, and is hidden on R/C PWM',
  artifactDir: ARTIFACTS,
  fixture: { droid: 'flipsky' },
  selftests: ['duty'],
  allow: (entry) => entry.method === 'POST' && entry.path === '/api/config',
  precondition: async () => (lib.FIXTURE ? null : 'FIXTURE=1 only: on a droid this script saves the Foot Drive\'s connection'),
  run: async ({ page, writes, fixture, report, selftest }) => {
    const foot = () => fixture.state.config.components.footDrive;
    await lib.loadSurface(page, 'configuration');
    const press = async (protocol) => {
      const button = page.locator(`#foot-drive-protocol button[data-value="${protocol}"]`);
      await button.evaluate((el) => el.scrollIntoView({ block: 'center' }));
      await button.click();
      return until(page, () => foot().protocol === protocol);
    };

    const connection = await shown(page, '#foot-drive-protocol');
    const onPwm = await shown(page, DUTY);
    report.add('a', 'on R/C PWM the connection shows and Maximum duty does not',
      lib.verdict(foot().protocol === 'rc_pwm' && connection === true && onPwm === false),
      `saved=${foot().protocol} connection=${connection} duty=${onPwm}`);

    const savedUart = await press('vesc_uart');
    // A style rule, not the row's `hidden`, which the page paints again.
    if (selftest === 'duty') await page.addStyleTag({ content: '[data-foot-drive-uart]:has(#foot-max-duty) { display: none !important; }' });
    const onUart = await until(page, async () => (await shown(page, DUTY)) === true, 2000);
    const reads = await page.locator(DUTY).inputValue();
    report.add('b', 'VESC UART saved: Maximum duty shows, reading the saved value',
      lib.verdict(savedUart && onUart && reads === String(foot().maxDutyPct)),
      `saved=${foot().protocol} duty shown=${onUart} reads=${reads} droid=${foot().maxDutyPct}`);
    await page.locator('[data-setup-step="drive"]').screenshot({ path: `${ARTIFACTS}/maximum-duty-on-vesc-uart.png` });

    if (onUart) {
      const since = writes.length;
      const box = page.locator(DUTY);
      await box.fill(TYPED_DUTY);
      await box.press('Tab');
      const kept = await until(page, () => String(foot().maxDutyPct) === TYPED_DUTY);
      const sent = writes.slice(since).filter((entry) => entry.method === 'POST' && entry.path === '/api/config')
        .map((entry) => lib.formOf(entry.body));
      const alone = sent.length === 1 && Object.keys(sent[0]).join() === 'footDriveMaxDutyPct' && sent[0].footDriveMaxDutyPct === TYPED_DUTY;
      const readBack = await box.inputValue();
      report.add('c', 'a new Maximum duty saves its own field, and the droid keeps it',
        lib.verdict(alone && kept && readBack === TYPED_DUTY),
        `sent=${JSON.stringify(sent)} droid=${foot().maxDutyPct} reads=${readBack}`);
    } else {
      report.add('c', 'a new Maximum duty saves its own field, and the droid keeps it', lib.FAIL, 'the row is not on screen to type in');
    }

    const savedPwm = await press('rc_pwm');
    const hiddenAgain = await until(page, async () => (await shown(page, DUTY)) === false, 2000);
    report.add('d', 'R/C PWM saved again: Maximum duty is hidden',
      lib.verdict(savedPwm && hiddenAgain), `saved=${foot().protocol} duty hidden=${hiddenAgain}`);
  },
});
