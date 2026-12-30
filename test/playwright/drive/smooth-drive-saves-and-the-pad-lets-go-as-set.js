// bench-auto: fixture drive.html
// The Drive page's Smooth Drive (#626, #627, #628): each of its five Settings
// reads "off" at its neutral value and saves itself, its two buttons set all
// five, the ESC hint shows only where the ESC ramps too, and the pad lets go
// as the saved times say: a direction button's release goes on sending zeros
// for the longer of Time to stop and Time to full turn, and Stop sends the
// commanded stop and no zeros. Added by #630, the epic's Closing Ticket.
//
// THE DROID. The fixture's flipsky droid (_lib/fixture_routes.js): the artoo
// droid with the Flipsky Mini V6 MK5's Board Capability Gate on and that
// product as its Foot Drive on R/C PWM, its Smooth Drive off, web control off as after a boot. It takes the Drive page's
// Settings and web control, and keeps every drive command with the time it
// arrived. FIXTURE=1 only: on a droid this script would save Settings and
// drive the feet.
//
// WHAT IT PROVES, against data/drive.js and the droid's saved config:
//   a  Each fader reads "off" at its neutral value (0, and 100 for the
//      steering limit); moved one step, it reads its value with its unit and
//      the save carries that value with the other four as they were, and the
//      droid keeps it. (The page posts the whole form on every save.)
//   b  "Use starting values" and "Off" set and save all five; pressed one
//      right after the other while the first save is still on its way, the
//      page and the droid end on the last one pressed, both ways round.
//   c  The ESC hint is hidden with Smooth Drive off and shown with it on for
//      the Flipsky on R/C PWM, and hidden with it on over VESC UART.
//   d  Letting go of Forward sends ordinary zeros (no stop) for the longer of
//      the saved Time to stop and Time to full turn, and then nothing: run
//      with each of the two the longer.
//   e  Stop, held and let go, sends only commanded stops (stop=true, no
//      ordinary zero), and nothing after its release, though a tail is saved.
//   f  Every control on the page is on screen and can be pressed at 1440x900:
//      a trial press finds it visible, enabled and not covered.
//
// WHY A REAL BROWSER. Visible, covered and pressable are layout and hit
// testing; the release tail is real timers and real pointer events.
//
// RUN: make pw-fixture DIR=drive
// Self-tests: SELFTEST=readout writes a time over the first "off"; a must
// FAIL. SELFTEST=tail stops the page's timers before the release; d must FAIL.
const lib = require('../_lib/checks.js');

const ARTIFACTS = 'output/playwright/drive';
// The five, as data/drive.js SMOOTH_DRIVE declares them.
const SMOOTH = [
  { field: 'timeToSpeedMs', id: 'time-to-speed', starting: 800, neutral: 0, unit: ' ms' },
  { field: 'timeToStopMs', id: 'time-to-stop', starting: 400, neutral: 0, unit: ' ms' },
  { field: 'timeToFullTurnMs', id: 'time-to-full-turn', starting: 500, neutral: 0, unit: ' ms' },
  { field: 'steeringLimitPct', id: 'steering-limit', starting: 50, neutral: 100, unit: '%' },
  { field: 'responseCurvePct', id: 'response-curve', starting: 30, neutral: 0, unit: '%' },
];
// How long the first save's answer is held back in b, so the second press
// lands while it is on its way.
const SLOW_SAVE_MS = 800;
// The hold loop's period (data/drive.js HOLD_LOOP_MS), and how far a browser
// timer may run late over one tail.
const HOLD_LOOP_MS = 50;
const TIMER_SLACK_MS = 300;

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

const faders = (page) => page.evaluate((ids) => Object.fromEntries(ids.map((id) => [id, {
  value: document.getElementById(id).value,
  readout: document.getElementById(`${id}-readout`).textContent.trim(),
}])), SMOOTH.map((s) => s.id));

const savedSmooth = (state) => Object.fromEntries(SMOOTH.map((s) => [s.field, state.config.drive[s.field]]));
const sameAs = (got, want) => SMOOTH.every((s) => Number(got[s.field]) === Number(want[s.field]));
const pick = (key) => Object.fromEntries(SMOOTH.map((s) => [s.field, s[key]]));

const configPosts = (writes, since) => writes.slice(since)
  .filter((entry) => entry.method === 'POST' && entry.path === '/api/config')
  .map((entry) => lib.formOf(entry.body));

// A press held for `holdMs` at the control's centre, real pointer events.
const hold = async (page, locator, holdMs) => {
  await locator.evaluate((el) => el.scrollIntoView({ block: 'center' }));
  const box = await locator.boundingBox();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  const downAt = Date.now();
  await page.waitForTimeout(holdMs);
  const upAt = Date.now();
  await page.mouse.up();
  return { downAt, upAt };
};

