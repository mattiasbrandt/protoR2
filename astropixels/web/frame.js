// =============================================================================
// frame.js
//
// The dome pages' frame: the nav, from the one list of pages. A page adds
// itself here.
// =============================================================================
(() => {
  const PAGES = [
    ["/", "Status"],
    ["/wifi.html", "WiFi"],
    ["/update.html", "Update"],
  ];
  const nav = document.getElementById("frame-nav");
  if (!nav) return;
  const here = window.location.pathname === "/index.html" ? "/" : window.location.pathname;
  for (const [href, label] of PAGES) {
    const link = document.createElement("a");
    link.href = href;
    link.textContent = label;
    if (href === here) link.setAttribute("aria-current", "page");
    nav.appendChild(link);
  }
})();
