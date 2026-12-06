// =============================================================================
// test/test_web/test_health_signals.js
//
// The state every health evaluator returns, pinned one row at a time.
//
// #402: a signal that means "we have not heard" reads grey. Amber is reserved
// for a droid that is genuinely degraded and that the builder can do something
// about (GLOSSARY.md "Status Color"), so stale, unknown, never-asked and
// not-fitted all resolve to the unlit state. Staleness is not a state at all:
// a stale row keeps what the controller last reported, and the Status Plate
// carries the one freshness statement for the surface (GLOSSARY.md "Health
// Signal", _Avoid_).
// =============================================================================
const test = require("node:test");
const assert = require("node:assert/strict");

const vm = require("node:vm");
const { readFileSync } = require("node:fs");
const path = require("node:path");

const { deriveHealthSignals: deriveWith } = require("../../data/health_signals.js");

// The word for a field the frame does not carry is the Live Reading's, read
// from the shipped module the way the Dashboard hands it over (data/app.js).
const UNKNOWN = (() => {
  const context = { window: {}, console };
  vm.runInNewContext(readFileSync(path.join(__dirname, "../../data/live_reading.js"), "utf8"), context);
  return context.window.PALiveReading.UNKNOWN;
})();

const deriveHealthSignals = (payload, options = {}) => deriveWith(payload, { unknown: UNKNOWN, ...options });

const toSignalMap = (payload, options) => {
  const entries = deriveHealthSignals(payload, options).map((item) => [item.id, item]);
  return Object.fromEntries(entries);
};

// A droid answering on every subsystem, so a test can take one thing away and
// keep everything else nominal.
const HEALTHY_PAYLOAD = Object.freeze({
  rcCh1: { state: "active" },
  sbusSignalLost: false,
  sbusHwFailsafe: false,
  wifiConnected: true,
  wifiRssi: -52,
  littleFsReady: true,
  heapLargestBlock: 90000,
  heapFree: 150000,
  dome_link: { state: "connected", transport: "uart" },
  audio: { state: "idle", driver: "CHIRP Audio Trigger", output: "on", link_ok: true, rx_status: "available" },
  domeEnabled: true,
  domeRotationSentPct: 0,
  domeRotationPulseUs: 1500,
  domeRotation: { state: "idle" },
});

// -----------------------------------------------------------------------------
// RC receiver
// -----------------------------------------------------------------------------

// The channel states as the firmware sends them (src/web/status_json.cpp),
// read from the one RC link table the Status Plate reads too (#399).
test("RC receiver reads OFF with no channels, OK on frames, FAIL on signal loss", () => {
  const absent = toSignalMap({});
  assert.equal(absent["h-sbus"].state, "off");
  assert.equal(absent["h-sbus"].reason, "No RC input");

  const framing = toSignalMap({ rcCh1: { state: "active" }, sbusSignalLost: false, sbusHwFailsafe: false });
  assert.equal(framing["h-sbus"].state, "ok");
  assert.equal(framing["h-sbus"].reason, "Frames ok");

  const lost = toSignalMap({ rcCh1: { state: "signal_lost" }, sbusSignalLost: true });
  assert.equal(lost["h-sbus"].state, "fail");
  assert.equal(lost["h-sbus"].reason, "Signal lost");

  const failsafe = toSignalMap({ rcCh1: { state: "active" }, sbusHwFailsafe: true });
  assert.equal(failsafe["h-sbus"].state, "fail");
  assert.equal(failsafe["h-sbus"].reason, "HW failsafe");
});

// -----------------------------------------------------------------------------
// WiFi - the acceptance criterion that an AP-only droid is a normal droid
// -----------------------------------------------------------------------------

test("WiFi reads OK when the radio is serving and never amber when it is not", () => {
  const serving = toSignalMap({ wifiConnected: true, wifiRssi: -47 });
  assert.equal(serving["h-wifi"].state, "ok");
  assert.equal(serving["h-wifi"].reason, "Connected");

  // deriveWiFiConnectivityFields (src/web/api_status_serializers.cpp) reports
  // wifiClientConnected when a station has associated with this droid's AP.
  const apWithClient = toSignalMap({ wifiConnected: false, wifiClientConnected: true });
  assert.equal(apWithClient["h-wifi"].state, "ok");

  const notJoined = toSignalMap({ wifiConnected: false, wifiClientConnected: false, wifiRssi: 0 });
  assert.equal(notJoined["h-wifi"].state, "off");
  assert.equal(notJoined["h-wifi"].reason, "Not joined");

  const neverAsked = toSignalMap({});
  assert.equal(neverAsked["h-wifi"].state, "off");
  assert.equal(neverAsked["h-wifi"].reason, UNKNOWN);
});

