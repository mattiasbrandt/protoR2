// =============================================================================
// test/test_web/test_drive_release_tail.js
//
// The Drive page's pad, on letting go of a direction button with Smooth Drive
// on (#626). The page sends one zero on release, and the droid's web control
// timeout (100 ms at least) then stops the feet hard - which would cut a
// longer Time to stop short, or a turn easing back over a longer Time to full
// turn. So after a direction button is let go the page keeps sending the
// ordinary zero, every 50 ms as the hold loop does, until the longer of the
// two saved times has passed, and then stops sending.
//
// A wrong tail either cuts the slow-down short or keeps sending, and both are
// only visible in what the page posts and the timers it leaves, which is what
// these tests read. The shipped data/drive.js runs for real in a vm context;
// the pad's five buttons are stand-ins with the markup's data attributes, as
// the shared page harness answers every querySelectorAll with nothing.
// =============================================================================

import { test } from "node:test";
import assert from "node:assert";
import vm from "node:vm";
import { readFileSync } from "fs";
import { fileURLToPath } from "url";
import { dirname, join } from "path";

const __dirname = dirname(fileURLToPath(import.meta.url));
const driveSrc = readFileSync(join(__dirname, "../../data/drive.js"), "utf-8");

const HOLD_LOOP_MS = 50;

// Any element the page looks up by id: accepts every write, answers every
// call with another such element.
const anyElement = () => {
  const own = {
    dataset: {},
    style: {},
    classList: { add() {}, remove() {}, toggle() {}, contains: () => false },
    setAttribute() {},
    removeAttribute() {},
    addEventListener() {},
  };
  return new Proxy(own, {
    get(target, key) {
      if (key in target) return target[key];
      if (typeof key === "symbol") return undefined;
      return () => anyElement();
    },
    set(target, key, value) {
      target[key] = value;
      return true;
    },
  });
};

// A pad button with the data attributes data/drive.html gives it.
const padButton = (speed, steer, stop = false) => {
  const listeners = {};
  const dataset = { driveSpeed: String(speed), driveSteer: String(steer) };
  if (stop) dataset.driveStop = "";
  return {
    dataset,
    classList: { add() {}, remove() {}, toggle() {}, contains: () => false },
    addEventListener: (type, handler) => { listeners[type] = handler; },
    fire: (type, event = {}) => listeners[type]({ buttons: 0, ...event }),
  };
};

const openDrivePage = ({ timeToStopMs, timeToFullTurnMs = 500 }) => {
  const posts = [];
  const intervals = new Map();
  let nextTimer = 1;
  let renderReading = null;
  const sections = new Map();

  const pad = {
    forward: padButton(260, 0),
    left: padButton(0, -220),
    stop: padButton(0, 0, true),
  };

  const config = {
    drive: {
      speedLimitMax: 600, speedPresetSlow: 200, speedPresetNormal: 350, speedPresetTurbo: 600,
      webDriveTimeoutMs: 500, timeToSpeedMs: 800, timeToStopMs, timeToFullTurnMs,
    },
    components: { drive: { enabled: true } },
  };

  const window = {
    PAApi: {
      get: async () => ({ data: config }),
      postForm: async (path, fields) => {
        posts.push({ path, fields });
        return { data: config };
      },
      gateControls: () => {},
      messageFor: (error) => String(error?.message || error),
    },
    PAUtils: { showFeedback: () => {}, debounce: (fn) => fn },
    PALiveReading: {
      UNKNOWN: "Unknown",
      subscribe: (fn) => { renderReading = fn; },
      radioHoldsFeetIn: () => false,
    },
    PABootstrap: {
      registerSection: (name, load) => sections.set(name, load),
      setResourceLabels: () => {},
    },
    setInterval: (fn, ms) => {
      const id = nextTimer++;
      intervals.set(id, { fn, ms });
      return id;
    },
    clearInterval: (id) => intervals.delete(id),
  };
  const document = {
    getElementById: () => anyElement(),
    querySelectorAll: (selector) =>
      selector === "[data-drive-speed]" ? [pad.forward, pad.left, pad.stop] : [],
  };
  const context = { window, document, Date, Math, Number, String, Boolean, Array, Object, Promise, Error };
  context.globalThis = context;
  vm.createContext(context);
  vm.runInContext(driveSrc, context, { filename: "drive.js" });

  const live = (status) => renderReading({ moveActsLive: true, estopLatched: false, status });
  const driving = { webControlEnabled: true, drive: {} };

  return {
    pad,
    posts,
    load: () => sections.get("drive-configuration")(),
    // Web control on, the Foot Drive on and a clear estop: the pad is live.
    enable: () => live(driving),
    gate: () => live({ ...driving, webControlEnabled: false }),
    drivePosts: () => posts.filter((p) => p.path === "/api/drive").map((p) => ({ ...p.fields })),
    clearPosts: () => { posts.length = 0; },
    running: () => [...intervals.values()],
    // One tick of every interval still running, the way the browser fires them.
    tick: () => [...intervals.values()].forEach(({ fn }) => fn()),
  };
};

