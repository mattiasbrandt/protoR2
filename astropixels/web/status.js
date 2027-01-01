// =============================================================================
// status.js
//
// The dome's Status page. Reads:
//   GET /api/status   once, then every 5 s while the tab is showing
// =============================================================================
(() => {
  const REFRESH_MS = 5000;
  const el = (id) => document.getElementById(id);

  const uptime = (ms) => {
    const s = Math.floor(ms / 1000);
    const h = Math.floor(s / 3600);
    const m = Math.floor((s % 3600) / 60);
    if (h > 0) return `${h} h ${m} min`;
    if (m > 0) return `${m} min ${s % 60} s`;
    return `${s} s`;
  };

  const kb = (bytes) => `${(bytes / 1024).toFixed(1)} KB`;

  // update.state in the page's words.
  const UPDATE_STATE = { pending: "being proven", proven: "kept" };

  // link.transport in the operator's labels.
  const LINK_TRANSPORT = { uart: "UART (slip ring)", wifi: "WiFi (fallback)", disconnected: "not linked" };

  const show = (answering, word) => {
    el("status-dot").className = `dot ${answering ? "ok" : "down"}`;
    el("status-word").textContent = word;
  };

  const render = (s) => {
    el("status-version").textContent = s.firmwareVersion;
    // The reading is one line and may be cut; the whole version is its title.
    el("status-version").title = s.firmwareVersion;
    // The proof, as a phrase; the previous version is what Go back returns to.
    const update = s.update || {};
    el("status-update").textContent = UPDATE_STATE[update.state] || "-";
    el("status-update-detail").textContent = update.previousVersion ? `previous ${update.previousVersion}` : "";
    // The network: its name, then the address, or why the join failed.
    const wifi = s.wifi || {};
    const trouble = window.PADomeWords.wifiError(wifi.lastError);
    el("status-wifi").textContent = wifi.ssid || "-";
    el("status-wifi").title = wifi.ssid || "";
    el("status-wifi-detail").textContent = !wifi.mode
      ? ""
      : wifi.mode === "station"
        ? wifi.ip
          ? `${wifi.ip} \u00b7 ${s.wifiRssi} dBm`
          : trouble || "joining"
        : `hosting${wifi.mode === "recovery" ? " \u00b7 recovery" : ""}`;
    el("status-default-pw").hidden = !wifi.apPasswordIsDefault;
    // The link to the body, then where the dome reaches it.
    const link = s.link || {};
    el("status-link").textContent = LINK_TRANSPORT[link.transport] || "-";
    el("status-link-detail").textContent = [link.bodyHost, link.bodyIp].filter(Boolean).join(" \u00b7 ");
    el("status-uptime").textContent = uptime(s.uptimeMs);
    el("status-reset").textContent = s.resetReason;
    el("status-heap-free").textContent = kb(s.heapFree);
    el("status-heap-detail").textContent =
      `lowest ${kb(s.heapMin)} \u00b7 largest block ${kb(s.heapLargestBlock)}`;
  };

  const refresh = async () => {
    try {
      const response = await fetch("/api/status", { cache: "no-store" });
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
      render(await response.json());
      show(true, "answering");
    } catch {
      show(false, "not answering");
    }
  };

  refresh();
  window.setInterval(() => {
    if (!document.hidden) refresh();
  }, REFRESH_MS);
  document.addEventListener("visibilitychange", () => {
    if (!document.hidden) refresh();
  });
})();
