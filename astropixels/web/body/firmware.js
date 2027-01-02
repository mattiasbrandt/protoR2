// =============================================================================
// body/firmware.js
//
// The Dome Controller's firmware on the body's Firmware page, served by the
// dome and mounted by the body's loader (data/dome_loader.js): the version it
// runs, a notice when it and the body run different releases, and an upload
// of a new image straight to the dome.
//
// The upload is the body's update flow (data/update_flow.js, window
// PAUpdateFlow) with the dome's address: the file is read before a byte is
// sent, and only a protoR2astropixels image goes. It is a simple request - a
// form and no progress listener - since the dome answers no OPTIONS.
//
// An upload outlives this section. The dome restarts into the new image, so
// the link goes quiet and the loader takes the section down, and the section
// that comes back is the new firmware's own module. So the upload runs apart
// from any element, and keeps where it is in sessionStorage (RUN_KEY), which
// the section on screen, this one or the next firmware's, draws from; the
// page's one upload (PAUpdateFlow.claim()) is held until the dome is back.
// Back means back on the uploaded version: the image's marker and the dome's
// firmwareVersion are the same text (both PA_FIRMWARE_VERSION, which the
// build refuses to cut: include/image_identity.h, include/version_stamp.h).
// A record is its page view's (performance.timeOrigin, the same for every
// module of one page view); one an earlier page view left is shown once.
//
// Writes:
//   POST <dome>/upload/firmware   the image, field `firmware`
// Reads:
//   GET <dome>/api/status         until the dome answers after its restart
// Everything from the dome is text from the network: nothing is set as HTML.
// =============================================================================
(() => {
  // { phase: "uploading" | "restarting" | "proving" | "done" | "failed", say,
  // view }, and the page event that tells a mounted section it moved.
  const RUN_KEY = "dome_firmware_update";
  const RUN_EVENT = "pa-dome-firmware-update";
  const HOLDER = "dome firmware";
  const VIEW = String(performance.timeOrigin);
  const RUNNING = new Set(["uploading", "restarting"]);
  // The proof of the running image in the dome's own Update page's words
  // (astropixels/web/update.js), looked at again every 5 s while it is being
  // proven, for two minutes at most.
  const PROOF = { pending: "being proven", proven: "kept" };
  const PROOF_POLL_MS = 5000;
  const PROOF_POLLS = 24;
  // A release, with or without build metadata: "v1.12.0", "v1.12.0+branch".
  // A build between tags ("-15-gabc"), a dirty tree or "-dev" is no release.
  const RELEASE = /^v?(\d+)\.(\d+)\.(\d+)(?:\+[0-9A-Za-z.-]+)?$/;

  const readRun = () => {
    try {
      const run = JSON.parse(sessionStorage.getItem(RUN_KEY) || "null");
      return run && typeof run.phase === "string" && typeof run.say === "string" ? run : null;
    } catch (_error) {
      return null;
    }
  };

  const saveRun = (phase, say) => {
    try {
      sessionStorage.setItem(RUN_KEY, JSON.stringify({ phase, say, view: VIEW }));
    } catch (error) {
      console.warn("[dome firmware] the upload's state was not kept:", error);
    }
    window.dispatchEvent(new Event(RUN_EVENT));
  };

  const releaseOf = (version) => {
    const m = RELEASE.exec(typeof version === "string" ? version : "");
    return m ? [Number(m[1]), Number(m[2]), Number(m[3])] : null;
  };

  // "Dome Controller runs 1.11.0; the body runs 1.12.0: update the dome", or
  // "" when the release parts match or either side is not a release.
  const versionNotice = (domeVersion, bodyVersion) => {
    const dome = releaseOf(domeVersion);
    const body = releaseOf(bodyVersion);
    if (!dome || !body) return "";
    const order = dome.findIndex((part, i) => part !== body[i]);
    if (order < 0) return "";
    const behind = dome[order] < body[order] ? "the dome" : "the body";
    return `Dome Controller runs ${dome.join(".")}; the body runs ${body.join(".")}: update ${behind}`;
  };

  // A refusal in the dome's words. An answer with no word - nothing reached
  // the dome, or something before the route refused it - still gets one.
  const refusal = (flow, answer) => {
    if (answer.status === 0) {
      return "The Dome Controller did not answer. Check this computer is on its network, then try again.";
    }
    if (answer.result) return flow.describe(answer);
    const word = answer.status === 413 ? "too long" : answer.status === 503 ? "busy" : "bad value";
    return window.PADomeWords.sentence(word);
  };

  // The upload, start to end, writing only its state: no element of any
  // section, since the one that pressed may be gone before it ends.
  // After the restart: the dome is on the uploaded version or it is not, and
  // while it proves it, that is said and not yet final.
  const settle = async (base, uploaded, polls) => {
    const again = () => window.setTimeout(() => settle(base, uploaded, polls + 1), PROOF_POLL_MS);
    let status = null;
    try {
      status = await (await fetch(`${base}/api/status`, { cache: "no-store" })).json();
    } catch (error) {
      console.warn("[dome firmware] the dome's status was not read after the restart:", error);
    }
    const running = status && typeof status.firmwareVersion === "string" ? status.firmwareVersion : "";
    if (!running) {
      if (polls < PROOF_POLLS) again();
      else saveRun("failed", "The Dome Controller is back, but did not say which version it runs.");
      return;
    }
    if (running !== uploaded) {
      saveRun("failed", `The Dome Controller came back on ${running}, not ${uploaded}.`);
      return;
    }
    const state = status.update && status.update.state;
    const proof = PROOF[state];
    const line = `The Dome Controller is back, running ${running}${proof ? `, ${proof}` : ""}.`;
    if (state !== "pending") {
      saveRun("done", line);
      return;
    }
    saveRun("proving", line);
    if (polls < PROOF_POLLS) again();
  };

  const run = async (flow, base, file, uploaded) => {
    saveRun("uploading", `Uploading ${file.name}...`);
    const answer = await flow.upload(base, "/upload/firmware", "firmware", file);
    if (!answer.ok) {
      flow.release();
      saveRun("failed", refusal(flow, answer));
      return;
    }
    saveRun("restarting", "Waiting for the Dome Controller to restart...");
    flow.waitForRestart(base, {
      attempt: (left) => saveRun("restarting", `Waiting for the Dome Controller... (${left} tries left)`),
      back: () => {
        flow.release();
        settle(base, uploaded, 0);
      },
      gaveUp: () => {
        flow.release();
        saveRun("failed", "The Dome Controller did not come back. Check its power, then reload this page.");
      },
    });
  };

  const node = (tag, className, text) => {
    const el = document.createElement(tag);
    if (className) el.className = className;
    if (text !== undefined) el.textContent = text;
    return el;
  };

  // The body's act face: its icon from the shell's sprite, then its words.
  const uploadButton = (words) => {
    const button = node("button", "btn btn-sm accent icon-act");
    button.type = "button";
    const svgNs = "http://www.w3.org/2000/svg";
    const icon = document.createElementNS(svgNs, "svg");
    icon.setAttribute("class", "i");
    icon.setAttribute("aria-hidden", "true");
    icon.setAttribute("focusable", "false");
    const use = document.createElementNS(svgNs, "use");
    use.setAttribute("href", "#i-upload-outline");
    icon.append(use);
    button.append(icon, node("span", "act-label", words));
    return button;
  };

  const sections = new WeakMap();

  window.PADome.registerSection("firmware", {
    mount(el, ctx) {
      // The body's modules, from the body's own firmware: an upload only where
      // they offer what it needs.
      const flow = window.PAUpdateFlow;
      const canUpload = Boolean(flow && typeof flow.claim === "function" && window.PAOverlay);
      const version = ctx.identity.version;

      const sect = node("div", "sect");
      sect.append(node("h2", "", ctx.heading || "Dome Controller firmware"), node("span", "sub", `runs ${version}`));
      const parts = [sect];

      const notice = versionNotice(version, ctx.bodyVersion);
      if (notice) parts.push(node("p", "note note-act", notice));

      const form = node("div", "form-grid");
      const field = node("label", "field");
      const input = node("input", "file-input");
      input.type = "file";
      input.accept = ".bin";
      input.setAttribute("aria-label", "Select the Dome Controller's firmware file");
      const hint = node("span", "hint", "The dome's build writes it to ");
      hint.append(node("code", "", ".pio/build/astropixels/firmware.bin"), "; a release names it ",
        node("code", "", "astropixels-firmware.bin"), ".");
      field.append(node("span", "", "Firmware file"), input, hint);
      const row = node("div", "button-row button-row-compact");
      const button = uploadButton("Upload to the Dome Controller");
      row.append(button);
      form.append(field, row);
      parts.push(form);

      const feedback = node("div", "feedback");
      feedback.setAttribute("role", "status");
      feedback.setAttribute("aria-live", "polite");
      feedback.setAttribute("aria-atomic", "true");
      parts.push(feedback);

      if (!canUpload) {
        el.replaceChildren(...parts.slice(0, notice ? 2 : 1),
          node("p", "note note-info", "These body pages cannot upload to the Dome Controller. Update the body first."));
        return;
      }
      el.replaceChildren(...parts);

      const say = (text, kind = "") => {
        feedback.textContent = text;
        feedback.className = kind ? `feedback ${kind}` : "feedback";
      };

      // Where an upload of this page view has got to, through the restart and
      // a visit to another page. An earlier page view's outcome is shown once
      // and let go, as the body's own ota_flash_success; its upload, cut off
      // by the reload, is not running and is not shown.
      const drawRun = () => {
        let upload = readRun();
        if (upload && upload.view !== VIEW) {
          sessionStorage.removeItem(RUN_KEY);
          if (RUNNING.has(upload.phase)) upload = null;
        } else if (upload && RUNNING.has(upload.phase) && flow.holder() !== HOLDER) {
          sessionStorage.removeItem(RUN_KEY);
          upload = null;
        }
        button.disabled = flow.holder() === HOLDER;
        if (!upload) return;
        say(upload.say, upload.phase === "done" ? "success" : upload.phase === "failed" ? "error" : "");
      };
      drawRun();
      window.addEventListener(RUN_EVENT, drawRun);
      sections.set(el, drawRun);

      // The file is read as soon as it is chosen, and again on Upload.
      const check = async () => {
        const file = input.files && input.files[0];
        if (!file) return null;
        const verdict = await flow.checkFirmware(file, "protor2astropixels");
        say(verdict.say, verdict.ok ? "" : "error");
        return verdict;
      };
      input.addEventListener("change", () => {
        if (flow.holder() !== HOLDER) sessionStorage.removeItem(RUN_KEY);
        check();
      });

      button.addEventListener("click", async () => {
        const file = input.files && input.files[0];
        if (!file) {
          say("Select a .bin file first.");
          return;
        }
        if (flow.holder()) {
          say("Another upload is already in progress.");
          return;
        }
        const verdict = await check();
        if (!verdict.ok) {
          say(`${verdict.say} Nothing was sent.`, "error");
          return;
        }
        const go = await window.PAOverlay.ask({
          title: "Upload this firmware to the Dome Controller?",
          body: "The dome restarts into it. Keep its power on until it is back.",
          yes: "Upload it",
          yesIcon: "upload-outline",
          no: "Not now",
          danger: true,
          near: button,
        });
        if (!go) {
          say("Dome firmware upload canceled.");
          return;
        }
        if (!flow.claim(HOLDER)) {
          say("Another upload is already in progress.");
          return;
        }
        run(flow, ctx.base, file, verdict.version);
      });
    },
    unmount(el) {
      const drawRun = sections.get(el);
      if (drawRun) window.removeEventListener(RUN_EVENT, drawRun);
      sections.delete(el);
    },
  });
})();