const ZERO = { speed: "0", steer: "0" };

const pressAndRelease = (page, button) => {
  button.fire("pointerdown");
  page.tick();
  button.fire("pointerup");
};

// Lets go of `button` and runs the tail out; returns the zeros it sent.
const tailOf = (page, button) => {
  pressAndRelease(page, button);
  page.clearPosts();

  let ticks = 0;
  while (page.running().length > 0 && ticks < 1000) {
    assert.ok(page.running().every((t) => t.ms === HOLD_LOOP_MS), "the tail repeats at the hold loop's rate");
    page.tick();
    ticks += 1;
  }
  assert.strictEqual(page.running().length, 0, "the tail ends on its own");

  const zeros = page.drivePosts();
  assert.ok(zeros.every((f) => f.speed === "0" && f.steer === "0" && f.stop === undefined),
    "the tail sends only the ordinary zero, never a stop");
  return zeros;
};

// The release's own zero went out at 0 ms and was cleared. The tail's last
// zero goes out within one tick of `ms`, so with the web control timeout at
// its 100 ms minimum the droid still hears a fresh zero until the slow-down is
// over, and nothing after it.
const assertZerosRunTo = (zeros, ms) => {
  const lastZeroAtMs = zeros.length * HOLD_LOOP_MS;
  assert.ok(lastZeroAtMs >= ms - HOLD_LOOP_MS, `zeros run on to ${lastZeroAtMs} ms, short of ${ms} ms`);
  assert.ok(lastZeroAtMs < ms + HOLD_LOOP_MS, `zeros run on to ${lastZeroAtMs} ms, past ${ms} ms`);
};

test("letting go of a direction button keeps sending zero until the time to stop has passed", async () => {
  const page = openDrivePage({ timeToStopMs: 2000 });
  await page.load();
  page.enable();

  // Longer than the 500 ms web control timeout: the droid must keep hearing a
  // fresh zero all the way, one every hold-loop tick.
  assertZerosRunTo(tailOf(page, page.pad.forward), 2000);
});

test("the zeros last for the time to full turn when it is the longer", async () => {
  const page = openDrivePage({ timeToStopMs: 0, timeToFullTurnMs: 3000 });
  await page.load();
  page.enable();

  assertZerosRunTo(tailOf(page, page.pad.left), 3000);
});

test("with both times at 0 letting go sends exactly one zero", async () => {
  const page = openDrivePage({ timeToStopMs: 0, timeToFullTurnMs: 0 });
  await page.load();
  page.enable();

  page.pad.forward.fire("pointerdown");
  page.clearPosts();
  page.pad.forward.fire("pointerup");

  assert.strictEqual(page.running().length, 0, "nothing keeps sending");
  assert.deepStrictEqual(page.drivePosts(), [ZERO]);
});

test("letting go of Stop sends one commanded stop and no tail", async () => {
  const page = openDrivePage({ timeToStopMs: 2000 });
  await page.load();
  page.enable();

  page.pad.stop.fire("pointerdown");
  page.clearPosts();
  page.pad.stop.fire("pointerup");

  assert.strictEqual(page.running().length, 0, "nothing keeps sending");
  assert.deepStrictEqual(page.drivePosts(), [{ ...ZERO, stop: "true" }]);
});

test("a new press ends the tail at once", async () => {
  const page = openDrivePage({ timeToStopMs: 2000 });
  await page.load();
  page.enable();

  pressAndRelease(page, page.pad.forward);
  page.tick();
  page.pad.left.fire("pointerdown");
  page.clearPosts();
  page.tick();

  assert.strictEqual(page.running().length, 1, "only the new press's hold loop runs");
  assert.deepStrictEqual(page.drivePosts(), [{ speed: "0", steer: "-220" }], "no zero from the old tail");
});

test("gating the pad ends the tail", async () => {
  const page = openDrivePage({ timeToStopMs: 2000 });
  await page.load();
  page.enable();

  pressAndRelease(page, page.pad.forward);
  page.tick();
  page.gate();
  page.clearPosts();
  page.tick();

  assert.strictEqual(page.running().length, 0, "nothing keeps sending");
  assert.deepStrictEqual(page.drivePosts(), []);
});
