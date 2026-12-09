// =============================================================================
// dome.js
//
// Dome page controller.
// - What the droid sent to Dome Rotation, after the speed limit (read-only)
// - Where the dome believes it points, Front is here and Go home (#445)
// - The calibration helper for a Dome ESC: full / neutral / full holds (#504)
// - Dome motor configuration load/save, and the full turn the bearing is
//   integrated against
// - Shared API helper error handling
// =============================================================================
(() => {
  const domeFeedback = document.getElementById("dome-feedback");
  const domeDisabledCard = document.getElementById("dome-disabled-card");
  const domeHardwareState = document.getElementById("dome-hardware-state");
  const domeSpeedDisplay = document.getElementById("dome-speed-display");
  const domePulseDisplay = document.getElementById("dome-pulse-display");
  const domeRotationState = document.getElementById("dome-rotation-state");
  const domeLiveFill = document.getElementById("dome-live-fill");
  const domeTrackNegative = document.getElementById("dome-track-negative");
  const domeTrackPositive = document.getElementById("dome-track-positive");

  const domeNeutral = document.getElementById("dome-neutral");
  const domeMinPulse = document.getElementById("dome-min-pulse");
  const domeMaxPulse = document.getElementById("dome-max-pulse");
  const domeSmallestTurn = document.getElementById("dome-smallest-turn");
  const domeSpeedLimit = document.getElementById("dome-speed-limit");
  const domeSpeedLimitHint = document.getElementById("dome-speed-limit-hint");
  const domeReversePause = document.getElementById("dome-reverse-pause");
  const reloadEscButton = document.getElementById("reload-esc-button");
  const escFeedback = document.getElementById("esc-feedback");

  const domeRndEnable = document.getElementById("dome-rnd-enable");
  const domeRndSpeed = document.getElementById("dome-rnd-speed");
  const domeRndSpeedHint = document.getElementById("dome-rnd-speed-hint");
  const domeRndPauseMin = document.getElementById("dome-rnd-pause-min");
  const domeRndPauseMax = document.getElementById("dome-rnd-pause-max");
  const domeRndMoveMs = document.getElementById("dome-rnd-move-ms");
  const reloadRndButton = document.getElementById("reload-rnd-button");
  const rndFeedback = document.getElementById("rnd-feedback");

  const domeBearingValue = document.getElementById("dome-bearing-value");
  const domeBearingWord = document.getElementById("dome-bearing-word");
  const domeFrontButton = document.getElementById("dome-front-button");
  const domeHomeButton = document.getElementById("dome-home-button");

  const domeCalibrate = document.getElementById("dome-calibrate");
  const domeCalibrateGate = document.getElementById("dome-calibrate-gate");
  const domeCalibrateButtons = Array.from(
    document.getElementById("dome-calibrate-holds")?.querySelectorAll("button[data-speed]") || [],
  );

  const domeEscHeading = document.getElementById("dome-esc-heading");
  const domeSettings = document.querySelector(".dome-settings");
  const domeEscOnly = Array.from(domeSettings?.querySelectorAll("[data-dome-esc]") || []);
  const domeNoPulseHints = Array.from(domeSettings?.querySelectorAll("[data-no-pulse]") || []);
  const domeIsdtOnly = Array.from(document.querySelectorAll("[data-isdt]"));
  const domeNotIsdtHints = Array.from(domeSettings?.querySelectorAll("[data-not-isdt]") || []);
  const domeTurnState = document.getElementById("dome-turn-state");
  const domeTurnMs = document.getElementById("dome-turn-ms");
  const domeTurnPct = document.getElementById("dome-turn-pct");
  const domeTurnDir = document.getElementById("dome-turn-dir");
  const domeTurnDirButtons = Array.from(domeTurnDir?.querySelectorAll("button[data-value]") || []);
  const turnFeedback = document.getElementById("turn-feedback");

  let domeHardwareEnabled = true;
  // Only WHETHER the droid has sent a reading yet, not what it said about web
  // control: this surface has no control web control gates, so the value
  // itself is the plate's to report (#348).
  let statusHeard = false;
  // What the feedback line last said about the dome itself (updateDomeControlsEnabled()).
  let feedbackState = null;
  // The halts as the droid last reported them; the calibration helper waits
  // out either.
  let estopLatched = false;
  let asleep = false;
  // The Speed limit the droid holds: the loaded value, then each save it took.
  // Never the box, which can hold a number the droid refused or has not been
  // sent yet; a hold under a lower limit would teach the ESC narrow ends.
  let savedSpeedLimitPct = null;

  // ---------------------------------------------------------------------------
  // Which kind of Dome Rotation product this boot runs (#580). A Dome ESC
  // takes the R/C pulse, and its pulse calibration and the ISD Go app are its
  // own; the SyRen 10 sharing the Sabertooth's wire takes no pulse, so those
  // rows are hidden, the section is named for it, and the hints that name an
  // ESC or a pulse say their data-no-pulse words. A SyRen 10 on the dome pin
  // takes the pulse and is a Dome ESC here (#607). Read off the protocol the
  // boot bound (components.domeRotation.activeProtocol), else the bound
  // product's lineup row (activeMember through data/component_picker.js) for
  // a firmware older than that field; never its id, and never off the reported
  // pulse: that is 0 whenever the Dome Rotation task is not running, which an
  // ESC70 with Dome Rotation switched off would read as no pulse. An image
  // with no member (one that builds the ESC70 alone) runs the ISDT ESC70, and
  // a lineup not read yet leaves the page as a Dome ESC's.
  // ---------------------------------------------------------------------------
  const PULSE_PROTOCOL = "rc_pwm";
  const ESC_HEADING = domeEscHeading?.textContent || "";
  let boundMember = null;
  let boundProtocol = null;

  const boundNoPulsePart = () => {
    if (!boundMember) return null;
    const part = window.ComponentPicker?.partOf?.(boundMember) || null;
    const protocol = boundProtocol || part?.protocol;
    return part && protocol !== PULSE_PROTOCOL ? part : null;
  };
  const takesPulse = () => boundNoPulsePart() === null;

  // The ISD Go app, the ESC's fault LED and the beep calibration are the ISDT
  // ESC70's own (#607): a SyRen 10 on the dome pin takes the same pulse, and
  // the pulse rows, but none of them. Keyed off the bound product, never the
  // protocol, which the two share. An image with no member runs the ESC70.
  const ISDT_MEMBER = "isdt_esc70";
  const boundIsIsdt = () => !boundMember || boundMember === ISDT_MEMBER;

  // The hints' own words, read once, for a product that takes a pulse.
  const hintWords = new Map(domeNoPulseHints.map((hint) => [hint, hint.textContent]));

  const paintDomeProduct = () => {
    const noPulse = boundNoPulsePart();
    domeEscOnly.forEach((element) => {
      element.hidden = noPulse !== null;
    });
    setText(domeEscHeading, noPulse ? noPulse.name : ESC_HEADING);
    const isdt = boundIsIsdt();
    domeIsdtOnly.forEach((element) => {
      if (element !== domeCalibrate) element.hidden = noPulse !== null || !isdt;
    });
    paintCalibrate();
    paintSlowHints();
  };

  const FEEDBACK_BASE_CLASS = "feedback";

  const showFeedback = (el, text, level = "") => {
    if (!el) return;
    el.textContent = text;
    el.className = level ? `${FEEDBACK_BASE_CLASS} ${level}` : FEEDBACK_BASE_CLASS;
  };

  // The three readouts this surface used to paint as colored pills are now
  // words, and the setPillState that painted them is gone with them. None of
  // the three was a health signal, which is the only thing that may take a
  // signal color (GLOSSARY.md "Status Color"):
  //
  //   the dome motor switched on or off in Configuration is an AVAILABILITY FAMILY,
  //   "change it here", and those are told apart by treatment and never by hue
  //   - it read green when on and amber when off, and amber promises the
  //     builder something is wrong rather than that they made a choice;
  //
  //   which way the dome is being turned is a VALUE - it read green forward
  //     and amber reverse, so turning left looked like a symptom;
  //
  //   whether this browser may command the droid is a CHOSEN POSTURE and
  //     takes no color at all. It is also the Status Plate's CONTROL chip, so
  //     what is left here is the half the plate cannot carry: that the consent
  //     is the feet's and the dome turns either way.
  const setText = (el, text) => {
    if (el) el.textContent = text;
  };


  // What the droid last reported it sent (GET /api/status domeRotationSentPct
  // and domeRotationPulseUs), or null before it has said, or when its firmware
  // does not report it. Kept so a Positive turns press redraws the word at once.
  let lastSent = null;

  // The one rule every surface prints the sent figure by: one decimal, as the
  // droid sends it in domeRotationSentPct and writes it in its own Dome
  // Rotation detail (src/web/status_json.cpp). Every turn goes out at least
  // one us past neutral, or one past Smallest turn, which is at least 0.1 %,
  // so a turning dome never reads 0.0 %. The exception is a Speed limit no
  // wider than Smallest turn, which the Speed limit hint names.
  const sentPercentText = (pct) => `${pct.toFixed(1)}%`;

  // The gauge's ends say which way each side turns once Positive turns is
  // set (the shared rule, data/health_signals.js domeRotationWord); until then
  // they say only how far.
  const paintTrackEnds = () => {
    const words = window.PAHealthSignals;
    const known = turnDir === "cw" || turnDir === "ccw";
    setText(domeTrackNegative, known ? words.domeRotationWord(-1, turnDir) : "-100%");
    setText(domeTrackPositive, known ? words.domeRotationWord(1, turnDir) : "100%");
  };

  // ---------------------------------------------------------------------------
  // The calibration helper (#504). The ISDT procedure is "hold until you hear N
  // beeps" at full one way, neutral and full the other way, and the ESC learns
  // its ends from whatever it hears, so each full press is one ordinary timed
  // turn at full throw through POST /api/dome: the same route and the same
  // speed limit as every other turn, which is why it waits for 100 %. It needs
  // no web control, as Go home does not; the estop and Sleep Mode stop it as
  // they stop any turn.
  //
  // A hold is the droid's to end: it stops after CALIBRATE_HOLD_MS, the
  // droid's 30 s cap on a timed turn (DOME_TIMED_TURN_MAX_MS,
  // include/robot_state.h), and nothing here repeats it, so it can never
  // outlive this page by more than that. Neutral is a timed hold too: an
  // untimed stop would end the timed turn that keeps random idle turns off,
  // and one going out while the maker waits for the neutral beep teaches the
  // ESC out of order. A full press replaces it.
  // ---------------------------------------------------------------------------
  const CALIBRATE_HOLD_MS = 30000;
  const CALIBRATE_HOLD_WORDS = { "1": "Full one way", "-1": "Full the other way" };

  // A Dome ESC is the Dome Rotation product that reports a pulse
  // (kDomeRotationBackend.reportsPulse, include/dome_rotation_backend.h); the
  // droid reports one from its first neutral at start-up. The pulse report
  // and the timed hold ship in the same release (#504), so released firmware
  // that cannot take a hold reports no pulse and gets no helper.
  const isDomeEsc = () => lastSent !== null && lastSent.pulseUs > 0;

  // Which hold the droid is sending: full throw is the whole output, so at
  // a 100 % limit it reads +/-100.0 exactly.
  const sentHold = () => {
    if (lastSent === null) return null;
    if (lastSent.pct === 0) return "0";
    if (lastSent.pct >= 100) return "1";
    if (lastSent.pct <= -100) return "-1";
    return null;
  };

  const paintCalibrate = () => {
    if (!domeCalibrate) return;
    // The helper is the ISDT procedure: a Dome ESC that is not the ESC70
    // gets none of it (#607).
    const esc = isDomeEsc() && boundIsIsdt();
    domeCalibrate.hidden = !esc;
    // The limit is unknown until a config load succeeds; until then the
    // helper waits rather than asking for a change that may already be made.
    const blocker = !domeHardwareEnabled ? "Dome Rotation off."
      : estopLatched ? "Estop latched. Nothing moves until it is cleared."
      : asleep ? "Asleep. Nothing moves until it wakes."
      : savedSpeedLimitPct === null ? "Waiting for the droid."
      : savedSpeedLimitPct !== 100 ? "Set Speed limit to 100 % to calibrate"
      : "";
    const open = domeHardwareEnabled && esc && blocker === "";
    // Neutral stays pressable while the droid is still sending a turn, so a
    // hold started before Speed limit moved off 100 can be ended at once.
    const turning = lastSent !== null && lastSent.pct !== 0;
    const neutralOpen = open || (domeHardwareEnabled && esc && !asleep && turning);
    const lit = sentHold();
    domeCalibrateButtons.forEach((button) => {
      const isNeutral = button.dataset.speed === "0";
      window.PAApi.gateControls([button], isNeutral ? neutralOpen : open);
      const on = button.dataset.speed === lit;
      button.classList.toggle("active", on);
      button.setAttribute("aria-pressed", on ? "true" : "false");
    });
    setText(domeCalibrateGate, blocker || "A hold stops after 30 s.");
  };

  // The Speed limit as the droid holds it now. GET /api/status does not
  // carry it, and another browser, a restore or a script can change it after
  // this page loaded, so a full press asks once, just before it sends. The
  // window left is the time between this answer and the hold reaching the
  // droid: one round trip, never a timer. False means send nothing.
  const speedLimitIsFull = async () => {
    try {
      const result = await window.PAApi.get("/api/config", { timeoutMs: 3000 });
      const limit = result.data?.domeRotation?.speedLimitPct;
      if (limit !== undefined) {
        savedSpeedLimitPct = Number(limit);
        // The box shows the droid's answer unless the builder is typing in it.
        if (domeSpeedLimit && document.activeElement !== domeSpeedLimit) domeSpeedLimit.value = limit;
      }
    } catch (error) {
      showFeedback(domeFeedback, window.PAApi.messageFor(error), "warning");
      return false;
    }
    paintCalibrate();
    return savedSpeedLimitPct === 100;
  };

  const pressCalibrate = async (speed) => {
    if (!window.PAApi) return;
    if (speed !== "0" && !(await speedLimitIsFull())) return;
    const form = { speed: speed === "0" ? "0" : `${speed}.0`, durationMs: String(CALIBRATE_HOLD_MS) };
    try {
      await window.PAApi.postForm("/api/dome", form, { timeoutMs: 3000 });
      // What this page did, not what the dome is doing: the lit hold is the
      // droid's report, and it goes back to Neutral when a hold runs out.
      showFeedback(
        domeFeedback,
        speed === "0" ? "Neutral sent." : `${CALIBRATE_HOLD_WORDS[speed]} sent.`,
        "success",
      );
    } catch (error) {
      showFeedback(domeFeedback, window.PAApi.messageFor(error), "warning");
    }
  };

  domeCalibrateButtons.forEach((button) => {
    button.addEventListener("click", () => pressCalibrate(button.dataset.speed));
  });

  const renderSent = (sent) => {
    lastSent = sent;
    paintTrackEnds();
    if (sent === null) {
      setText(domeSpeedDisplay, "");
      setText(domePulseDisplay, "");
      setText(domeRotationState, window.PALiveReading.UNKNOWN);
      if (domeLiveFill) domeLiveFill.style.opacity = "0";
      paintCalibrate();
      return;
    }
    const percent = Math.max(-100, Math.min(100, sent.pct));
    const widthPct = Math.abs(percent) / 2;

    setText(domeSpeedDisplay, sentPercentText(percent));
    setText(domePulseDisplay, sent.pulseUs > 0 ? `${sent.pulseUs} \u00b5s` : "");

    // Which side of centre the bar fills is what says the direction; the bar's
    // own color is one color, declared in the stylesheet, the same one Foot
    // Drive's live output bars take. It used to be mixed towards green going
    // forward and towards amber going back, which made one of the two
    // directions look like a fault.
    if (domeLiveFill) {
      domeLiveFill.style.width = `${widthPct}%`;
      if (percent === 0) {
        domeLiveFill.style.opacity = "0";
        domeLiveFill.style.left = "50%";
      } else if (percent >= 0) {
        domeLiveFill.style.opacity = "1";
        domeLiveFill.style.left = "50%";
      } else {
        domeLiveFill.style.opacity = "1";
        domeLiveFill.style.left = `calc(50% - ${widthPct}%)`;
      }
    }

    // The word, and only the word. The signed percentage sits beside it in
    // #dome-speed-display, and printing the number in both put the same fact on
    // the plate twice. Stopped is a share of exactly 0, the rule the
    // Dashboard's Dome Rotation row reads too (#504).
    setText(domeRotationState, window.PAHealthSignals.domeRotationWord(percent, turnDir));
    paintCalibrate();
  };

  // ---------------------------------------------------------------------------
  // The too-slow hint (#504). An ESC ignores pulses near neutral, and how near
  // is not published, so a Speed limit or a random Speed can send a pulse that
  // moves nothing. While Smallest turn is 0 the two hints say the pulse each
  // sends, and point at Smallest turn; no floor is guessed and nothing is
  // colored. Once Smallest turn is set every turn starts outside it, and the
  // hints go back to their words - unless Speed limit sits inside Smallest
  // turn on a side, when every turn there is one pulse inside the dead band,
  // and the Speed limit hint says that instead.
  //
  // The maths is domeSpeedToPulseUs() (include/dome_math.h), in the float
  // steps the droid takes and truncated as it truncates, from the numbers in
  // the boxes. The side closer to neutral is the one shown: it is the one that
  // stalls first when neutral is trimmed off the middle.
  // ---------------------------------------------------------------------------
  const SPEED_LIMIT_WORDS = domeSpeedLimitHint?.textContent || "";
  const RND_SPEED_WORDS = domeRndSpeedHint?.textContent || "";

  const sentPulseUs = (speed, neutralUs, minUs, maxUs, limitPct, smallestUs) => {
    const f = Math.fround;
    if (!(minUs <= neutralUs && neutralUs <= maxUs)) return neutralUs;
    const s = Math.max(-1, Math.min(1, speed));
    const scale = f(limitPct / 100);
    const range = f((s > 0 ? maxUs - neutralUs : neutralUs - minUs) * scale);
    if (s === 0) return neutralUs;
    let pulse;
    if (smallestUs === 0) {
      pulse = Math.trunc(f(neutralUs + f(s * range)));
    } else {
      // One us past the edge where there is room, the distance truncated
      // alike on both sides.
      const edge = Math.min(f(smallestUs), range);
      const start = f(range - edge) >= 1 ? f(edge + 1) : edge;
      const dist = Math.trunc(f(start + f(Math.abs(s) * f(range - start))));
      pulse = s > 0 ? neutralUs + dist : neutralUs - dist;
    }
    return Math.max(minUs, Math.min(maxUs, pulse));
  };

  // The five boxes as numbers, or null when one holds no number.
  const pulseBoxes = () => {
    const boxes = [domeNeutral, domeMinPulse, domeMaxPulse, domeSpeedLimit, domeSmallestTurn].map(typed);
    if (boxes.some((text) => text === "" || !Number.isFinite(Number(text)))) return null;
    return boxes.map(Number);
  };

  // Speed limit leaves a side no wider than Smallest turn: every turn on it
  // is the same pulse, inside the dead band (domeSpeedToPulseUs()).
  const limitInsideSmallestTurn = () => {
    const n = pulseBoxes();
    if (n === null) return false;
    const [neutralUs, minUs, maxUs, limitPct, smallestUs] = n;
    if (smallestUs <= 0 || !(minUs <= neutralUs && neutralUs <= maxUs)) return false;
    const scale = Math.fround(limitPct / 100);
    return [maxUs - neutralUs, neutralUs - minUs]
      .some((side) => Math.fround(side * scale) - smallestUs < 1);
  };

  // The pulse a speed sends on the side closer to neutral, or null when a box
  // holds no number.
  const nearerPulseUs = (speed) => {
    const n = pulseBoxes();
    if (n === null) return null;
    const [neutralUs, minUs, maxUs, limitPct, smallestUs] = n;
    const forward = sentPulseUs(speed, neutralUs, minUs, maxUs, limitPct, smallestUs);
    const reverse = sentPulseUs(-speed, neutralUs, minUs, maxUs, limitPct, smallestUs);
    return Math.abs(reverse - neutralUs) < Math.abs(forward - neutralUs) ? reverse : forward;
  };

  const paintSlowHints = () => {
    // No pulse, no pulse figures: the words for the product, and nothing
    // pointing at a Smallest turn that is not on the page.
    if (!takesPulse()) {
      domeNoPulseHints.forEach((hint) => setText(hint, hint.dataset.noPulse));
      return;
    }
    domeNoPulseHints.forEach((hint) => setText(hint, hintWords.get(hint)));
    if (!boundIsIsdt()) domeNotIsdtHints.forEach((hint) => setText(hint, hint.dataset.notIsdt));
    const off = typed(domeSmallestTurn) !== "" && Number(typed(domeSmallestTurn)) === 0;
    const full = off ? nearerPulseUs(1) : null;
    setText(domeSpeedLimitHint, full !== null
      ? `Full stick sends ${full} \u00b5s. Dome still? Set Smallest turn.`
      : limitInsideSmallestTurn() ? "Speed limit sits inside Smallest turn."
      : SPEED_LIMIT_WORDS);
    const rndPct = Number(typed(domeRndSpeed));
    // The droid's float: (float)pct / 100.0f (src/tasks/dome_rotation_task.cpp).
    const rnd = off && typed(domeRndSpeed) !== "" && Number.isFinite(rndPct)
      ? nearerPulseUs(Math.fround(rndPct / 100)) : null;
    setText(domeRndSpeedHint, rnd === null ? RND_SPEED_WORDS
      : `A random turn sends ${rnd} \u00b5s. Dome still? Set Smallest turn.`);
  };

  const updateDomeControlsEnabled = () => {
    const configEnabled = domeHardwareEnabled;
    window.PAApi.gateControls(
      [domeNeutral, domeMinPulse, domeMaxPulse, domeSmallestTurn, domeSpeedLimit, domeReversePause, reloadEscButton,
       domeRndEnable, domeRndSpeed, domeRndPauseMin, domeRndPauseMax, domeRndMoveMs, reloadRndButton,
       domeFrontButton, domeHomeButton, domeTurnMs, domeTurnPct, ...domeTurnDirButtons],
      configEnabled,
    );

    domeDisabledCard?.classList.toggle("hidden", domeHardwareEnabled);
    paintCalibrate();

    setText(
      domeHardwareState,
      domeHardwareEnabled ? "on in Configuration" : "switched off in Configuration",
    );

    // Written when the state it reports changes, not on every reading: the
    // line also carries the answer to Front is here and Go home, and a reading
    // a second later would otherwise wipe the droid's clause before it is read.
    const state = !domeHardwareEnabled ? "off" : !statusHeard ? "waiting" : "ready";
    if (state === feedbackState) return;
    feedbackState = state;
    if (state === "off") {
      showFeedback(domeFeedback, "Dome Rotation is switched off. Switch it on in Configuration.", "warning");
    } else if (state === "waiting") {
      showFeedback(domeFeedback, "Waiting for the droid.");
    } else {
      // All this knows is that readings arrive: nothing comes back from the
      // dome itself.
      showFeedback(domeFeedback, "The droid is answering.");
    }
  };

  const setDomeHardwareEnabled = (enabled) => {
    domeHardwareEnabled = enabled;
    updateDomeControlsEnabled();
  };

  const resolveDomeEnabledFromStatus = (payload) => {
    if (typeof payload?.domeEnabled === "boolean") {
      return payload.domeEnabled;
    }
    if (typeof payload?.components?.domeRotation?.enabled === "boolean") {
      return payload.components.domeRotation.enabled;
    }
    return null;
  };

  // The sent figure from one status frame, or null when it carries none.
  const resolveSent = (payload) => {
    const pct = window.PAHealthSignals.domeRotationSentPct(payload);
    if (pct === null) return null;
    const pulseUs = Number(payload.domeRotationPulseUs);
    return { pct, pulseUs: Number.isFinite(pulseUs) ? pulseUs : 0 };
  };

  const renderReading = (reading) => {
    const payload = reading.status;
    statusHeard = payload !== null;

    const statusDomeEnabled = resolveDomeEnabledFromStatus(payload);
    if (typeof statusDomeEnabled === "boolean") {
      domeHardwareEnabled = statusDomeEnabled;
    }
    estopLatched = payload?.estop === true;
    asleep = payload?.sleepMode === true;

    renderSent(resolveSent(payload));
    updateDomeControlsEnabled();
  };

  // ---------------------------------------------------------------------------
  // Where the dome points (#445). The number comes from the one accessor every
  // dome drawing reads (data/dome_bearing.js), with "believed" beside it in its
  // own row; unknown is a word in the number's place, never a number.
  // ---------------------------------------------------------------------------
  const renderBearing = (bearing) => {
    if (!domeBearingValue) return;
    if (bearing?.believed) {
      domeBearingValue.textContent = `${bearing.deg.toFixed(1)}°`;
      domeBearingValue.classList.remove("is-unknown");
      if (domeBearingWord) domeBearingWord.hidden = false;
    } else {
      domeBearingValue.textContent = "Unknown";
      domeBearingValue.classList.add("is-unknown");
      if (domeBearingWord) domeBearingWord.hidden = true;
    }
  };

  // A press goes to the droid, which decides; a refusal comes back as its one
  // clause (include/dome_bearing_act.h) and is shown as it is.
  const pressBearingAct = async (route, done) => {
    if (!window.PAApi) return;
    try {
      await window.PAApi.postForm(route, {}, { timeoutMs: 3000 });
      showFeedback(domeFeedback, done, "success");
    } catch (error) {
      showFeedback(domeFeedback, window.PAApi.messageFor(error), "warning");
    }
  };

  domeFrontButton?.addEventListener("click", () => pressBearingAct("/api/dome/front", "Front set."));
  domeHomeButton?.addEventListener("click", () => pressBearingAct("/api/dome/home", "Turning home."));

  // ---------------------------------------------------------------------------
  // The full turn: three numbers the droid cannot measure. 0 and `unset` are
  // "never recorded", so a box holding 0 is shown empty and the subtitle says
  // so until all three are set.
  // ---------------------------------------------------------------------------
  let turnDir = "unset";

  const paintTurnDir = () => {
    domeTurnDirButtons.forEach((button) => {
      const on = button.dataset.value === turnDir;
      button.classList.toggle("active", on);
      button.setAttribute("aria-pressed", on ? "true" : "false");
      button.setAttribute("aria-checked", on ? "true" : "false");
    });
  };

  const paintTurnState = () => {
    const set = Number(domeTurnMs?.value) > 0 && Number(domeTurnPct?.value) > 0 && turnDir !== "unset";
    setText(domeTurnState, set ? "set" : "not set");
  };

  const renderTurnSnapshot = (domeRotation) => {
    const shown = (value) => (Number(value) > 0 ? String(value) : "");
    if (domeTurnMs && domeRotation.fullTurnMs !== undefined) domeTurnMs.value = shown(domeRotation.fullTurnMs);
    if (domeTurnPct && domeRotation.fullTurnPct !== undefined) domeTurnPct.value = shown(domeRotation.fullTurnPct);
    if (domeRotation.positiveTurn !== undefined) turnDir = String(domeRotation.positiveTurn);
    paintTurnDir();
    paintTurnState();
    renderSent(lastSent);
  };

  // What the builder typed; an empty box is left out rather than sent as 0.
  const turnPayload = (extra = {}) => {
    const payload = { ...extra };
    if (typed(domeTurnMs) !== "") payload.domeRotationFullTurnMs = typed(domeTurnMs);
    if (typed(domeTurnPct) !== "") payload.domeRotationFullTurnPct = typed(domeTurnPct);
    return payload;
  };

  // True when the droid took the save; false when nothing was sent or the
  // droid refused it.
  const saveTurn = async (extra = {}) => {
    if (!window.PAApi || !domeHardwareEnabled) return false;
    const payload = turnPayload(extra);
    if (Object.keys(payload).length === 0) return false;
    showFeedback(turnFeedback, "Saving...");
    try {
      await window.PAApi.postForm("/api/config", payload, { timeoutMs: 3000 });
      paintTurnState();
      showFeedback(turnFeedback, `Saved at ${new Date().toLocaleTimeString()}`, "success");
      return true;
    } catch (error) {
      showFeedback(turnFeedback, `Failed to save the full turn: ${window.PAApi.messageFor(error, payload)}`, "error");
      return false;
    }
  };

  // The press shows at once; a save the droid did not take puts the stored
  // direction back, so the word and the gauge ends never name a direction
  // the droid does not hold.
  const showTurnDir = (value) => {
    turnDir = value;
    paintTurnDir();
    paintTurnState();
    renderSent(lastSent);
  };

  domeTurnDirButtons.forEach((button) => {
    button.addEventListener("click", async () => {
      if (button.dataset.value === turnDir) return;
      const stored = turnDir;
      const pressed = button.dataset.value;
      showTurnDir(pressed);
      const saved = await saveTurn({ domeRotationPositiveTurn: pressed });
      // A later press while this save was out owns the buttons now.
      if (!saved && turnDir === pressed) showTurnDir(stored);
    });
  });

  const renderEscConfigSnapshot = (data) => {
    const domeRotation = data?.domeRotation || {};
    const components = data?.components || {};

    if (domeNeutral && domeRotation.neutralUs !== undefined) domeNeutral.value = domeRotation.neutralUs;
    if (domeMinPulse && domeRotation.minPulseUs !== undefined) domeMinPulse.value = domeRotation.minPulseUs;
    if (domeMaxPulse && domeRotation.maxPulseUs !== undefined) domeMaxPulse.value = domeRotation.maxPulseUs;
    if (domeSmallestTurn && domeRotation.smallestTurnUs !== undefined) domeSmallestTurn.value = domeRotation.smallestTurnUs;
    if (domeSpeedLimit && domeRotation.speedLimitPct !== undefined) domeSpeedLimit.value = domeRotation.speedLimitPct;
    if (domeReversePause && domeRotation.reversePauseMs !== undefined) domeReversePause.value = domeRotation.reversePauseMs;
    if (domeRotation.speedLimitPct !== undefined) savedSpeedLimitPct = Number(domeRotation.speedLimitPct);

    if (domeRndEnable && domeRotation.rndEnable !== undefined) domeRndEnable.checked = domeRotation.rndEnable;
    if (domeRndSpeed && domeRotation.rndSpeedPct !== undefined) domeRndSpeed.value = domeRotation.rndSpeedPct;
    if (domeRndPauseMin && domeRotation.rndPauseMin !== undefined) domeRndPauseMin.value = domeRotation.rndPauseMin;
    if (domeRndPauseMax && domeRotation.rndPauseMax !== undefined) domeRndPauseMax.value = domeRotation.rndPauseMax;
    if (domeRndMoveMs && domeRotation.rndMoveMs !== undefined) domeRndMoveMs.value = domeRotation.rndMoveMs;
    boundMember = components.domeRotation?.activeMember || null;
    boundProtocol = components.domeRotation?.activeProtocol || null;
    paintDomeProduct();
    renderTurnSnapshot(domeRotation);

    setDomeHardwareEnabled(Boolean(components.domeRotation?.enabled));
  };


  const loadEscConfig = async ({ handle = null } = {}) => {
    if (!window.PAApi) throw new Error("API helper unavailable");
    showFeedback(escFeedback, "Loading motor settings...");

    try {
      const api = handle || window.PAApi;
      const result = await api.get("/api/config");
      renderEscConfigSnapshot(result.data);
      const ts = new Date().toLocaleTimeString();
      showFeedback(escFeedback, `Motor settings loaded at ${ts}`, "success");
      showFeedback(rndFeedback, `Loaded at ${ts}`, "success");
      showFeedback(turnFeedback, `Loaded at ${ts}`, "success");
    } catch (error) {
      showFeedback(escFeedback, `Failed to load motor settings: ${window.PAApi.messageFor(error)}`, "error");
      showFeedback(turnFeedback, "Failed to load the full turn.", "error");
      throw error;
    }
  };

  // What goes out is what the builder typed: the droid holds the ranges and
  // the pulse order, and a value it will not take comes back as a refusal
  // worded by PAApi.messageFor() (ADR 0068, amended 2026-09-26).
  const typed = (input) => String(input?.value ?? "").trim();

  const escPayload = () => ({
    domeRotationNeutralUs: typed(domeNeutral),
    domeRotationMinPulseUs: typed(domeMinPulse),
    domeRotationMaxPulseUs: typed(domeMaxPulse),
    domeRotationSmallestTurnUs: typed(domeSmallestTurn),
    domeRotationSpeedLimitPct: typed(domeSpeedLimit),
    domeRotationReversePauseMs: typed(domeReversePause),
  });

  const saveEscConfig = async () => {
    if (!window.PAApi) return;
    if (!domeHardwareEnabled) {
      showFeedback(escFeedback, "Switch Dome Rotation on in Configuration to save these.", "warning");
      return;
    }

    showFeedback(escFeedback, "Saving...");

    const payload = escPayload();
    try {
      await window.PAApi.postForm(
        "/api/config",
        payload,
        { timeoutMs: 3000 },
      );

      savedSpeedLimitPct = Number(payload.domeRotationSpeedLimitPct);
      paintCalibrate();
      showFeedback(escFeedback, `Saved at ${new Date().toLocaleTimeString()}`, "success");
    } catch (error) {
      showFeedback(escFeedback, `Failed to save motor settings: ${window.PAApi.messageFor(error)}`, "error");
    }
  };

  const rndPayload = () => ({
    domeRotationRndEnable: domeRndEnable?.checked ? "true" : "false",
    domeRotationRndSpeedPct: typed(domeRndSpeed),
    domeRotationRndPauseMin: typed(domeRndPauseMin),
    domeRotationRndPauseMax: typed(domeRndPauseMax),
    domeRotationRndMoveMs: typed(domeRndMoveMs),
  });

  const saveRndDomeConfig = async () => {
    if (!window.PAApi) return;
    if (!domeHardwareEnabled) {
      showFeedback(rndFeedback, "Random movement unavailable: switch Dome Rotation on in Configuration.", "warning");
      return;
    }

    showFeedback(rndFeedback, "Saving...");

    try {
      await window.PAApi.postForm(
        "/api/config",
        rndPayload(),
        { timeoutMs: 3000 },
      );

      showFeedback(rndFeedback, `Saved at ${new Date().toLocaleTimeString()}`, "success");
    } catch (error) {
      showFeedback(rndFeedback, `Failed to save random movement settings: ${window.PAApi.messageFor(error)}`, "error");
    }
  };

  const debouncedSave = window.PAUtils.debounce(saveEscConfig, 500);
  const debouncedRndSave = window.PAUtils.debounce(saveRndDomeConfig, 500);
  const debouncedTurnSave = window.PAUtils.debounce(() => saveTurn(), 500);

  domeNeutral?.addEventListener("input", debouncedSave);
  domeMinPulse?.addEventListener("input", debouncedSave);
  domeMaxPulse?.addEventListener("input", debouncedSave);
  domeSmallestTurn?.addEventListener("input", debouncedSave);
  domeSpeedLimit?.addEventListener("input", debouncedSave);
  domeReversePause?.addEventListener("input", debouncedSave);
  // The hints follow the boxes as they are typed, before the save.
  [domeNeutral, domeMinPulse, domeMaxPulse, domeSmallestTurn, domeSpeedLimit, domeRndSpeed]
    .forEach((input) => input?.addEventListener("input", paintSlowHints));
  reloadEscButton?.addEventListener("click", loadEscConfig);

  domeRndEnable?.addEventListener("input", debouncedRndSave);
  domeRndSpeed?.addEventListener("input", debouncedRndSave);
  domeRndPauseMin?.addEventListener("input", debouncedRndSave);
  domeRndPauseMax?.addEventListener("input", debouncedRndSave);
  domeRndMoveMs?.addEventListener("input", debouncedRndSave);
  reloadRndButton?.addEventListener("click", loadEscConfig);

  domeTurnMs?.addEventListener("input", debouncedTurnSave);
  domeTurnPct?.addEventListener("input", debouncedTurnSave);

  // The dome's live state rides the Live Reading, which owns the stream or the
  // one fallback poll for the whole shell (data/live_reading.js).
  window.PALiveReading.subscribe(renderReading);
  window.PADomeBearing?.subscribe(renderBearing);
  // The lineup that says what the bound product takes can answer after the
  // config.
  window.ComponentPicker?.onChange?.(paintDomeProduct);

  // -------------------------------------------------------------------------
  // Boot — load config then start status subscription
  // -------------------------------------------------------------------------

  // Page Recovery: register startup API load as a section so the bootstrap
  // can show recovery state if the config fetch fails.
  // See docs/page-load-recovery-architecture.md and ADR 0019.
  const SECTIONS = [
    ["dome-configuration", loadEscConfig, "dome configuration"],
  ];

  const startPageLoad = () => {
    if (!window.PABootstrap) {
      loadEscConfig().catch(() => {});
      return;
    }
    window.PABootstrap.setResourceLabels?.({
      "/web_api.js": "Body Controller connection",
      "/status_stream.js": "live updates",
      "/live_reading.js": "live updates",
      "/dome_bearing.js": "where the dome points",
      "/shell.js": "page layout",
      "/component_picker.js": "the component lineup",
      "/dome.js": "dome control",
    });
    SECTIONS.forEach(([name, load, label]) =>
      window.PABootstrap.registerSection(name, load, { label })
    );
  };

  renderSent(null);
  updateDomeControlsEnabled();
  startPageLoad();
})();
