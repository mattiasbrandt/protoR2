// =============================================================================
// update_flow.js
//
// Putting a new firmware image on a controller and waiting for it to come
// back: shared by the body's Firmware page (data/firmware.js) and the dome
// firmware's Update page (astropixels/web/update.js), so both wait the same
// way and read the same answer (ADR 0072). Each call takes the controller's
// base URL: "" for the page's own controller.
//
// Before any byte is sent, checkFirmware() reads the chosen file's own
// identity, by the rule of include/image_identity.h, and says whether this
// controller takes it: the dome takes only protoR2astropixels, the body
// refuses only protoR2astropixels (uploadFirmwareAllowed(), include/api_upload.h).
//
// One upload at a time on a page: the body's Firmware page carries the
// body's firmware, its web UI files and the Dome Controller's firmware (a
// section the dome serves), and an upload pressed while another runs is
// refused. claim(who) takes the page's one upload and says whether it was
// free; release() gives it back; holder() names who holds it, "" for nobody.
// It is this page view's: a page that reloads holds none.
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

  // The image marker's place and shape (include/image_identity.h): after the
  // 24-byte image header, the first segment's 8-byte header and the 256-byte
  // app description, "PA-FW:" <name> NUL <version> NUL in 153 bytes.
  const IMAGE_MAGIC = 0xe9;
  const APP_DESC_OFFSET = 32;
  const APP_DESC_MAGIC = 0xabcd5432;
  const MARKER_OFFSET = APP_DESC_OFFSET + 256;
  const MARKER_TAG = "PA-FW:";
  const MARKER_BYTES = MARKER_TAG.length + "protor2astropixels".length + 1 + 128;
  const NAMES = ["protor2", "protor2astropixels"];

  // { firmware, version } of an image's first bytes; firmware is "unknown",
  // and version "", for anything that is not one of the two firmwares.
  const readIdentity = (bytes) => {
    const unknown = { firmware: "unknown", version: "" };
    if (bytes.length < MARKER_OFFSET + MARKER_BYTES || bytes[0] !== IMAGE_MAGIC) return unknown;
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    if (view.getUint32(APP_DESC_OFFSET, true) !== APP_DESC_MAGIC) return unknown;
    const marker = bytes.subarray(MARKER_OFFSET, MARKER_OFFSET + MARKER_BYTES);
    for (let i = 0; i < MARKER_TAG.length; i++) {
      if (marker[i] !== MARKER_TAG.charCodeAt(i)) return unknown;
    }
    const nameEnd = marker.indexOf(0, MARKER_TAG.length);
    if (nameEnd < 0) return unknown;
    const versionEnd = marker.indexOf(0, nameEnd + 1);
    if (versionEnd <= nameEnd + 1) return unknown;
    const text = (from, to) => String.fromCharCode(...marker.subarray(from, to));
    const name = text(MARKER_TAG.length, nameEnd);
    const versionBytes = marker.subarray(nameEnd + 1, versionEnd);
    // Printable, no space, and neither " nor \ (imageVersionCharOk()).
    const refused = (b) => b <= 0x20 || b > 0x7e || b === 0x22 || b === 0x5c;
    if (!NAMES.includes(name) || versionBytes.some(refused)) return unknown;
    return { firmware: name, version: text(nameEnd + 1, versionEnd) };
  };

  // Whether the controller running `self` takes a file, and the line the page
  // shows for it: the file's version, or the mistake. Resolves, never rejects,
  // with { ok, firmware, version, say }.
  const checkFirmware = async (file, self) => {
    let identity = { firmware: "unknown", version: "" };
    try {
      identity = readIdentity(new Uint8Array(await file.slice(0, 4096).arrayBuffer()));
    } catch {
      // A file the browser cannot read is unknown, and refused where unknown is.
    }
    const { firmware, version } = identity;
    if (self === "protor2astropixels") {
      if (firmware === "protor2astropixels") return { ok: true, ...identity, say: `protoR2astropixels ${version}` };
      const say = firmware === "protor2" ? "This is the body's firmware." : "This is not protoR2astropixels firmware.";
      return { ok: false, ...identity, say };
    }
    if (firmware === "protor2astropixels") return { ok: false, ...identity, say: "This is the dome's firmware." };
    return { ok: true, ...identity, say: firmware === "protor2" ? `protoR2 ${version}` : "" };
  };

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

  let holding = "";
  const claim = (who) => {
    if (holding) return false;
    holding = String(who || "upload");
    return true;
  };
  const release = () => {
    holding = "";
  };
  const holder = () => holding;

  window.PAUpdateFlow = { upload, waitForRestart, describe, readIdentity, checkFirmware, claim, release, holder };
})();
