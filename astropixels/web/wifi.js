// =============================================================================
// wifi.js
//
// The dome's WiFi page. Reads:
//   GET  /api/wifi        the saved network, never a password
//   GET  /api/status      the network the dome is on now (wifi.*)
//   GET  /api/wifi/scan   the networks the dome can see; asked again every 3 s
//                         while the dome scans
// Writes:
//   POST /api/wifi        mode, ssid, password, bodyIp, apPassword
// A password field is never filled back: blank keeps the saved one.
// =============================================================================
(() => {
  const SCAN_RETRY_MS = 3000;
  // After a Save that should move the dome, when to look once more: a dome
  // still answering did not move, and shows where it is.
  const RECHECK_MS = 3000;
  const SCAN_TRIES = 10;
  const el = (id) => document.getElementById(id);
  const words = window.PADomeWords;

  const nets = el("nets");
  const ssid = el("ssid");
  const password = el("password");
  const bodyIp = el("body-ip");
  const apPassword = el("ap-password");
  const save = el("wifi-save");
  const feedback = el("wifi-feedback");
  const next = el("wifi-next");
  const scanState = el("scan-state");
  const scanAgain = el("scan-again");

  let saved = null;
  let live = null;  // status.wifi: the network the dome is on now
  let scanTimer = null;

  const mode = () => (el("mode-ap").checked ? "ap" : "station");
  // The picked network: the typed name wins over the list, and with neither,
  // the saved one, so a save of the body address alone needs no pick.
  const chosenName = () => {
    if (ssid.value) return ssid.value;
    const picked = nets.querySelector("input:checked");
    if (picked) return picked.value;
    return saved && saved.mode === "station" ? saved.ssid : "";
  };

  const say = (text, kind) => {
    feedback.textContent = text;
    feedback.className = `feedback${kind ? ` ${kind}` : ""}`;
  };

  // Whether Save moves the dome to another network: another choice than the
  // live one, another name, or a new password. Recovery is left by any Save,
  // which always names the choice (wifi_rules.h domeNetSaveJoins()).
  const willChange = () => {
    if (!live) return true;
    if (mode() === "ap") return live.mode !== "ap";
    return live.mode !== "station" || chosenName() !== live.ssid || password.value !== "";
  };

  const showNext = () => {
    const name = chosenName();
    if (!willChange()) {
      next.textContent = "";
    } else if (mode() === "ap") {
      next.textContent = "The dome hosts AstroPixels. Join it, then open 192.168.4.1.";
    } else {
      next.textContent = name
        ? `The dome joins ${name} and leaves this network. Find it on the body's web, or at astropixelsplus.local.`
        : "";
    }
  };

  const showMode = () => {
    el("join-fields").hidden = mode() === "ap";
    showNext();
    if (mode() === "station" && !nets.childElementCount) scan(0);
  };

  const renderNets = (list) => {
    nets.replaceChildren();
    for (const net of list) {
      const item = document.createElement("li");
      const label = document.createElement("label");
      const radio = document.createElement("input");
      radio.type = "radio";
      radio.name = "net";
      radio.value = net.ssid;
      radio.checked = !ssid.value && saved && saved.ssid === net.ssid;
      const name = document.createElement("span");
      name.className = "net-name";
      name.textContent = net.ssid;
      const signal = document.createElement("span");
      signal.className = "net-signal";
      signal.textContent = `${net.rssi} dBm`;
      label.append(radio, name, signal);
      item.append(label);
      nets.append(item);
    }
  };

  // Asks for the list; while the dome scans it answers {"scanning":true} at
  // once, and the page asks again, at most SCAN_TRIES times.
  const scan = (tries) => {
    window.clearTimeout(scanTimer);
    scanState.textContent = "The list may take a few seconds";
    scanState.dataset.state = "scanning";
    scanAgain.disabled = true;
    fetch("/api/wifi/scan", { cache: "no-store" })
      .then((r) => (r.ok ? r.json() : null))
      .catch(() => null)
      .then((answer) => {
        if (answer && answer.scanning && tries + 1 < SCAN_TRIES) {
          scanTimer = window.setTimeout(() => scan(tries + 1), SCAN_RETRY_MS);
          return;
        }
        scanAgain.disabled = false;
        if (!answer || answer.scanning) {
          scanState.textContent = "The dome did not answer with a list.";
          scanState.dataset.state = "no answer";
          return;
        }
        const list = answer.networks || [];
        renderNets(list);
        // A failed scan keeps the last list: the radio was busy, most often
        // joining, and Look again asks once it is free.
        if (answer.failed) {
          scanState.textContent = "The dome could not look just now.";
          scanState.dataset.state = "failed";
        } else {
          scanState.textContent = list.length ? "" : "None found";
          scanState.dataset.state = list.length ? "listed" : "none";
        }
      });
  };

  const renderNow = (status) => {
    const wifi = status && status.wifi;
    live = wifi || null;
    delete el("wifi-now").dataset.state;
    const dot = el("wifi-dot");
    const text = el("wifi-now-text");
    if (!wifi) {
      dot.className = "dot down";
      text.textContent = "not answering";
      return;
    }
    const trouble = words.wifiError(wifi.lastError);
    dot.className = `dot ${status.wifiConnected && !trouble ? "ok" : "down"}`;
    if (wifi.mode === "station") {
      text.textContent = wifi.ip
        ? `on ${wifi.ssid} \u00b7 ${wifi.ip}`
        : `joining ${wifi.ssid}${trouble ? ` \u00b7 ${trouble}` : ""}`;
    } else {
      text.textContent = `hosting ${wifi.ssid}${wifi.mode === "recovery" ? " \u00b7 recovery" : ""}`;
    }
  };

  const renderSaved = (wifi) => {
    saved = wifi;
    el(wifi.mode === "ap" ? "mode-ap" : "mode-station").checked = true;
    bodyIp.value = wifi.bodyIp || "";
    password.value = "";
    apPassword.value = "";
    el("password-hint").textContent = wifi.staPasswordSet ? "saved; blank keeps it" : "";
    // The dome's own network keeps the password it started with until it
    // next starts it (GET /api/wifi, apPassword).
    // In recovery a Save from this page leaves it, so a new one is used at once.
    const when = live && live.mode === "recovery" ? "used as soon as you save" : "used the next time the dome hosts it";
    el("ap-password-hint").textContent =
      `${wifi.apPasswordSet ? "saved; blank keeps it" : "8 to 63 characters"} \u00b7 ${when}`;
    el("wifi-default-pw").hidden = !wifi.apPasswordIsDefault;
    for (const radio of nets.querySelectorAll("input")) radio.checked = radio.value === wifi.ssid;
    showMode();
  };

  const load = () =>
    Promise.all([
      fetch("/api/wifi", { cache: "no-store" }).then((r) => (r.ok ? r.json() : null)).catch(() => null),
      fetch("/api/status", { cache: "no-store" }).then((r) => (r.ok ? r.json() : null)).catch(() => null),
    ]).then(([wifi, status]) => {
      renderNow(status);
      if (wifi) renderSaved(wifi);
      else say("The dome did not answer. Check you are on its WiFi, then try again.", "refused");
    });

  save.addEventListener("click", () => {
    const body = new URLSearchParams();
    body.set("mode", mode());
    if (mode() === "station") {
      const name = chosenName();
      if (!name) {
        say("Pick a network, or type its name.", "refused");
        return;
      }
      body.set("ssid", name);
      if (password.value) body.set("password", password.value);
    }
    body.set("bodyIp", bodyIp.value.trim());
    if (apPassword.value) body.set("apPassword", apPassword.value);
    const changing = willChange();
    save.disabled = true;
    say("");
    fetch("/api/wifi", { method: "POST", body })
      .then((r) => r.json())
      .catch(() => null)
      .then((answer) => {
        save.disabled = false;
        if (!answer) {
          say("The dome did not answer. Check you are on its WiFi, then try again.", "refused");
          return;
        }
        if (!answer.ok) {
          say(words.sentence(answer.result, answer.why), "refused");
          return;
        }
        say(words.sentence("ok"), "done");
        password.value = "";
        apPassword.value = "";
        if (changing) {
          // The dome moves a second after its answer: what it is on now is
          // about to end, so it is not shown as current.
          el("wifi-dot").className = "dot";
          el("wifi-now-text").textContent = "changing network";
          el("wifi-now").dataset.state = "changing";
          window.setTimeout(() => {
            fetch("/api/status", { cache: "no-store" })
              .then((r) => (r.ok ? r.json() : null))
              .catch(() => null)
              .then((status) => {
                if (status) load();
              });
          }, RECHECK_MS);
          return;
        }
        load();
      });
  });

  el("mode-station").addEventListener("change", showMode);
  el("mode-ap").addEventListener("change", showMode);
  nets.addEventListener("change", () => {
    ssid.value = "";
    showNext();
  });
  ssid.addEventListener("input", showNext);
  password.addEventListener("input", showNext);
  scanAgain.addEventListener("click", () => scan(0));

  load();
})();