// -----------------------------------------------------------------------------
// File system
// -----------------------------------------------------------------------------

test("file system reads OK when mounted, FAIL when it said so, OFF when it did not say", () => {
  const mounted = toSignalMap({ littleFsReady: true });
  assert.equal(mounted["h-fs"].state, "ok");
  assert.equal(mounted["h-fs"].reason, "Mounted");

  const notReady = toSignalMap({ littleFsReady: false });
  assert.equal(notReady["h-fs"].state, "fail");
  assert.equal(notReady["h-fs"].reason, "Not ready");

  // A key the payload never carried is not a mount failure. Red means stopped
  // or refused, and nothing here has refused anything.
  const silent = toSignalMap({});
  assert.equal(silent["h-fs"].state, "off");
  assert.equal(silent["h-fs"].reason, UNKNOWN);
});

// -----------------------------------------------------------------------------
// Memory - where amber still belongs
// -----------------------------------------------------------------------------

test("memory keeps amber for a reported low number and reads OFF for no number", () => {
  const normal = toSignalMap({ heapLargestBlock: 90000 });
  assert.equal(normal["h-heap"].state, "ok");
  assert.equal(normal["h-heap"].reason, "Normal");

  // Between the warn and fail floors: reported, degraded, and the builder can
  // act on it. This is what amber is kept for.
  const low = toSignalMap({ heapLargestBlock: 13000 });
  assert.equal(low["h-heap"].state, "warn");
  assert.equal(low["h-heap"].reason, "Low");

  const critical = toSignalMap({ heapLargestBlock: 9000 });
  assert.equal(critical["h-heap"].state, "fail");
  assert.equal(critical["h-heap"].reason, "Critical");

  const noNumber = toSignalMap({});
  assert.equal(noNumber["h-heap"].state, "off");
  assert.equal(noNumber["h-heap"].reason, UNKNOWN);
});

// On the ESP32-P4 the Buffer Reading counts PSRAM, so it reads megabytes while
// the droid's own RAM runs out. The Memory light must follow the Internal Data
// Heap, or it stays green through exactly the failure it exists to show.
test("memory reads the droid's own RAM, not a figure PSRAM can hold up", () => {
  const p4Starved = toSignalMap({ heapLargestBlock: 9000, heapLargest8bit: 33000000 });
  assert.equal(p4Starved["h-heap"].state, "fail");
  assert.equal(p4Starved["h-heap"].reason, "Critical");
});

// -----------------------------------------------------------------------------
// protoR2link and the sound link: one word table (#422)
//
// Every page that shows either link reads these two answers, so the table is
// the contract: the droid's state goes in, one word and one light come out.
// -----------------------------------------------------------------------------

const WAITING = (() => {
  const context = { window: {}, console };
  vm.runInNewContext(readFileSync(path.join(__dirname, "../../data/live_reading.js"), "utf8"), context);
  return context.window.PALiveReading.WAITING;
})();
const WORDS = { unknown: UNKNOWN, waiting: WAITING };
const { readProtoR2link, readSoundLink } = require("../../data/health_signals.js");

test("protoR2link: each state the droid reports has one word and one light", () => {
  const rows = [
    [{ dome_link: { state: "connected", transport: "uart" } }, "ok", "UART (slip ring)", "UART"],
    [{ dome_link: { state: "connected", transport: "wifi" } }, "ok", "WiFi (fallback)", "WIFI"],
    [{ dome_link: { state: "disabled" } }, "off", "Off", "Off"],
    [{ dome_link: { state: "not_seen" } }, "off", "Not seen", "Not seen"],
    [{ dome_link: { state: "lost" } }, "fail", "Lost", "Lost"],
    [null, "off", WAITING, WAITING],
    [{}, "off", UNKNOWN, UNKNOWN],
  ];
  rows.forEach(([status, state, word, short]) => {
    assert.deepEqual(readProtoR2link(status, WORDS), { state, word, short }, JSON.stringify(status));
  });
  // The Dashboard's Health row is the same answer.
  assert.equal(toSignalMap({ dome_link: { state: "lost" } })["h-dome-link"].state, "fail");
});

