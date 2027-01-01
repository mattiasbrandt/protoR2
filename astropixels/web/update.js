// =============================================================================
// update.js
//
// The dome's Update page, on the shared update flow (update_flow.js).
// Writes:
//   POST /upload/firmware   the image, field `firmware`
// Reads:
//   GET /api/status         the running version, and the wait after a restart
// =============================================================================
(() => {
  const el = (id) => document.getElementById(id);
  const file = el("fw-file");
  const button = el("fw-upload");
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

  // What the dome runs once it is back: true after a new install, a repeated
  // one and one that did not take, so the page claims no more than that.
  const readVersion = () =>
    fetch("/api/status", { cache: "no-store" })
      .then((r) => (r.ok ? r.json() : null))
      .then((s) => (s ? s.firmwareVersion : null))
      .catch(() => null)
      .then((version) => {
        el("fw-running").textContent = version ? `running ${version}` : "not answering";
        return version;
      });

  const sayBack = () =>
    readVersion().then((version) => {
      button.disabled = false;
      say(version ? `The dome is back, running ${version}.` : "The dome is back.", "done");
    });

  readVersion();

  button.addEventListener("click", async () => {
    const image = file.files && file.files[0];
    if (!image) {
      say("Pick a .bin file first.", "refused");
      return;
    }
    button.disabled = true;
    progress.textContent = `Uploading ${image.name}...`;
    say("");
    const answer = await flow.upload("", "/upload/firmware", "firmware", image);
    if (!answer.ok) {
      button.disabled = false;
      progress.textContent = "";
      say(refusal(answer), "refused");
      return;
    }
    flow.waitForRestart("", {
      waiting: () => { progress.textContent = "Waiting for the dome to restart..."; },
      attempt: (left) => { progress.textContent = `Waiting for the dome... (${left} tries left)`; },
      back: () => {
        progress.textContent = "";
        sayBack();
      },
      gaveUp: () => {
        button.disabled = false;
        progress.textContent = "";
        say("The dome did not come back. Reload this page.", "refused");
      },
    });
  });
})();
