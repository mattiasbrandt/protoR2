// =============================================================================
// update_flow.js
//
// Putting a new firmware image on a controller and waiting for it to come
// back: shared by the body's Firmware page (data/firmware.js) and the dome
// firmware's Update page (astropixels/web/update.js), so both wait the same
// way and read the same answer (ADR 0072). Each call takes the controller's
// base URL: "" for the page's own controller.
//
// Writes:
//   POST <base><path>   the image, as one multipart field
// Reads:
//   GET <base>/api/status   until the controller answers after its restart
// =============================================================================
(() => {
  // After a successful upload the controller restarts about a second later
  // and takes several seconds to boot; the first poll waits that out, then
  // polls every 2 s, 30 times, each poll giving up after 2 s.
  const RESTART_DELAY_MS = 4000;
  const POLL_MS = 2000;
  const POLL_ATTEMPTS = 30;
  const POLL_TIMEOUT_MS = 2000;

  // Posts one file. Resolves, never rejects, with what the controller said:
  // { ok, status, error, result, why }. `error` is the controller's own
  // message, or the HTTP status, or the network's; `result` and `why` are the
  // answer words (include/dome_result.h), where the controller sent them.
  const upload = async (baseUrl, path, field, file) => {
    const form = new FormData();
    form.append(field, file, file.name);
    try {
      const response = await fetch(`${baseUrl || ""}${path}`, { method: "POST", body: form });
      let answer = {};
      if ((response.headers.get("content-type") || "").includes("application/json")) {
        try {
          answer = await response.json();
        } catch {
          answer = {};
        }
      }
      return {
        ok: response.ok,
        status: response.status,
        error: answer.error || (response.ok ? null : `HTTP ${response.status}`),
        result: answer.result || null,
        why: answer.why || null,
      };
    } catch (error) {
      return { ok: false, status: 0, error: error.message || "Upload error", result: null, why: null };
    }
  };

  // Waits for the controller to answer again after a restart. hooks:
  //   waiting()        the wait has begun
  //   attempt(left)    a poll is going out, `left` more after it
  //   back()           the controller answered
  //   gaveUp()         it did not answer within the attempts
  const waitForRestart = (baseUrl, hooks) => {
    const on = hooks || {};
    let attempts = 0;

    const schedule = () => {
      if (attempts >= POLL_ATTEMPTS) {
        if (on.gaveUp) on.gaveUp();
        return;
      }
      window.setTimeout(poll, POLL_MS);
    };

    const poll = () => {
      attempts++;
      if (on.attempt) on.attempt(POLL_ATTEMPTS - attempts);
      const controller = new AbortController();
      const timeoutId = window.setTimeout(() => controller.abort(), POLL_TIMEOUT_MS);
      fetch(`${baseUrl || ""}/api/status`, { method: "GET", signal: controller.signal })
        .then((response) => {
          window.clearTimeout(timeoutId);
          if (response.ok) {
            if (on.back) on.back();
          } else {
            schedule();
          }
        })
        .catch(() => {
          window.clearTimeout(timeoutId);
          schedule();
        });
    };

    if (on.waiting) on.waiting();
    window.setTimeout(poll, RESTART_DELAY_MS);
  };

  // The sentence a builder reads for an answer: the dome's wording
  // (astropixels/web/shared/dome_words.js) where the page has it and the
  // answer carries a word, the controller's own message otherwise.
  const describe = (answer) => {
    if (answer && answer.result && window.PADomeWords) {
      return window.PADomeWords.sentence(answer.result, answer.why);
    }
    return (answer && answer.error) || "Upload failed.";
  };

  window.PAUpdateFlow = { upload, waitForRestart, describe };
})();
