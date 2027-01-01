// =============================================================================
// update.js
//
// The dome's Update page, on the shared update flow (update_flow.js).
// Writes:
//   POST /upload/firmware     the image, field `firmware`
//   POST /api/update/revert   Go back to the previous version
// Reads:
//   GET /api/status           the running version, the update's proof, the
//                             previous version, and the wait after a restart
// =============================================================================
(() => {
  const el = (id) => document.getElementById(id);
  const file = el("fw-file");
  const button = el("fw-upload");
  const chosen = el("fw-chosen");
  const held = el("fw-held");
  const back = el("fw-back");
  const backButton = el("fw-back-button");
  const progress = el("fw-progress");
  const feedback = el("fw-feedback");
  const flow = window.PAUpdateFlow;

  const say = (text, kind) => {
    feedback.textContent = text;
    feedback.className = `feedback${kind ? ` ${kind}` : ""}`;
  };

  // A refusal in the dome's words. An answer with no word - nothing reached
  // the dome, or something before the route refused it - still gets one.
  const refusal = (answer) => {
    if (answer.status === 0) return "The dome did not answer. Check you are on its WiFi, then try again.";
    if (answer.result) return flow.describe(answer);
    const word = answer.status === 413 ? "too long" : answer.status === 503 ? "busy" : "bad value";
    return window.PADomeWords.sentence(word);
  };

  // The proof of the running image, as the page words it.
  const PROOF = { pending: "being proven", proven: "kept" };
  const HELD_POLL_MS = 5000;

  // An upload in flight, or a restart asked for: the buttons stay off.
  let working = false;
  let pending = false;
  let heldTimer = null;

  // What the dome runs, how far its proof is, and what Go back returns to.
  // Resolves with the status, or null when the dome does not answer.
  const readStatus = () =>
    fetch("/api/status", { cache: "no-store" })
      .then((r) => (r.ok ? r.json() : null))
      .catch(() => null)
      .then((s) => {
        const update = (s && s.update) || {};
        const proof = PROOF[update.state];
        el("fw-running").textContent = s
          ? `running ${s.firmwareVersion}${proof ? ` \u00b7 ${proof}` : ""}`
          : "not answering";
        const canGoBack = Boolean(update.canGoBack && update.previousVersion);
        back.hidden = !canGoBack;
        if (canGoBack) backButton.textContent = `Go back to ${update.previousVersion}`;
        // While the new image is being proven the dome takes no upload: it
        // would overwrite the kept image behind it. Look again until it is kept.
        pending = update.state === "pending";
        held.hidden = !pending;
        button.disabled = working || pending;
        window.clearTimeout(heldTimer);
        if (pending) heldTimer = window.setTimeout(readStatus, HELD_POLL_MS);
        return s;
      });

  const busy = (on) => {
    working = on;
    button.disabled = on || pending;
    backButton.disabled = on;
  };

  // Once the dome is back: which version it came back on, and its proof. The
  // page never reloads by itself.
  const sayBack = () =>
    readStatus().then((s) => {
      busy(false);
      if (!s) {
        say("The dome is back.", "done");
        return;
      }
      const proof = PROOF[(s.update || {}).state];
      say(`The dome is back, running ${s.firmwareVersion}${proof ? `, ${proof}` : ""}.`, "done");
    });

  const waitForDome = () =>
    flow.waitForRestart("", {
      waiting: () => { progress.textContent = "Waiting for the dome to restart..."; },
      attempt: (left) => { progress.textContent = `Waiting for the dome... (${left} tries left)`; },
      back: () => {
        progress.textContent = "";
        sayBack();
      },
      gaveUp: () => {
        busy(false);
        progress.textContent = "";
        say("The dome did not come back. Reload this page.", "refused");
      },
    });

  // The file is read as soon as it is chosen, and again on Upload.
  const check = async () => {
    const image = file.files && file.files[0];
    if (!image) {
      chosen.textContent = "";
      chosen.className = "chosen";
      return null;
    }
    const verdict = await flow.checkFirmware(image, "protor2astropixels");
    chosen.textContent = verdict.say;
    chosen.className = `chosen${verdict.ok ? "" : " refused"}`;
    return verdict;
  };

  readStatus();
  file.addEventListener("change", () => {
    say("");
    check();
  });

  button.addEventListener("click", async () => {
    const image = file.files && file.files[0];
    if (!image) {
      say("Pick a .bin file first.", "refused");
      return;
    }
    const verdict = await check();
    if (!verdict.ok) {
      say(`${verdict.say} Nothing was sent.`, "refused");
      return;
    }
    busy(true);
    progress.textContent = `Uploading ${image.name}...`;
    say("");
    const answer = await flow.upload("", "/upload/firmware", "firmware", image);
    if (!answer.ok) {
      busy(false);
      progress.textContent = "";
      if (answer.result === "busy") {
        // Still being proven, or already set to restart into another version.
        await readStatus();
        say(pending ? held.textContent
          : "The dome is about to restart into another version. Upload once it is back.", "refused");
        return;
      }
      say(refusal(answer), "refused");
      return;
    }
    waitForDome();
  });

  backButton.addEventListener("click", async () => {
    busy(true);
    say("");
    let answer = null;
    try {
      const response = await fetch("/api/update/revert", { method: "POST" });
      answer = await response.json();
    } catch {
      answer = null;
    }
    if (!answer) {
      busy(false);
      say("The dome did not answer. Check you are on its WiFi, then try again.", "refused");
      return;
    }
    if (answer.result !== "ok") {
      busy(false);
      say(window.PADomeWords.sentence(answer.result, answer.why), "refused");
      readStatus();
      return;
    }
    waitForDome();
  });
})();
