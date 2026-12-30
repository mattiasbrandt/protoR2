// =============================================================================
// drive.js
//
// Drive page controller.
// - Safety commands and hold-to-drive controls
// - Live status via shared SSE stream (poll fallback)
// - Config load/save via shared API helper
// =============================================================================
(() => {
  // Latching is the Operator Shell's control and is on every surface
  // (ADR 0048); this surface keeps the release, because the direction that
  // lets a latched droid move again should stay somewhere an operator went on
  // purpose.
  const enableWebControlButton = document.getElementById("enable-web-control-button");
  const disableWebControlButton = document.getElementById("disable-web-control-button");
  const controlFeedback = document.getElementById("control-feedback");

  const statusFailsafeLabel = document.getElementById("status-failsafe-label");
  const steerFill = document.getElementById("steer-fill");
  const steerThumb = document.getElementById("steer-thumb");
  const steerValue = document.getElementById("steer-value");
  const throttleFill = document.getElementById("throttle-fill");
  const throttleThumb = document.getElementById("throttle-thumb");
  const throttleValue = document.getElementById("throttle-value");
  const wheelControllerCard = document.getElementById("wheel-controller-card");
  const hbNoData    = document.getElementById("hb-no-data");
  const hbDataGrid  = document.getElementById("hb-data-grid");
  const hbBattery   = document.getElementById("hb-battery");
  const hbBoardTemp = document.getElementById("hb-board-temp");
  const hbSpeed     = document.getElementById("hb-speed");
  const hbCurrentRow = document.getElementById("hb-current-row");
  const hbCurrent   = document.getElementById("hb-current");


  const speedLimitMax = document.getElementById("speed-limit-max");
  const speedLimitMaxReadout = document.getElementById("speed-limit-max-readout");
  const speedPresetSlow = document.getElementById("speed-preset-slow");
  const speedPresetSlowReadout = document.getElementById("speed-preset-slow-readout");
  const speedPresetNormal = document.getElementById("speed-preset-normal");
  const speedPresetNormalReadout = document.getElementById("speed-preset-normal-readout");
  const speedPresetTurbo = document.getElementById("speed-preset-turbo");
  const speedPresetTurboReadout = document.getElementById("speed-preset-turbo-readout");
  const presetValueSlow = document.getElementById("preset-value-slow");
  const presetValueNormal = document.getElementById("preset-value-normal");
  const presetValueTurbo = document.getElementById("preset-value-turbo");
  const presetSummary = document.getElementById("preset-summary");
  const webDriveTimeout = document.getElementById("web-drive-timeout");
  const configFeedback = document.getElementById("config-feedback");
  const presetFeedback = document.getElementById("preset-feedback");
  const presetDistinctHint = document.getElementById("preset-distinct-hint");
  const driveDisabledCard = document.getElementById("drive-disabled-card");
  const smoothDriveState = document.getElementById("smooth-drive-state");
  const smoothDriveEscHint = document.getElementById("smooth-drive-esc-hint");
  const smoothDriveStarting = document.getElementById("smooth-drive-starting");
  const smoothDriveOff = document.getElementById("smooth-drive-off");

  // Smooth Drive's Settings (POST /api/config, docs/api.md): one row each, so
  // a Setting added here is in the form, the readouts, "Use starting values"
  // and "Off" alike. "Off" sets each to its neutral value, which is also what
  // a field the droid does not send reads as.
  const SMOOTH_DRIVE = [
    { field: "timeToSpeedMs", id: "time-to-speed", starting: 800, neutral: 0, unit: " ms" },
    { field: "timeToStopMs", id: "time-to-stop", starting: 400, neutral: 0, unit: " ms" },
    { field: "timeToFullTurnMs", id: "time-to-full-turn", starting: 500, neutral: 0, unit: " ms" },
    { field: "steeringLimitPct", id: "steering-limit", starting: 50, neutral: 100, unit: "%" },
    { field: "responseCurvePct", id: "response-curve", starting: 30, neutral: 0, unit: "%" },
  ].map((setting) => ({
    ...setting,
    input: document.getElementById(setting.id),
    readout: document.getElementById(`${setting.id}-readout`),
  }));

  const driveButtons = document.querySelectorAll("[data-drive-speed]");
  const presetButtons = document.querySelectorAll("[data-speed-preset]");
  let holdTimer = null;
  // The ms between two commands of a held button, and of the zeros after one.
  const HOLD_LOOP_MS = 50;
  // Whether the pad's buttons are live (updateDriveControlsEnabled()).
  let padLive = false;
  // The longer of the saved Time to stop and Time to full turn, which the
  // zeros after a release last for: speed eases off on the one, steering on
  // the other.
  let savedReleaseTailMs = 0;
  // Whether the saved Foot Drive ramps by itself as well: the Flipsky Mini V6
  // MK5 on R/C PWM. Over VESC UART the droid sends the duty itself and the
  // ESC does not ramp it.
  let escRampsToo = false;
  // The one key the hold loop is sending for. A second press takes it over,
  // and only this key's release ends the loop or sends its zero. Gating keeps
  // it, so a release that still arrives after the pad is gated sends its zero.
  let heldButton = null;
  let driveHardwareEnabled = true;
  let webControlEnabled = false;
  // The Live Reading's answers about the estop (data/live_reading.js): the
  // feet's acts are live only on a heard, clear one, and a preset switch is
  // held back on a heard latch.
  let moveActsLive = false;
  let estopLatched = false;
  // The radio's failsafe zeroes the browser's drive too, so the acts are held
  // with it. The web-drive timeout is not: the next act is what ends it
  // (data/live_reading.js, radioHoldsFeetIn).
  let radioHoldsFeet = false;
  let saveInFlight = false;
  let saveQueued = false;
  let currentSpeedLimitMax = null;
  let currentSpeedPreset = null;
  // Where a builder switches the feet on. The act names the component and not
  // the connector it lands on: S1 is the Artoo PCB's silkscreen, and a
  // FireBeetle 2 prints GPIO numbers there instead (#348). Which pins the lane
  // uses is Wiring's answer, read from the running board.
  const setupActionText = window.PAUi?.setupActionText || ((action) => `${action} in Configuration`);
  const FEET_OFF_LINE = `Foot Drive is switched off. ${setupActionText("Switch it on")}.`;

  const FAILSAFE_SOURCE_LABELS = {
    0: "None",
    1: "SBUS timeout",
    2: "SBUS hardware",
    3: "SBUS2 timeout",
    4: "Web timeout",
    5: "Estop command",
    6: "Watchdog reset",
  };

  // The preset's operator-facing name. It was a snail, a bare word and a
  // lightning bolt, which is three treatments for three answers to one
  // question; an operator surface carries no emoji at all (ADR 0066).
  const PRESET_LABELS = {
    slow: "Slow",
    normal: "Normal",
    turbo: "Turbo",
  };

  const formatFailsafeSource = (source) => {
    const parsed = Number(source);
    if (Number.isFinite(parsed)) {
      const label = FAILSAFE_SOURCE_LABELS[parsed] || window.PALiveReading.UNKNOWN;
      return `${label} (${parsed})`;
    }
    // In the section head's subtitle, which is written in lower case.
    if (source === undefined || source === null || source === "") return window.PALiveReading.UNKNOWN.toLowerCase();
    return String(source);
  };

  const parsePresetNumber = (value) => {
    const parsed = Number(value);
    return Number.isFinite(parsed) ? Math.round(parsed) : null;
  };

  const parsePresetId = (value) => {
    if (value === "slow" || value === "normal" || value === "turbo") return value;
    return null;
  };

  // The Speed preset section's subtitle: which limit the droid is actually
  // sitting on, computed from what it answered rather than typed into the
  // markup (ADR 0066, docs/ui-copy-voice.md rule 8). A preset is a chosen
  // posture, so this is a word and a number and never a color (GLOSSARY.md
  // "Status Color"). A limit that matches no preset says so instead of
  // rounding itself to the nearest one, because the buttons above would then
  // disagree with the head.
  const presetSummaryText = (activePreset) => {
    if (currentSpeedLimitMax === null) return "";
    if (!activePreset) return `limit ${currentSpeedLimitMax} · no preset matches`;
    return `${PRESET_LABELS[activePreset]} · limit ${currentSpeedLimitMax}`;
  };

  const updatePresetHighlight = () => {
    // No early-out on an empty button list. The section head reports the LIMIT
    // the droid is on, which exists whether or not the three preset buttons
    // rendered, and forEach over an empty list is already a no-op.
    const slow = parsePresetNumber(speedPresetSlow?.value);
    const normal = parsePresetNumber(speedPresetNormal?.value);
    const turbo = parsePresetNumber(speedPresetTurbo?.value);

    let activePreset = currentSpeedPreset;
    if (!activePreset && currentSpeedLimitMax !== null) {
      if (currentSpeedLimitMax === slow) activePreset = "slow";
      else if (currentSpeedLimitMax === normal) activePreset = "normal";
      else if (currentSpeedLimitMax === turbo) activePreset = "turbo";
    }

    presetButtons.forEach((button) => {
      const isActive = button.dataset.speedPreset === activePreset;
      button.classList.toggle("preset-active", isActive);
      button.classList.toggle("selected", isActive);
      button.setAttribute("aria-pressed", isActive ? "true" : "false");
    });

    if (presetSummary) presetSummary.textContent = presetSummaryText(activePreset);
  };

  const presetsAreDistinct = () => {
    const slow = parsePresetNumber(speedPresetSlow?.value);
    const normal = parsePresetNumber(speedPresetNormal?.value);
    const turbo = parsePresetNumber(speedPresetTurbo?.value);
    if (slow === null || normal === null || turbo === null) return true;
    return slow !== normal && slow !== turbo && normal !== turbo;
  };

  const updatePresetDistinctHint = () => {
    const distinct = presetsAreDistinct();
    const duplicate = !distinct;
    [speedPresetSlow, speedPresetNormal, speedPresetTurbo].forEach((input) => {
      if (!input) return;
      if (duplicate) input.setAttribute("aria-invalid", "true");
      else input.removeAttribute("aria-invalid");
    });
    presetDistinctHint?.classList.toggle("hidden", distinct);
    return distinct;
  };



  const setDriveHardwareEnabled = (enabled) => {
    driveHardwareEnabled = enabled;
    updateDriveControlsEnabled();
  };

  const updateDriveControlsEnabled = () => {
    const presetsEnabled = driveHardwareEnabled && webControlEnabled && moveActsLive;
    const driveEnabled = presetsEnabled && !radioHoldsFeet;
    padLive = driveEnabled;
    window.PAApi.gateControls(Array.from(driveButtons), driveEnabled);
    window.PAApi.gateControls(Array.from(presetButtons), presetsEnabled);

    const controlsEnabled = driveHardwareEnabled;
    const gatedControls = [
      enableWebControlButton,
      disableWebControlButton,
    ];
    window.PAApi.gateControls(gatedControls, controlsEnabled);

    driveDisabledCard?.classList.toggle("hidden", driveHardwareEnabled);

    if (!driveEnabled) {
      stopHoldLoop();
      driveButtons.forEach((btn) => btn.classList.remove("active"));
    }
  };

  const postCommand = async (path, label) => {
    if (!window.PAApi) return;
    if (!driveHardwareEnabled && path.startsWith("/api/web-control")) {
      window.PAUtils.showFeedback(controlFeedback, FEET_OFF_LINE, "warning");
      return;
    }
    window.PAUtils.showFeedback(controlFeedback, `${label}...`);
    try {
      await window.PAApi.postForm(path, {}, { timeoutMs: 3000 });
      window.PAUtils.showFeedback(controlFeedback, `${label} sent at ${new Date().toLocaleTimeString()}`, "success");
    } catch (error) {
      window.PAUtils.showFeedback(controlFeedback, `${label} failed: ${window.PAApi.messageFor(error)}`, "error");
    }
  };

  // `stop` marks a commanded stop, which the droid applies at once rather
  // than easing to it (POST /api/drive, docs/api.md). speed and steer go too,
  // so older firmware without the field still stops.
  const postDriveCommand = async (speed, steer, stop = false) => {
    if (!window.PAApi) return;
    if (!webControlEnabled) {
      window.PAUtils.showFeedback(controlFeedback, "Web control is off. Turn it on above.", "warning");
      return;
    }
    if (!driveHardwareEnabled) {
      window.PAUtils.showFeedback(controlFeedback, FEET_OFF_LINE, "warning");
      return;
    }
    try {
      const fields = { speed: String(speed), steer: String(steer) };
      if (stop) fields.stop = "true";
      await window.PAApi.postForm("/api/drive", fields, { timeoutMs: 2500 });
    } catch (error) {
      window.PAUtils.showFeedback(controlFeedback, `Drive command failed: ${window.PAApi.messageFor(error)}`, "error");
    }
  };

  const postSpeedPreset = async (preset) => {
    if (!window.PAApi) return;
    if (!webControlEnabled) {
      window.PAUtils.showFeedback(presetFeedback, "Web control is off. Turn it on above.", "warning");
      return;
    }
    if (!driveHardwareEnabled) {
      window.PAUtils.showFeedback(presetFeedback, FEET_OFF_LINE, "warning");
      return;
    }
    if (estopLatched) {
      window.PAUtils.showFeedback(presetFeedback, "Preset switch blocked while estop is latched.", "warning");
      return;
    }

    const presetLabel = PRESET_LABELS[preset] || preset;
    window.PAUtils.showFeedback(presetFeedback, `Applying ${presetLabel} preset...`);
    try {
      const result = await window.PAApi.postForm("/api/drive/speed-preset", { preset }, { timeoutMs: 3000 });
      const applied = parsePresetNumber(result?.data?.speedLimitMax);
      const appliedPreset = parsePresetId(result?.data?.preset);
      if (applied !== null) {
        currentSpeedLimitMax = applied;
        if (speedLimitMax) speedLimitMax.value = String(applied);
        if (speedLimitMaxReadout) speedLimitMaxReadout.textContent = String(applied);
      }
      currentSpeedPreset = appliedPreset;
      updatePresetHighlight();
      window.PAUtils.showFeedback(presetFeedback, `${presetLabel} preset applied${applied !== null ? ` (${applied})` : ""}.`, "success");
    } catch (error) {
      window.PAUtils.showFeedback(presetFeedback, `Preset switch failed: ${window.PAApi.messageFor(error)}`, "error");
    }
  };

  const stopHoldLoop = () => {
    if (holdTimer !== null) {
      window.clearInterval(holdTimer);
      holdTimer = null;
    }
  };

  // A command loop, not a poll: it is what a held button is doing to the droid,
  // so it is NOT owned by the shell's surface polling (#360). Unmounting a
  // surface must never drop a drive frame, and the release handlers below --
  // pointerup, pointerleave, pointercancel -- are what end it.
  const startHoldLoop = (speed, steer, stop) => {
    stopHoldLoop();
    postDriveCommand(speed, steer, stop);
    holdTimer = window.setInterval(() => {
      postDriveCommand(speed, steer, stop);
    }, HOLD_LOOP_MS);
  };

  // Letting go of a direction button with Smooth Drive on. One zero alone
  // would let the droid's web control timeout (100 ms at least) resolve as a
  // stop now and cut the slow-down short, so the ordinary zero goes on at the
  // hold loop's rate until the longer of the saved Time to stop and Time to
  // full turn has passed. It rides the
  // hold loop's timer: a new press, or the pad being gated, ends it at once.
  // It sends only zeros, so a page that dies during it still stops the droid
  // at the timeout. Ticks are counted rather than timed: a browser fires an
  // interval late, never early, so the zeros last at least that long.
  const startReleaseTail = () => {
    stopHoldLoop();
    postDriveCommand(0, 0);
    const tailMs = savedReleaseTailMs;
    if (!padLive || !(tailMs > 0)) return;
    let ticks = 0;
    holdTimer = window.setInterval(() => {
      ticks += 1;
      if (ticks * HOLD_LOOP_MS >= tailMs) {
        stopHoldLoop();
        return;
      }
      postDriveCommand(0, 0);
    }, HOLD_LOOP_MS);
  };

  driveButtons.forEach((button) => {
    const speed = button.dataset.driveSpeed;
    const steer = button.dataset.driveSteer;
    const stop = button.dataset.driveStop !== undefined;

    const forget = () => {
      heldButton = null;
      button.classList.remove("active");
      stopHoldLoop();
    };

    // The dead-man release: the held key always sends its zero, whichever
    // pointer event ends the press. Any other key sends nothing, so a pointer
    // crossing Stop does not stop the droid hard, and letting go of a key a
    // second press took over does not end that press. Stop's own release
    // carries the stop too, once: only the newest command is kept between two
    // drive ticks, and a plain zero would replace it. A direction key's zero
    // lasts the Time to stop (startReleaseTail()).
    const release = () => {
      if (heldButton !== button) return;
      forget();
      if (stop) postDriveCommand(0, 0, true);
      else startReleaseTail();
    };

    button.addEventListener("pointerdown", () => {
      heldButton?.classList.remove("active");
      heldButton = button;
      button.classList.add("active");
      startHoldLoop(speed, steer, stop);
    });
    button.addEventListener("pointerup", release);
    // No button down on a leave means the press ended where the page could not
    // see it, such as on a key gated mid-press: forget it without sending, or
    // a later hover would send its zero. A drag off a pressed key still has a
    // button down and sends its zero.
    button.addEventListener("pointerleave", (event) => {
      if (heldButton === button && event.buttons === 0) {
        forget();
        return;
      }
      release();
    });
    button.addEventListener("pointercancel", release);
  });


  const VSLIDER_TRACK_H = 160;
  const VSLIDER_THUMB_H = 24;

  const updateVSlider = (thumbEl, fillEl, valueEl, val, max) => {
    const safeMax = max > 0 ? max : 600;
    const clamped = Math.max(-safeMax, Math.min(safeMax, Number.isFinite(val) ? val : 0));
    // pct: 0% = top (+max), 50% = center (0), 100% = bottom (-max)
    const pct = 50 - (clamped / safeMax) * 50;
    const thumbTop = Math.max(0, Math.min(VSLIDER_TRACK_H - VSLIDER_THUMB_H,
      (pct / 100) * VSLIDER_TRACK_H - VSLIDER_THUMB_H / 2));
    if (thumbEl) thumbEl.style.top = `${thumbTop}px`;
    const thumbCenterPx = thumbTop + VSLIDER_THUMB_H / 2;
    const centerPx = VSLIDER_TRACK_H / 2;
    if (fillEl) {
      const top = Math.min(centerPx, thumbCenterPx);
      const height = Math.abs(thumbCenterPx - centerPx);
      fillEl.style.top = `${top}px`;
      fillEl.style.height = `${height}px`;
    }
    if (valueEl) valueEl.textContent = String(Math.round(clamped));
  };

  const updateDriveSliders = (steer, speed) => {
    const max = currentSpeedLimitMax !== null ? currentSpeedLimitMax : 600;
    updateVSlider(steerThumb, steerFill, steerValue, steer, max);
    updateVSlider(throttleThumb, throttleFill, throttleValue, speed, max);
  };

  const renderHoverboard = (hb) => {
    const batteryV = Number(hb?.batteryV);
    const boardTempC = Number(hb?.boardTempC);
    const speedR = Number(hb?.speedR);
    const speedL = Number(hb?.speedL);
    const currentL = Number(hb?.currentL);
    const currentR = Number(hb?.currentR);

    const hasTelemetry = Number.isFinite(batteryV) && Number.isFinite(boardTempC) &&
      Number.isFinite(speedR) && Number.isFinite(speedL);
    if (!hasTelemetry) {
      if (hbNoData) {
        // An empty state says why it is empty and offers the act that ends it.
        // Which of the two it is matters: one is a wheel controller that has
        // not spoken yet, the other is a droid whose feet were never switched
        // on, and only the second has anything for the builder to do.
        hbNoData.textContent = driveHardwareEnabled
          ? "Nothing from the wheel controller yet."
          : FEET_OFF_LINE;
        hbNoData.style.display = "";
      }
      if (hbDataGrid) hbDataGrid.style.display = "none";
      return;
    }

    if (hbNoData) hbNoData.style.display = "none";
    if (hbDataGrid) hbDataGrid.style.display = "";
    if (hbBattery) hbBattery.textContent = `${batteryV.toFixed(1)} V`;
    if (hbBoardTemp) hbBoardTemp.textContent = `${boardTempC.toFixed(1)} °C`;
    if (hbSpeed) hbSpeed.textContent = `R ${Math.round(speedR)} / L ${Math.round(speedL)} RPM`;

    const safeCurrentL = Number.isFinite(currentL) ? currentL : 0;
    const safeCurrentR = Number.isFinite(currentR) ? currentR : 0;
    const hasCurrent = Math.abs(safeCurrentL) > 0.01 || Math.abs(safeCurrentR) > 0.01;
    if (hbCurrentRow) hbCurrentRow.style.display = hasCurrent ? "" : "none";
    if (hbCurrent) hbCurrent.textContent = `L ${safeCurrentL.toFixed(1)} A / R ${safeCurrentR.toFixed(1)} A`;
  };

  const renderReading = (reading) => {
    // The Live Reading decides the latch for every reader. This page used to
    // answer it with a truthy read of the frame's own field, which is a
    // different question: a field that did not arrive must not answer it at
    // all, and a lost link is not a clear estop either (#346, #359, #419).
    moveActsLive = reading.moveActsLive;
    estopLatched = reading.estopLatched;
    const payload = reading.status;
    if (payload === null) {
      updateDriveControlsEnabled();
      return;
    }
    webControlEnabled = !!payload.webControlEnabled;
    radioHoldsFeet = window.PALiveReading.radioHoldsFeetIn(payload);
    // /api/status omits the "drive" key entirely when the peripheral is
    // disabled. Key presence = enabled; absence = disabled. This differs from
    // renderConfig() which reads components.drive.enabled explicitly.
    // setDriveHardwareEnabled() re-gates the controls.
    setDriveHardwareEnabled(Boolean(payload.drive));
    if (statusFailsafeLabel) statusFailsafeLabel.textContent = formatFailsafeSource(payload.failsafeSource);
    const driveSpeed = Number(payload.driveSpeed);
    const driveSteer = Number(payload.driveSteer);
    updateDriveSliders(driveSteer, driveSpeed);
    // The wheel controller's card exists only for a Foot Drive that reports
    // readings back: the frame's footDrive, the one this boot runs (#545),
    // never the family's capability word, since the Flipsky Mini V6 MK5
    // reports over VESC UART and not over R/C PWM. It starts hidden
    // (data/drive.html), so a Foot Drive that reports nothing never shows a
    // card waiting for readings that cannot come. A frame without footDrive
    // comes from a firmware older than #545, which runs only a Foot Drive
    // that reports: the card shows once its readings do.
    if (wheelControllerCard) {
      wheelControllerCard.hidden = payload.footDrive
        ? payload.footDrive.reportsFeedback !== true
        : payload.hoverboard === undefined || payload.hoverboard === null;
    }
    renderHoverboard(payload.hoverboard);
    updatePresetHighlight();
  };
  const renderConfig = (payload) => {
    const drive = payload?.drive || {};
    const components = payload?.components || {};
    if (speedLimitMax) speedLimitMax.value = drive.speedLimitMax;
    if (speedLimitMaxReadout) speedLimitMaxReadout.textContent = drive.speedLimitMax ?? "—";
    if (speedPresetSlow) speedPresetSlow.value = drive.speedPresetSlow;
    if (speedPresetSlowReadout) speedPresetSlowReadout.textContent = drive.speedPresetSlow ?? "—";
    if (speedPresetNormal) speedPresetNormal.value = drive.speedPresetNormal;
    if (speedPresetNormalReadout) speedPresetNormalReadout.textContent = drive.speedPresetNormal ?? "—";
    if (speedPresetTurbo) speedPresetTurbo.value = drive.speedPresetTurbo;
    if (speedPresetTurboReadout) speedPresetTurboReadout.textContent = drive.speedPresetTurbo ?? "—";
    if (webDriveTimeout) webDriveTimeout.value = drive.webDriveTimeoutMs;
    SMOOTH_DRIVE.forEach(({ field, input, neutral }) => {
      if (input) input.value = drive[field] ?? neutral;
    });
    savedReleaseTailMs = Math.max(Number(drive.timeToStopMs) || 0, Number(drive.timeToFullTurnMs) || 0);
    const footDrive = components.footDrive || {};
    escRampsToo = footDrive.member === "flipsky_vesc" && footDrive.protocol === "rc_pwm";
    renderSmoothDrive();
    if (presetValueSlow) presetValueSlow.textContent = drive.speedPresetSlow != null ? String(drive.speedPresetSlow) : "";
    if (presetValueNormal) presetValueNormal.textContent = drive.speedPresetNormal != null ? String(drive.speedPresetNormal) : "";
    if (presetValueTurbo) presetValueTurbo.textContent = drive.speedPresetTurbo != null ? String(drive.speedPresetTurbo) : "";

    currentSpeedLimitMax = parsePresetNumber(drive.speedLimitMax);
    currentSpeedPreset = parsePresetId(drive.speedPreset);
    updatePresetHighlight();
    updatePresetDistinctHint();
    setDriveHardwareEnabled(Boolean(components.drive?.enabled));

    window.PAUtils.showFeedback(configFeedback, `Settings loaded at ${new Date().toLocaleTimeString()}`, "success");
  };

  // The faders' readouts and the line by the speed preset, from the faders.
  const renderSmoothDrive = () => {
    let on = false;
    SMOOTH_DRIVE.forEach(({ input, readout, neutral, unit }) => {
      const raw = input?.value;
      const value = raw == null || raw === "" ? neutral : Number(raw);
      if (value !== neutral) on = true;
      if (readout) readout.textContent = value !== neutral ? `${value}${unit}` : "off";
    });
    if (smoothDriveState) smoothDriveState.hidden = !on;
    // Only while Smooth Drive is on: with it off, the ESC's own ramp is the
    // only one the droid has, and the two add up only when both ramp.
    if (smoothDriveEscHint) smoothDriveEscHint.hidden = !(on && escRampsToo);
  };

  const setSmoothDrive = (pick) => {
    SMOOTH_DRIVE.forEach((setting) => {
      if (setting.input) setting.input.value = String(pick(setting));
    });
    renderSmoothDrive();
    saveConfig();
  };

  const loadConfig = async ({ handle = null } = {}) => {
    if (!window.PAApi) throw new Error("API helper unavailable");
    window.PAUtils.showFeedback(configFeedback, "Loading settings...");
    try {
      const api = handle || window.PAApi;
      const result = await api.get("/api/config");
      renderConfig(result.data);
    } catch (error) {
      window.PAUtils.showFeedback(configFeedback, `Failed to load settings: ${window.PAApi.messageFor(error)}`, "error");
      throw error;
    }
  };

  const saveConfig = async () => {
    if (!window.PAApi) return;
    if (saveInFlight) {
      saveQueued = true;
      return;
    }

    saveInFlight = true;
    window.PAUtils.showFeedback(configFeedback, "Saving...");
    try {
      const result = await window.PAApi.postForm("/api/config", {
        speedLimitMax: speedLimitMax?.value ?? "600",
        speedPresetSlow: speedPresetSlow?.value ?? "200",
        speedPresetNormal: speedPresetNormal?.value ?? "350",
        speedPresetTurbo: speedPresetTurbo?.value ?? "600",
        webDriveTimeoutMs: webDriveTimeout?.value ?? "500",
        ...Object.fromEntries(SMOOTH_DRIVE.map(({ field, input, neutral }) => [field, input?.value ?? String(neutral)])),
      }, { timeoutMs: 3000 });

      // A newer save is queued: this reply holds the values before it, and
      // rendering them would put the older values back in the form that the
      // queued save then sends (Use starting values, then Off at once, would
      // lose the Off). The queued save's own reply renders.
      if (!saveQueued) {
        renderConfig(result.data);
        window.PAUtils.showFeedback(configFeedback, `Saved at ${new Date().toLocaleTimeString()}`, "success");
      }
    } catch (error) {
      window.PAUtils.showFeedback(configFeedback, `Failed to save: ${window.PAApi.messageFor(error)}`, "error");
    } finally {
      saveInFlight = false;
      if (saveQueued) {
        saveQueued = false;
        saveConfig();
      }
    }
  };

  enableWebControlButton?.addEventListener("click", () => postCommand("/api/web-control/enable", "Web control enable"));
  disableWebControlButton?.addEventListener("click", () => postCommand("/api/web-control/disable", "Web control disable"));
  presetButtons.forEach((button) => {
    button.addEventListener("click", () => {
      const preset = button.dataset.speedPreset;
      if (!preset) return;
      postSpeedPreset(preset);
    });
  });

  const debouncedSave = window.PAUtils.debounce(saveConfig, 300);
  speedLimitMax?.addEventListener("input", () => {
    currentSpeedLimitMax = parsePresetNumber(speedLimitMax?.value);
    if (speedLimitMaxReadout) speedLimitMaxReadout.textContent = speedLimitMax.value;
    updatePresetHighlight();
    debouncedSave();
  });
  const presetInputHandler = () => {
    updatePresetDistinctHint();
    updatePresetHighlight();
    if (speedPresetSlowReadout) speedPresetSlowReadout.textContent = speedPresetSlow?.value ?? "—";
    if (speedPresetNormalReadout) speedPresetNormalReadout.textContent = speedPresetNormal?.value ?? "—";
    if (speedPresetTurboReadout) speedPresetTurboReadout.textContent = speedPresetTurbo?.value ?? "—";
    if (presetValueSlow) presetValueSlow.textContent = speedPresetSlow?.value ?? "";
    if (presetValueNormal) presetValueNormal.textContent = speedPresetNormal?.value ?? "";
    if (presetValueTurbo) presetValueTurbo.textContent = speedPresetTurbo?.value ?? "";
    debouncedSave();
  };
  speedPresetSlow?.addEventListener("input", presetInputHandler);
  speedPresetNormal?.addEventListener("input", presetInputHandler);
  speedPresetTurbo?.addEventListener("input", presetInputHandler);
  webDriveTimeout?.addEventListener("input", debouncedSave);
  SMOOTH_DRIVE.forEach(({ input }) => input?.addEventListener("input", () => {
    renderSmoothDrive();
    debouncedSave();
  }));
  smoothDriveStarting?.addEventListener("click", () => setSmoothDrive(({ starting }) => starting));
  smoothDriveOff?.addEventListener("click", () => setSmoothDrive(({ neutral }) => neutral));
  // The feet's live state rides the Live Reading, which owns the stream or the
  // one fallback poll for the whole shell (data/live_reading.js). The hold
  // loop above is a command loop, not a read, and is deliberately not its.
  window.PALiveReading.subscribe(renderReading);

  // -------------------------------------------------------------------------
  // Boot — load config then start status subscription
  // -------------------------------------------------------------------------

  // Page Recovery: register startup API load as a section so the bootstrap
  // can show recovery state if the config fetch fails.
  // See docs/page-load-recovery-architecture.md and ADR 0019.
  const SECTIONS = [
    ["drive-configuration", loadConfig, "drive configuration"],
  ];

  const startPageLoad = () => {
    if (!window.PABootstrap) {
      loadConfig().catch(() => {});
      return;
    }
    window.PABootstrap.setResourceLabels?.({
      "/web_api.js": "Body Controller connection",
      "/status_stream.js": "live updates",
      "/live_reading.js": "live updates",
      "/shell.js": "page layout",
      "/drive.js": "drive control",
    });
    SECTIONS.forEach(([name, load, label]) =>
      window.PABootstrap.registerSection(name, load, { label })
    );
  };

  startPageLoad();
  renderHoverboard(null);
  updateDriveSliders(0, 0);
})();