test("the sound link: each state the droid reports has one word and one light", () => {
  const rows = [
    [{ audio: { driver: "MP3 Trigger", output: "on", link_ok: true, rx_status: "available" } }, "ok", "MP3 Trigger"],
    [{}, "off", "Off"],
    [{ audio: { driver: "DY-SV5W", output: "off", link_ok: false } }, "off", "Off"],
    [{ audio: { driver: "DY-SV5W", output: "on", link_ok: false, rx_status: "no_response" } }, "fail", "No answer"],
    [{ audio: { output: "on", link_ok: false, rx_status: "blocked_by_dome_uart" } }, "off", "Held by protoR2link"],
    [null, "off", WAITING],
    [{ audio: { state: "idle" } }, "off", UNKNOWN],
  ];
  rows.forEach(([status, state, word]) => {
    assert.deepEqual(readSoundLink(status, WORDS), { state, word, short: word }, JSON.stringify(status));
  });
  assert.equal(toSignalMap({ audio: { link_ok: false, rx_status: "no_response" } })["h-sound"].state, "fail");
});

test("who holds the shared line never changes a link's answer; the droid's state does", () => {
  // protoR2link is never held by sound: a lost with sound holding the line is
  // a real WiFi loss and reads the same red as any other lost.
  ["dome", "audio", "none"].forEach((owner) => {
    const lost = { dome_link: { state: "lost", uart_owner: owner, uart_owned_by_dome: owner === "dome" } };
    assert.equal(readProtoR2link(lost, WORDS).state, "fail", `uart_owner=${owner}`);
    assert.equal(toSignalMap(lost)["h-dome-link"].state, "fail", `uart_owner=${owner}`);
  });
});

test("a link reading refuses to guess the Live Reading's words", () => {
  assert.throws(() => readProtoR2link({}, {}), TypeError);
  assert.throws(() => readSoundLink(null, { unknown: UNKNOWN }), TypeError);
});

// -----------------------------------------------------------------------------
// Dome ESC
// -----------------------------------------------------------------------------

test("dome esc reports OFF when disabled or missing", () => {
  const missing = toSignalMap({ domeRotation: { state: "idle" } });
  assert.equal(missing["h-dome-esc"].state, "off");
  assert.equal(missing["h-dome-esc"].reason, "Disabled");

  const disabled = toSignalMap({ domeEnabled: false, domeRotation: { state: "spinning" } });
  assert.equal(disabled["h-dome-esc"].state, "off");
  assert.equal(disabled["h-dome-esc"].reason, "Disabled");
});

// The row's word is what the droid reports it SENT (#504): Stopped at a sent
// share of exactly 0, otherwise the direction from Positive turns, and
// "Turning" while that is not set. A PWM ESC answers nothing back, so the row
// stays grey. The word stands alone; the sent figure is the Readouts card's.
test("dome esc reads OFF and names what was sent", () => {
  const sent = (pct) => ({
    domeEnabled: true,
    domeRotationSentPct: pct,
    domeRotationPulseUs: 1500 + pct * 5,
    domeRotation: { state: pct === 0 ? "idle" : "spinning", detail: `${pct}%, ${1500 + pct * 5} us` },
  });
  const read = (pct, positiveTurn) => toSignalMap(sent(pct), { positiveTurn })["h-dome-esc"];

  assert.equal(read(0, "cw").state, "off");
  assert.equal(read(0, "cw").reason, "Stopped");
  assert.equal(read(40, "cw").state, "off");
  assert.equal(read(40, "cw").reason, "Clockwise");
  assert.equal(read(-0.1, "cw").reason, "Anticlockwise");
  assert.equal(read(40, "ccw").reason, "Anticlockwise");
  assert.equal(read(-40, "ccw").reason, "Clockwise");
  assert.equal(read(40, "unset").reason, "Turning");
  assert.equal(read(40, undefined).reason, "Turning");
  assert.equal(read(0, undefined).reason, "Stopped");
});

// A firmware from before #504 reports only the speed asked for, not what was
// sent: the row cannot say Stopped from that.
test("dome esc reads the unknown word when the frame carries no sent figure", () => {
  const older = toSignalMap({ domeEnabled: true, domeRotation: { state: "idle", detail: "Target 0%" } });
  assert.equal(older["h-dome-esc"].state, "off");
  assert.equal(older["h-dome-esc"].reason, UNKNOWN);
});

test("dome esc reads OFF for a state it does not recognise, keeping the state in the word", () => {
  const unknown = toSignalMap({ domeEnabled: true, domeRotation: { state: "paused" } });
  assert.equal(unknown["h-dome-esc"].state, "off");
  assert.equal(unknown["h-dome-esc"].reason, `${UNKNOWN} (paused)`);

  const missingState = toSignalMap({ domeEnabled: true });
  assert.equal(missingState["h-dome-esc"].state, "off");
  assert.equal(missingState["h-dome-esc"].reason, UNKNOWN);
});

