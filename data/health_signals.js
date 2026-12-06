// =============================================================================
// data/health_signals.js
//
// Shared health indicator derivation for the dashboard traffic-light grid.
// - Explicit state semantics (GLOSSARY.md "Status Color"): ok=nominal,
//   warn=degraded and the builder can do something about it, fail=hard fault,
//   off=not reporting, never asked, not fitted
// - A field the status frame does not carry reads the Live Reading's Unknown
//   (GLOSSARY.md "Live Reading"). The word is handed in by the caller rather
//   than written here, so this model and every surface say the same one
// - A reading we do not have is off, never warn: amber promises a next move,
//   and "we have not heard" offers none (#402)
// - Staleness is not a health state. A stale row keeps the state the
//   controller last reported; the Status Plate carries the one freshness
//   statement for the whole surface (GLOSSARY.md "Health Signal", _Avoid_)
// - A signal is a state and one word. It carries no key=value detail: a raw
//   field name is not something a builder reads (#298, #422)
// - protoR2link and the sound link are answered from one word table, which
//   every page that shows either link reads (readProtoR2link, readSoundLink)
// - Dome Rotation and the Foot Drive are answered the same way (readDomeRotation,
//   readFootDrive): green only for something heard back, and what the droid
//   sent or commands is the detail, never the light (#399). Dome Rotation's
//   word is the one domeRotationWord() gives the Dome page too (#504)
// - Memory is judged by its largest free block against one table of heap
//   floors (HEAP_FLOORS) by one judge (largestBlockState), which
//   Maintenance's memory rows read too
// =============================================================================
(() => {
  const INDICATOR_STATE_LABELS = Object.freeze({
    ok: "OK",
    warn: "WARN",
    fail: "FAIL",
    off: "OFF",
  });

  const RC_CHANNEL_KEYS = Object.freeze([
    "rcCh1",
    "rcCh2",
    "rcCh3",
    "rcCh4",
    "rcCh5",
    "rcCh6",
  ]);

  // The heap floors, in bytes: the one table, for both chips, that the health
  // grid here and Maintenance's memory rows both judge by (largestBlockState
  // below). A reading at or below the warn floor is Low, at or below the
  // critical floor Critical.
  //
  // Only the Internal Data Heap's largest free block (heapLargestBlock) is
  // judged. The failed requests were 1,552-1,696 B (GET /api/profiler
  // lastFail, output/bench-auto/artoo-20261005-144651); at the 1 Hz
  // /api/status samples where failedAllocs advanced in the 2026-10-05 artoo
  // runs (artoo-20261005-*/samples.jsonl) the largest block read 8,692 to
  // 21,492, so (inferred) it ran short between samples. The runs with no
  // failure bottomed at 12,276 (artoo-20261005-112400) and 12,788 (-151007),
  // so 12,000 / 16,000 stay as they were.
  //
  // heapFree has no floor (#355 grilling Q2b): it does not separate a healthy
  // droid from a failing one. Where allocations failed it read 19,084 to
  // 29,404 (highest at artoo-20261005-141337 line 322), and on the clean run
  // artoo-20261005-151007 (0 failures) it read 24,864 in the console sweep,
  // 27,712 in a shell script and 28,852 on Maintenance. Any floor that caught
  // the failures would colour a healthy artoo whenever a page is open.
  //
  // heapMin has no floor either (#355 grilling Q2): it is the lowest since the
  // last restart, so after any page load it reads low until a reboot with
  // nothing failing. That is the plain image's meaning; on a _profiler build
  // it is a window that restarts on every stream connect
  // (docs/troubleshooting.md). Both are readings, shown as numbers and never
  // coloured.
  const HEAP_FLOORS = Object.freeze({
    largestCritical: 12000,
    largestWarn: 16000,
  });

  // The largest free block in bytes, judged against the floors: "ok" above
  // the warn floor, "warn" at or below it, "fail" at or below the critical.
  // Every surface judges through this, so a reading on a floor reads the same
  // on each.
  const largestBlockState = (bytes) => {
    if (bytes > HEAP_FLOORS.largestWarn) return "ok";
    if (bytes > HEAP_FLOORS.largestCritical) return "warn";
    return "fail";
  };

  const HEAP_WORDS = Object.freeze({ ok: "Normal", warn: "Low", fail: "Critical" });

  const hasOwnKey = (obj, key) => Object.prototype.hasOwnProperty.call(obj, key);
  const healthSignal = (state, reason = "") => ({ state, reason });

  const evaluateSbus = (payload) => {
    const { state, word } = readRcLink(payload);
    return healthSignal(state, word);
  };

  // An AP-only droid is a normal droid, so "not joined" is not "degraded" -
  // and a payload that never carried these keys is one we have not heard from.
  // Both read off. There is no warn branch here on purpose: the payload
  // carries no measure of a join that exists and is unhealthy (wifiRssi is 0
  // whenever the station is not connected - deriveWiFiConnectivityFields,
  // src/web/api_status_serializers.cpp), and no threshold is defined for it.
  const evaluateWifi = (payload, unknown) => {
    const reported = hasOwnKey(payload, "wifiConnected") || hasOwnKey(payload, "wifiClientConnected");
    const connected = payload.wifiConnected === true || payload.wifiClientConnected === true;
    if (connected) return healthSignal("ok", "Connected");
    if (reported) return healthSignal("off", "Not joined");
    return healthSignal("off", unknown);
  };

  // A payload that never carried littleFsReady has not told us the mount
  // failed; it has told us nothing. Red is "stopped or refused", and claiming
  // it for a key we were never sent is the same defect as claiming amber.
  const evaluateFilesystem = (payload, unknown) => {
    if (!hasOwnKey(payload, "littleFsReady")) return healthSignal("off", unknown);
    return payload.littleFsReady === true
      ? healthSignal("ok", "Mounted")
      : healthSignal("fail", "Not ready");
  };

  const evaluateHeap = (payload, unknown) => {
    // Judge memory health by the Internal Data Heap's largest free block
    // (heapLargestBlock, include/heap_reading.h): the droid's own RAM, which
    // counts no IRAM on the artoo-esp32 and no PSRAM on the ESP32-P4. NOT
    // heapLargest8bit: that is the Buffer Reading admission sheds requests by,
    // and on the P4 it counts megabytes of PSRAM, so it stays high while the
    // internal heap runs out.
    //
    // A payload without heapLargestBlock (older firmware) is not judged from
    // heapFree, which has no floor (HEAP_FLOORS): it is a reading we cannot
    // judge, so grey.
    const largest = Number(payload.heapLargestBlock);
    if (!Number.isFinite(largest) || largest < 0) return healthSignal("off", unknown);
    const state = largestBlockState(largest);
    return healthSignal(state, HEAP_WORDS[state]);
  };

  // ---------------------------------------------------------------------------
  // protoR2link and the sound link: one word table for both
  //
  // The two share one serial line. protoR2link hands it to sound only while it
  // runs on WiFi fallback and takes it back at will (src/tasks/dome_link.cpp,
  // releaseUartToAudioRx and domeUartAcquire), so sound can be held by
  // protoR2link and protoR2link is never held by sound: a protoR2link "lost"
  // is always a real loss. The droid already says which state each link is in
  // - dome_link.state, and the sound block's rx_status - and this is the one
  // place a page turns that into a word and a light. No page reads the line
  // owner or combines it with a state to reach a verdict of its own (#422,
  // GLOSSARY.md "Health Signal").
  //
  // Each answer is { state, word, short }: `state` is the light (ok green,
  // fail red, off grey - neither table has an amber row), `word` is what a
  // page prints, and `short` is the Status Plate's form of it, set there in
  // capitals. `short` is the word itself wherever the table gives no short
  // form.
  //
  // `words` carries the Live Reading's two words (window.PALiveReading):
  // `unknown` for a link the frames never carry, and `waiting` for a
  // status of null, before the droid has sent a good frame.
  // ---------------------------------------------------------------------------
  const linkAnswer = (state, word, short = word) => ({ state, word, short });

  // While linked, the transport IS the value: the glossary's operator labels,
  // and the chip's short form of each (GLOSSARY.md "protoR2link Transport
  // Visibility").
  const PROTO_R2LINK_TRANSPORT_WORDS = Object.freeze({
    uart: linkAnswer("ok", "UART (slip ring)", "UART"),
    wifi: linkAnswer("ok", "WiFi (fallback)", "WIFI"),
  });

  const PROTO_R2LINK_WORDS = Object.freeze({
    disabled: linkAnswer("off", "Off"),
    // Enabled and never answered: a droid with no dome board fitted reads
    // exactly this, so it is not reporting rather than degraded.
    not_seen: linkAnswer("off", "Not seen"),
    // Heard, then stopped.
    lost: linkAnswer("fail", "Lost"),
  });

  const SOUND_LINK_WORDS = Object.freeze({
    off: linkAnswer("off", "Off"),
    // protoR2link holds the shared line, so nobody can ask the module. Not
    // reporting, and never the module's fault.
    held: linkAnswer("off", "Held by protoR2link"),
    noAnswer: linkAnswer("fail", "No answer"),
  });

  const requireLinkWords = (words, status) => {
    const { unknown, waiting } = words || {};
    if (typeof unknown !== "string" || unknown === "") {
      throw new TypeError("a link reading needs the Live Reading's word for an unknown field");
    }
    if (status === null && (typeof waiting !== "string" || waiting === "")) {
      throw new TypeError("a link reading of no frame needs the Live Reading's Waiting word");
    }
    return { unknown, waiting };
  };

  const isObject = (value) => value !== null && typeof value === "object";

  // protoR2link, read from the status frame's dome_link block. The firmware
  // emits that block on every frame (src/web/web_server.cpp), so a frame
  // without it is one that never carries it.
  const readProtoR2link = (status, words) => {
    const { unknown, waiting } = requireLinkWords(words, status);
    if (status === null) return linkAnswer("off", waiting);
    const link = isObject(status) ? status.dome_link : undefined;
    if (!isObject(link)) return linkAnswer("off", unknown);
    if (link.state === "connected") {
      return PROTO_R2LINK_TRANSPORT_WORDS[link.transport] || linkAnswer("ok", unknown);
    }
    return PROTO_R2LINK_WORDS[link.state] || linkAnswer("off", unknown);
  };

  // The sound link, read from a sound block: the status frame's `audio`, or
  // the same fields as GET /api/audio answers them (the Sound page reads
  // both). The frame has no `audio` key when the sound component is switched
  // off in config, so an absent block is Off rather than Unknown.
  const readSoundBlock = (audio, { unknown }) => {
    if (audio === undefined) return SOUND_LINK_WORDS.off;
    if (!isObject(audio)) return linkAnswer("off", unknown);
    // Saved on but off this boot: no module is behind it (#370).
    if (audio.output === "off") return SOUND_LINK_WORDS.off;
    // Ahead of link_ok on purpose: a held line also reports link_ok false,
    // and only rx_status tells it from a module that did not answer.
    if (audio.rx_status === "blocked_by_dome_uart") return SOUND_LINK_WORDS.held;
    if (audio.link_ok === true) {
      // The fitted module's registry display name, as its driver reports it.
      const name = typeof audio.driver === "string" && audio.driver !== "" ? audio.driver : unknown;
      return linkAnswer("ok", name);
    }
    if (audio.link_ok === false) return SOUND_LINK_WORDS.noAnswer;
    return linkAnswer("off", unknown);
  };

  const readSoundLink = (status, words) => {
    const checked = requireLinkWords(words, status);
    if (status === null) return linkAnswer("off", checked.waiting);
    return readSoundBlock(isObject(status) ? status.audio : undefined, checked);
  };

  // ---------------------------------------------------------------------------
  // Dome Rotation and the Foot Drive: one word table each, the shape Sound's is
  //
  // Both rows used to light green on what the droid COMMANDS - a target speed,
  // a drive command - which is not a report (GLOSSARY.md "Status Color": green
  // is nominal and reporting). Each answer is linkAnswer()'s { state, word,
  // short } plus `detail`, the firmware's own line for what it sent or
  // commands (src/web/status_json.cpp: the Dome Rotation share and pulse it
  // sent, "Command 120/0"), which a page may print under the word and never
  // lights.
  // ---------------------------------------------------------------------------
  const commanded = (answer, entry) =>
    ({ ...answer, detail: isObject(entry) && typeof entry.detail === "string" ? entry.detail : "" });

  // Which way Dome Rotation is turning the dome, from the share the droid
  // reports it SENT (the status frame's domeRotationSentPct, after the speed
  // limit) and the Positive turns Setting (domeRotation.positiveTurn: cw or
  // ccw). One rule for "stopped" on every surface: the sent share is exactly
  // 0, which is what a stop puts on the wire, so there is no threshold (#504).
  // A positive share turns the way Positive turns names. While that is not
  // set, the side of neutral is known and the direction is not: "Turning".
  // The droid cannot see the dome move, so each word is what was sent.
  const DOME_ROTATION_TURN_WORDS = Object.freeze({
    stopped: "Stopped",
    clockwise: "Clockwise",
    anticlockwise: "Anticlockwise",
    turning: "Turning",
  });
  const domeRotationWord = (sentPct, positiveTurn) => {
    if (sentPct === 0) return DOME_ROTATION_TURN_WORDS.stopped;
    if (positiveTurn !== "cw" && positiveTurn !== "ccw") return DOME_ROTATION_TURN_WORDS.turning;
    return (sentPct > 0) === (positiveTurn === "cw")
      ? DOME_ROTATION_TURN_WORDS.clockwise
      : DOME_ROTATION_TURN_WORDS.anticlockwise;
  };

  // The sent share, or null when the frame does not carry it: a firmware from
  // before #504 reports only the speed asked for, which is not what was sent.
  const domeRotationSentPct = (status) => {
    const sent = isObject(status) ? status.domeRotationSentPct : undefined;
    return typeof sent === "number" && Number.isFinite(sent) ? sent : null;
  };

  // A PWM ESC has no return wire, so nothing is ever heard from it: fitted, it
  // is grey and its word says what was sent. Never green, never red. The
  // entry's idle / spinning token is the firmware's own judgement of the same
  // sent share; the word is read from the share itself, so the Dome page and
  // this row cannot disagree.
  const DOME_ROTATION_DISABLED = linkAnswer("off", "Disabled");
  const DOME_ROTATION_STATES = Object.freeze(["idle", "spinning"]);

  const readDomeRotation = (status, { unknown, positiveTurn } = {}) => {
    if (!isObject(status) || status.domeEnabled !== true) return { ...DOME_ROTATION_DISABLED, detail: "" };
    const entry = isObject(status.domeRotation) ? status.domeRotation : null;
    const domeState = entry ? entry.state : null;
    if (DOME_ROTATION_STATES.includes(domeState)) {
      const sent = domeRotationSentPct(status);
      if (sent === null) return { ...linkAnswer("off", unknown), detail: "" };
      return commanded(linkAnswer("off", domeRotationWord(sent, positiveTurn)), entry);
    }
    // A state we have no branch for is one we do not understand, which is not
    // reporting rather than degraded. The state string stays in the word so
    // the row still says what arrived.
    if (typeof domeState === "string" && domeState.length > 0) {
      return commanded(linkAnswer("off", `${unknown} (${domeState})`), entry);
    }
    return { ...linkAnswer("off", unknown), detail: "" };
  };

  // The Foot Drive is heard only through its backend's feedback: the frame
  // carries the `hoverboard` block while those readings are valid, and drops it
  // once they go stale (src/web/status_json.cpp, src/tasks/drive.cpp).
  //
  // The `drive` key follows the SAVED Foot Drive toggle, not what this boot
  // started: the frame reads it from the live config cache
  // (src/web/web_server.cpp captureStatusJsonInputs), while DriveTask reads it
  // once at boot (enableDrive applies at reboot). So no key is "switched off
  // in Configuration", and a toggle saved on and not yet restarted carries the
  // key with no drive running behind it - which reads "No answer" here until
  // the restart. Telling those apart needs a boot-state field in the frame.
  //
  // Which Foot Drive this boot runs is the frame's `footDrive` (#545): its
  // name is the word for a drive heard, and its reportsFeedback says whether
  // silence is a fault. One that reports nothing - the Flipsky Mini V6 MK5 on
  // R/C PWM - reads grey, as Wiring's row does. Never the family's capability
  // word: the same product reports over VESC UART and not over R/C PWM. A
  // frame without `footDrive` comes from a firmware older than #545, which
  // names nothing, so the heard word is a neutral one.
  const FOOT_DRIVE_WORDS = Object.freeze({
    off: linkAnswer("off", "Off"),
    heard: linkAnswer("ok", "Readings arriving"),
    reportsNothing: linkAnswer("off", "Reports nothing back"),
    noAnswer: linkAnswer("fail", "No answer"),
  });

  // Why a Foot Drive over VESC UART is not driving: the frame's
  // footDrive.link (#555). Each was "No answer" before, and stays red: the
  // droid is not driving and the builder has the next move. Finding ESC 2 is
  // grey, as nothing has been heard yet. `driving`, an absent word or one this
  // table does not know reads as before.
  const FOOT_DRIVE_LINK_WORDS = Object.freeze({
    finding: linkAnswer("off", "Finding ESC 2"),
    waiting_both: linkAnswer("fail", "Refusing to drive: ESC not answering"),
    refused_no_id: linkAnswer("fail", "Refusing to drive: no ESC 2"),
    refused_many_ids: linkAnswer("fail", "Refusing to drive: too many ESCs"),
  });

  const runningFootDrive = (status) => (isObject(status) && isObject(status.footDrive) ? status.footDrive : null);

  const readFootDrive = (status) => {
    const entry = isObject(status) ? status.drive : undefined;
    if (entry === undefined) return { ...FOOT_DRIVE_WORDS.off, detail: "" };
    const running = runningFootDrive(status);
    // Ahead of the readings: the last pair can still be fresh for a moment
    // after an ESC goes quiet and the feet are held.
    const link = running?.link;
    if (typeof link === "string" && Object.hasOwn(FOOT_DRIVE_LINK_WORDS, link)) {
      return commanded(FOOT_DRIVE_LINK_WORDS[link], entry);
    }
    if (isObject(status.hoverboard)) {
      const name = typeof running?.name === "string" && running.name !== "" ? running.name : null;
      return commanded(name ? linkAnswer("ok", name) : FOOT_DRIVE_WORDS.heard, entry);
    }
    if (running?.reportsFeedback === false) return commanded(FOOT_DRIVE_WORDS.reportsNothing, entry);
    return commanded(FOOT_DRIVE_WORDS.noAnswer, entry);
  };

  // Each foot's ESC kill switch (operator, 2026-12-06 on #545), from the
  // `hoverboard` block's killSwitchL / killSwitchR, which a Foot Drive sends
  // only where it reports one: the Flipsky Mini V6 MK5 over VESC UART. null -
  // no row at all - on any other droid, or with the Foot Drive switched off.
  // On is amber, not red: the droid holds the kill line low itself while the
  // estop is latched (#542), and either way the next move is the builder's.
  // Off is green, because it was heard. Readings that have not arrived read
  // the Live Reading's Unknown, grey.
  const KILL_SWITCH_KEYS = Object.freeze({ left: "killSwitchL", right: "killSwitchR" });
  const readFootKillSwitch = (status, side, { unknown } = {}) => {
    if (!isObject(status) || status.drive === undefined) return null;
    if (runningFootDrive(status)?.protocol !== "vesc_uart") return null;
    const value = isObject(status.hoverboard) ? status.hoverboard[KILL_SWITCH_KEYS[side]] : undefined;
    if (value === true) return linkAnswer("warn", "Kill switch on");
    if (value === false) return linkAnswer("ok", "Kill switch off");
    return linkAnswer("off", unknown);
  };

  // ---------------------------------------------------------------------------
  // The RC receiver's link: one word table, read by Health, the Status Plate's
  // RC LINK chip (`short`) and Wiring's receiver row (#399)
  //
  // Every receiver input is read, rcCh1..rcCh6. rcCh1 is the drive receiver
  // except in single_sbus + useCh2, where the firmware routes it to rcCh2 and
  // omits rcCh1 entirely (src/web/status_json.cpp, the enableRcCh1 guard), so
  // reading rcCh1 alone would say "no RC" on a working droid. rcCh3..rcCh6
  // only ever report `ready` or `standby`, so they never outrank a link state;
  // with no rcCh1/rcCh2 on they say a spare wire is on, not that nothing is.
  //
  // The worst state across every receiver input that reports one, plus the
  // hardware failsafe bit - the half that would otherwise be missed: a radio
  // switched off makes the receiver assert failsafe while it keeps sending
  // frames, so the channel still reads `active` and only `sbusHwFailsafe` says
  // the link is dead. The channel states are the firmware's
  // (src/web/status_json.cpp). `sbusSignalLost` is not read: the boot arms
  // the SBUS watchdog before any frame (src/main.cpp), so it is true while a
  // receiver has simply not been heard yet, which `not_seen` already says.
  //
  // Standard PWM inputs say `ready`: the firmware publishes that they are
  // enabled and nothing whatever about whether pulses arrive (PWM loss submits
  // a zero frame and raises no failsafe, src/tasks/rc_input.cpp
  // dispatchStandardPwmInputs). So they read Unmeasured, grey - nothing is
  // wrong, nothing was measured. The plate said "PWM" until the operator
  // settled that word on 2026-09-17: a mode reads like a thing that is fine.
  // ---------------------------------------------------------------------------
  const RC_LINK_WORDS = Object.freeze({
    failsafe: linkAnswer("fail", "HW failsafe", "Failsafe"),
    lost: linkAnswer("fail", "Signal lost", "Lost"),
    noFrames: linkAnswer("off", "No frames"),
    framesOk: linkAnswer("ok", "Frames ok", "OK"),
    unmeasured: linkAnswer("off", "Unmeasured"),
    standby: linkAnswer("off", "Standby"),
    // No receiver input switched on at all.
    noInput: linkAnswer("off", "No RC input", "Off"),
  });

  const readRcLink = (status) => {
    if (isObject(status) && status.sbusHwFailsafe === true) return RC_LINK_WORDS.failsafe;
    const states = RC_CHANNEL_KEYS.filter((key) => isObject(status) && hasOwnKey(status, key))
      .map((key) => (isObject(status[key]) ? status[key].state : undefined));
    if (states.length === 0) return RC_LINK_WORDS.noInput;
    if (states.includes("signal_lost")) return RC_LINK_WORDS.lost;
    if (states.includes("not_seen")) return RC_LINK_WORDS.noFrames;
    if (states.includes("active")) return RC_LINK_WORDS.framesOk;
    if (states.includes("ready")) return RC_LINK_WORDS.unmeasured;
    return RC_LINK_WORDS.standby;
  };

  const evaluateDomeLink = (payload, unknown) => {
    const { state, word } = readProtoR2link(payload, { unknown });
    return healthSignal(state, word);
  };

  const evaluateSound = (payload, unknown) => {
    const { state, word } = readSoundLink(payload, { unknown });
    return healthSignal(state, word);
  };

  // A signal is a state and one word (the header above). The word now says
  // what the grey is about by itself - Stopped, Clockwise, Anticlockwise -
  // and the sent figure is the Readouts card's line and the Dome page's
  // number; riding after the word, it pushed the row's name onto two lines
  // (#504).
  const evaluateDomeRotation = (payload, unknown, { positiveTurn } = {}) => {
    const { state, word } = readDomeRotation(payload, { unknown, positiveTurn });
    return healthSignal(state, word);
  };

  // A row only on a droid that has the signal (readFootKillSwitch): null
  // leaves it out of the grid and the count.
  const evaluateFootKillSwitch = (side) => (payload, unknown) => {
    const answer = readFootKillSwitch(payload, side, { unknown });
    return answer ? healthSignal(answer.state, answer.word) : null;
  };

  const HEALTH_EVALUATORS = Object.freeze({
    "h-sbus": evaluateSbus,
    "h-wifi": evaluateWifi,
    "h-fs": evaluateFilesystem,
    "h-heap": evaluateHeap,
    "h-dome-link": evaluateDomeLink,
    "h-sound": evaluateSound,
    "h-dome-esc": evaluateDomeRotation,
    "h-foot-kill-l": evaluateFootKillSwitch("left"),
    "h-foot-kill-r": evaluateFootKillSwitch("right"),
  });

  // `unknown` is the Live Reading's word for a field the frame does not carry
  // (window.PALiveReading.UNKNOWN). Required: a model that fell back to a word
  // of its own is exactly the drift the Live Reading exists to stop.
  // `positiveTurn` is the Positive turns Setting (GET /api/config
  // domeRotation.positiveTurn), which names Dome Rotation's direction; left
  // out, a turning dome reads "Turning".
  const deriveHealthSignals = (payload, { unknown, positiveTurn } = {}) => {
    if (typeof unknown !== "string" || unknown === "") {
      throw new TypeError("deriveHealthSignals needs the Live Reading's word for an unknown field");
    }
    const safePayload = payload && typeof payload === "object" ? payload : {};

    // An evaluator's null is a signal this droid does not have (the kill
    // switch rows): it is left out, not drawn as an invalid state.
    return Object.entries(HEALTH_EVALUATORS).flatMap(([id, evaluate]) => {
      const signal = evaluate(safePayload, unknown, { positiveTurn });
      if (signal === null) return [];
      const resolved = signal && typeof signal === "object"
        ? signal
        : healthSignal("off", "Invalid state");
      return [{
        id,
        state: resolved.state,
        reason: resolved.reason || "",
      }];
    });
  };

  const api = Object.freeze({
    INDICATOR_STATE_LABELS,
    HEAP_FLOORS,
    largestBlockState,
    deriveHealthSignals,
    readProtoR2link,
    readSoundLink,
    readDomeRotation,
    domeRotationWord,
    domeRotationSentPct,
    readFootDrive,
    readFootKillSwitch,
    readRcLink,
    RC_LINK_WORDS,
  });

  if (typeof window !== "undefined") {
    window.PAHealthSignals = api;
  }

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  }
})();
