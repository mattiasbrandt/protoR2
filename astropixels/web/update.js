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

  fetch("/api/status", { cache: "no-store" })
    .then((r) => (r.ok ? r.json() : null))
    .then((s) => {
      el("fw-running").textContent = s ? `running ${s.firmwareVersion}` : "not answering";
    })
    .catch(() => {
      el("fw-running").textContent = "not answering";
    });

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
      say(flow.describe(answer), "refused");
      return;
    }
    flow.waitForRestart("", {
      waiting: () => { progress.textContent = "Waiting for the dome to restart..."; },
      attempt: (left) => { progress.textContent = `Waiting for the dome... (${left} tries left)`; },
      back: () => {
        progress.textContent = "The dome is back.";
        say("Updated.", "done");
        window.setTimeout(() => window.location.reload(), 1200);
      },
      gaveUp: () => {
        button.disabled = false;
        progress.textContent = "";
        say("The dome did not come back. Reload this page.", "refused");
      },
    });
  });
})();