// -----------------------------------------------------------------------------
// The stream being down is not a health state
// -----------------------------------------------------------------------------

test("with the stream down a row keeps the state the controller last reported", () => {
  const live = toSignalMap(HEALTHY_PAYLOAD);
  // The caller has nothing left to say about freshness: an option object is
  // not read, so the same frame derives the same rows whether or not the
  // stream behind it is still running.
  const streamDown = toSignalMap(HEALTHY_PAYLOAD, { stale: true });

  assert.deepEqual(streamDown, live);
  ["h-sbus", "h-wifi", "h-fs", "h-heap", "h-dome-link", "h-sound"].forEach((id) => {
    assert.equal(streamDown[id].state, "ok", `${id} must keep the state it reported`);
  });
});

test("no row says anything about staleness", () => {
  const streamDown = deriveHealthSignals(HEALTHY_PAYLOAD, { stale: true });
  streamDown.forEach(({ id, reason }) => {
    assert.doesNotMatch(reason, /stale|interrupted|last known/i, `${id} must not mention staleness`);
  });
});

test("nothing that means 'we have not heard' reads amber or green", () => {
  const silent = deriveHealthSignals({});
  silent.forEach(({ id, state }) => {
    assert.equal(state, "off", `${id} must be unlit when the payload said nothing`);
  });

  // Every subsystem answering with something this build has no branch for.
  const unrecognised = deriveHealthSignals({
    rcCh1: 1500,
    sbusSignalLost: false,
    sbusHwFailsafe: false,
    wifiConnected: false,
    wifiClientConnected: false,
    dome_link: { state: "handshaking" },
    audio: { state: "booting" },
    domeEnabled: true,
    domeRotation: { state: "paused" },
  });
  unrecognised.forEach(({ id, state }) => {
    assert.notEqual(state, "warn", `${id} must not claim degradation for a state we cannot read`);
  });
});

// -----------------------------------------------------------------------------
// Foot Drive over VESC UART: why it is not driving (#555)
// -----------------------------------------------------------------------------

const { readFootDrive } = require("../../data/health_signals.js");

const VESC_UART_FOOT_DRIVE = Object.freeze({ name: "Flipsky Mini V6 MK5", protocol: "vesc_uart", reportsFeedback: true });
const footDriveFrame = (link, extra = {}) => ({
  drive: { state: "idle", detail: "" },
  footDrive: link === undefined ? { ...VESC_UART_FOOT_DRIVE } : { ...VESC_UART_FOOT_DRIVE, link },
  ...extra,
});
const READINGS = Object.freeze({ batteryV: 36.2, boardTempC: 30.1, speedL: 0, speedR: 0, currentL: 0, currentR: 0 });

test("the Foot Drive over VESC UART says why it is not driving, in place of No answer", () => {
  const cases = [
    ["refused_no_id", "fail", "Refusing to drive: no ESC 2"],
    ["refused_many_ids", "fail", "Refusing to drive: too many ESCs"],
    ["waiting_both", "fail", "Refusing to drive: ESC not answering"],
    ["finding", "off", "Finding ESC 2"],
  ];
  for (const [link, state, word] of cases) {
    const answer = readFootDrive(footDriveFrame(link));
    assert.equal(answer.state, state, link);
    assert.equal(answer.word, word, link);
  }
});

test("an ESC gone quiet is said even while the last readings are still in the frame", () => {
  const answer = readFootDrive(footDriveFrame("waiting_both", { hoverboard: { ...READINGS } }));
  assert.equal(answer.state, "fail");
  assert.equal(answer.word, "Refusing to drive: ESC not answering");
});

test("driving, no link word, or one this page does not know reads as it did before #555", () => {
  assert.deepEqual(
    [readFootDrive(footDriveFrame("driving", { hoverboard: { ...READINGS } })).state,
      readFootDrive(footDriveFrame("driving", { hoverboard: { ...READINGS } })).word],
    ["ok", "Flipsky Mini V6 MK5"]);
  for (const link of ["driving", undefined, "something_new", "toString", "__proto__", 3]) {
    const answer = readFootDrive(footDriveFrame(link));
    assert.equal(answer.state, "fail", String(link));
    assert.equal(answer.word, "No answer", String(link));
  }
  // The Foot Drive switched off still reads Off, whatever the link says.
  const off = readFootDrive({ footDrive: { ...VESC_UART_FOOT_DRIVE, link: "refused_no_id" } });
  assert.equal(off.state, "off");
  assert.equal(off.word, "Off");
});
