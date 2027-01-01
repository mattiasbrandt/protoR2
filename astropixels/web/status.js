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

  const show = (answering, word) => {
    el("status-dot").className = `dot ${answering ? "ok" : "down"}`;
    el("status-word").textContent = word;
  };

  const render = (s) => {
    el("status-version").textContent = s.firmwareVersion;
    // The reading is one line and may be cut; the whole version is its title.
    el("status-version").title = s.firmwareVersion;
    // pending or proven; the previous version is what Go back returns to.
    const update = s.update || {};
    const known = update.state === "pending" || update.state === "proven";
    el("status-update").textContent = known ? update.state : "-";
    const previous = update.previousVersion ? `previous ${update.previousVersion}` : "";
    el("status-update-detail").textContent =
      [update.state === "pending" ? "being proven" : "", previous].filter(Boolean).join(" \u00b7 ");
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