// The page loaded again, so it reads the droid's config afresh: a goto to the
// address it is already on is only a hash change and loads nothing.
const reloadDrive = async (page) => {
  await page.reload({ waitUntil: 'domcontentloaded' });
  await lib.loadSurface(page, 'drive');
};

lib.runCheck({
  rule: 'Smooth Drive saves as set, and the pad lets go as its times say',
  artifactDir: ARTIFACTS,
  fixture: { droid: 'flipsky' },
  selftests: ['readout', 'tail'],
  allow: (entry) => entry.method === 'POST'
    && ['/api/config', '/api/drive', '/api/web-control/enable', '/api/web-control/disable'].includes(entry.path),
  precondition: async () => (lib.FIXTURE ? null : 'FIXTURE=1 only: on a droid this script saves Settings and drives the feet'),
  run: async ({ page, writes, fixture, report, selftest }) => {
    const { state } = fixture;
    await lib.loadSurface(page, 'drive');
    const feedbackError = () => page.evaluate(() => document.getElementById('config-feedback').classList.contains('error'));

    // a - every fader off at neutral, then one step each.
    if (selftest === 'readout') {
      await page.evaluate(() => { document.getElementById('time-to-speed-readout').textContent = '0 ms'; });
    }
    const atNeutral = await faders(page);
    const allOff = SMOOTH.every((s) => atNeutral[s.id].readout === 'off' && Number(atNeutral[s.id].value) === s.neutral);
    const stepped = [];
    for (const s of SMOOTH) {
      const before = savedSmooth(state);
      const since = writes.length;
      const input = page.locator(`#${s.id}`);
      await input.focus();
      await page.keyboard.press(s.neutral === 100 ? 'ArrowLeft' : 'ArrowRight');
      const now = (await faders(page))[s.id];
      const readoutOk = now.value !== String(s.neutral) && now.readout === `${now.value}${s.unit}`;
      const kept = await until(page, () => Number(state.config.drive[s.field]) === Number(now.value));
      const posts = configPosts(writes, since);
      const last = posts[posts.length - 1] || {};
      const othersKept = SMOOTH.filter((o) => o !== s).every((o) => Number(last[o.field]) === Number(before[o.field]));
      const ok = readoutOk && kept && Number(last[s.field]) === Number(now.value) && othersKept && !(await feedbackError());
      stepped.push({ id: s.id, ok, readout: now.readout, sent: last[s.field], kept, othersKept });
    }
    report.add('a', 'each fader reads off at neutral, its value and unit when moved, and saves its own field',
      lib.verdict(allOff && stepped.every((each) => each.ok)),
      `neutral=${JSON.stringify(Object.fromEntries(SMOOTH.map((s) => [s.id, atNeutral[s.id].readout])))} moved=${JSON.stringify(stepped)}`);

    // b - the two buttons, alone and one right after the other.
    const starting = page.locator('#smooth-drive-starting');
    const off = page.locator('#smooth-drive-off');
    const landsOn = async (want) => {
      const kept = await until(page, () => sameAs(savedSmooth(state), want));
      const onPage = await faders(page);
      const pageOk = SMOOTH.every((s) => Number(onPage[s.id].value) === want[s.field]
        && onPage[s.id].readout === (want[s.field] === s.neutral ? 'off' : `${want[s.field]}${s.unit}`));
      return { kept, pageOk, saved: savedSmooth(state) };
    };
    await starting.click();
    const alone1 = await landsOn(pick('starting'));
    await off.click();
    const alone2 = await landsOn(pick('neutral'));
    const slowSave = async (route) => {
      await new Promise((resolve) => setTimeout(resolve, SLOW_SAVE_MS));
      await route.fallback();
    };
    // Back to back: both saves reach the droid, in the order pressed, and the
    // page and the droid end on the second.
    const backToBack = async (first, second) => {
      const since = writes.length;
      await first.button.click();
      await second.button.click();
      await page.waitForTimeout(SLOW_SAVE_MS * 2 + 400);
      const landed = await landsOn(second.values);
      const posts = configPosts(writes, since);
      const inOrder = posts.length === 2 && sameAs(posts[0], first.values) && sameAs(posts[1], second.values);
      return { ...landed, kept: landed.kept && inOrder, posts: posts.length };
    };
    await page.route('**/api/config', (route) => (route.request().method() === 'POST' ? slowSave(route) : route.fallback()));
    const raced1 = await backToBack({ button: starting, values: pick('starting') }, { button: off, values: pick('neutral') });
    const raced2 = await backToBack({ button: off, values: pick('neutral') }, { button: starting, values: pick('starting') });
    await page.unroute('**/api/config');
    const runs = { alone1, alone2, raced1, raced2 };
    report.add('b', '"Use starting values" and "Off" set and save all five, and back to back the last pressed wins',
      lib.verdict(Object.values(runs).every((run) => run.kept && run.pageOk)), JSON.stringify(runs));

    // c - the ESC hint. Smooth Drive is on (b ended on the starting values).
    const hintOn = await shown(page, '#smooth-drive-esc-hint');
    await off.click();
    await landsOn(pick('neutral'));
    const hintOff = await shown(page, '#smooth-drive-esc-hint');
    await starting.click();
    await landsOn(pick('starting'));
    state.config.components.footDrive.protocol = 'vesc_uart';
    await reloadDrive(page);
    const hintUart = await shown(page, '#smooth-drive-esc-hint');
    state.config.components.footDrive.protocol = 'rc_pwm';
    report.add('c', 'the ESC hint shows only with Smooth Drive on for the Flipsky on R/C PWM',
      lib.verdict(hintOn === true && hintOff === false && hintUart === false),
      `rc_pwm on=${hintOn} rc_pwm off=${hintOff} vesc_uart on=${hintUart}`);

    // d - the release tail, each time the longer once.
    const forward = page.locator('.pad-fwd');
    await page.locator('#enable-web-control-button').click();
    const live = await until(page, () => forward.isEnabled());
    const tails = [];
    for (const [stopMs, turnMs] of [[1000, 400], [400, 1000]]) {
      state.config.drive.timeToStopMs = stopMs;
      state.config.drive.timeToFullTurnMs = turnMs;
      await reloadDrive(page);
      await until(page, () => forward.isEnabled());
      const tail = Math.max(stopMs, turnMs);
      if (selftest === 'tail') {
        await page.evaluate(() => { window.setInterval = () => 0; });
      }
      const since = state.driveCommands.length;
      const { upAt } = await hold(page, forward, 300);
      await page.waitForTimeout(tail + 800);
      const sent = state.driveCommands.slice(since);
      const after = sent.filter((c) => c.at >= upAt);
      const firstZero = after.findIndex((c) => c.speed === 0 && c.steer === 0);
      const tailCommands = firstZero < 0 ? [] : after.slice(firstZero);
      const allZeros = tailCommands.length > 0 && tailCommands.every((c) => c.speed === 0 && c.steer === 0 && !c.stop);
      const span = tailCommands.length ? tailCommands[tailCommands.length - 1].at - tailCommands[0].at : -1;
      const drove = sent.some((c) => c.speed === 260 && c.steer === 0 && !c.stop);
      const ok = drove && allZeros && span >= tail - 2 * HOLD_LOOP_MS && span <= tail + TIMER_SLACK_MS;
      tails.push({ stopMs, turnMs, ok, drove, zeros: tailCommands.length, span, allZeros });
    }
    report.add('d', 'letting go of Forward sends zeros for the longer of Time to stop and Time to full turn, then nothing',
      lib.verdict(live && tails.every((each) => each.ok)), `live=${live} ${JSON.stringify(tails)}`);

    // e - Stop, with a tail saved (d left 400 and 1000).
    const stop = page.locator('.pad-stop');
    const sinceStop = state.driveCommands.length;
    const { upAt: stopUp } = await hold(page, stop, 300);
    await page.waitForTimeout(1000 + 800);
    const stopSent = state.driveCommands.slice(sinceStop);
    const onlyStops = stopSent.length > 0 && stopSent.every((c) => c.stop && c.speed === 0 && c.steer === 0);
    const atRelease = stopSent.filter((c) => c.at >= stopUp);
    const lastAt = stopSent.length ? stopSent[stopSent.length - 1].at - stopUp : null;
    report.add('e', 'Stop sends only commanded stops, and nothing after its release',
      lib.verdict(onlyStops && atRelease.length >= 1 && lastAt !== null && lastAt <= 2 * HOLD_LOOP_MS + 100),
      `sent=${stopSent.length} all stop=${onlyStops} at or after release=${atRelease.length} last ${lastAt} ms after release`);

    // f - every control, pressable. Web control is on and the estop clear,
    // so the pad and the presets are live.
    await page.screenshot({ path: `${ARTIFACTS}/drive-page.png`, fullPage: true });
    const controls = page.locator('#shell-content > .surface[data-surface="drive"] :is(button, input, select)');
    const count = await controls.count();
    const refused = [];
    for (let index = 0; index < count; index += 1) {
      const control = controls.nth(index);
      const name = await control.evaluate((el) => el.id || el.className || el.textContent.trim());
      try {
        await control.click({ trial: true, timeout: 2000 });
      } catch (error) {
        refused.push(`${name}: ${String(error.message).split('\n')[0]}`);
      }
    }
    report.add('f', 'every control is on screen and can be pressed at 1440x900',
      lib.verdict(count > 0 && refused.length === 0), `controls=${count} refused=${JSON.stringify(refused)}`);
  },
});
