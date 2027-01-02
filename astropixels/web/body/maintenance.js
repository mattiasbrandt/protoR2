// =============================================================================
// body/maintenance.js
//
// The Dome Controller card on the body's Maintenance page, served by the dome
// and mounted by the body's loader (data/dome_loader.js): the dome answering,
// its address, its version and two memory numbers with the body's names; the
// line while the dome's own network keeps its default password; and, while
// the dome is on another network than the body's, the loader's WiFi share.
//
// It is built from nothing on every mount: the body's page keeps its nodes
// when the builder leaves and comes back, and mounts it again.
//
// Reads:
//   the dome's status on the page's one dome stream (ctx.events), or, when
//   the dome refuses the stream, GET /api/status every 5 s (ctx.api)
// Everything from the dome is text from the network: nothing is set as HTML.
// =============================================================================
(() => {
  const POLL_MS = 5000;

  // The body's own words for the same numbers (data/maintenance.html,
  // Diagnostics), so both controllers read alike.
  const kb = (value) => {
    const bytes = Number(value);
    return value !== undefined && value !== null && Number.isFinite(bytes) && bytes >= 0
      ? `${Math.round(bytes / 1024)} KB`
      : "Unknown";
  };

  const node = (tag, className, text) => {
    const el = document.createElement(tag);
    if (className) el.className = className;
    if (text !== undefined) el.textContent = text;
    return el;
  };

  const reading = (label, hint) => {
    const item = node("div", "status-item");
    const value = node("span", "waiting", "");
    const dd = node("dd");
    dd.append(value);
    item.append(node("dt", "", label), dd);
    if (hint) item.append(node("span", "hint", hint));
    return { item, value };
  };

  const cards = new WeakMap();

  window.PADome.registerSection("maintenance", {
    mount(el, ctx) {
      const card = { live: true, polling: false, pollTimer: null, offered: false };
      cards.set(el, card);

      const sect = node("div", "sect");
      sect.append(node("h2", "", ctx.heading || "Dome Controller"), node("span", "sub", "Answering"));

      const grid = node("dl", "status-grid");
      const address = reading("Address");
      const version = reading("Version");
      const free = reading("Memory free", "free now");
      const largest = reading("Largest block", "small means fragmented");
      [address, version, free, largest].forEach((r) => grid.append(r.item));
      address.value.textContent = ctx.base.replace(/^https?:\/\//, "");
      address.value.className = "";
      version.value.textContent = ctx.identity.version;
      version.value.className = "";

      // The same field, and the same words, as the dome's own pages, pointed at
      // the dome's WiFi page: on the body, "the WiFi page" is the body's.
      const defaultPw = node("p", "note note-act");
      const wifiPage = node("a", "", "the dome's WiFi page");
      wifiPage.href = `${ctx.base}/wifi.html`;
      wifiPage.target = "_blank";
      wifiPage.rel = "noopener";
      defaultPw.append("The dome's own network still has the default password. Change it on ", wifiPage, ".");
      defaultPw.hidden = true;

      // Which network the dome is on, beside the offer, so the builder sees what
      // the press changes (an extender's name, say, is still the same LAN).
      const share = node("div");
      const onNetwork = node("p", "hint");
      share.append(onNetwork);
      share.hidden = true;

      el.replaceChildren(sect, grid, defaultPw, share);

      // The share, while the dome is on another network than the body's. The
      // loader's own button: it talks to the body, and hides itself while the
      // link is on WiFi.
      let domeSsid = "";
      const offerShare = () => {
        if (!ctx.wifiShare) return;
        ctx.wifiShare.network().then((network) => {
          if (!card.live) return;
          const differs = domeSsid !== "" && network !== "" && domeSsid !== network;
          onNetwork.textContent = `The Dome Controller is on ${domeSsid}.`;
          if (differs && !card.offered) {
            card.offered = true;
            ctx.wifiShare.offer(share);
          }
          share.hidden = !differs;
        });
      };

      const render = (status) => {
        if (!card.live || !status || typeof status !== "object") return;
        if (typeof status.firmwareVersion === "string" && status.firmwareVersion) {
          version.value.textContent = status.firmwareVersion;
        }
        free.value.textContent = kb(status.heapFree);
        free.value.className = "";
        largest.value.textContent = kb(status.heapLargestBlock);
        largest.value.className = "";
        const wifi = status.wifi && typeof status.wifi === "object" ? status.wifi : {};
        defaultPw.hidden = wifi.apPasswordIsDefault !== true;
        domeSsid = typeof wifi.ssid === "string" ? wifi.ssid : "";
        offerShare();
      };

      const read = () =>
        ctx.api.status({ timeoutMs: POLL_MS }).then(
          (answer) => render(answer.data),
          (error) => console.warn("[dome maintenance] the dome's status was not read:", error),
        );

      // The dome refused the page's stream: read it every 5 s instead, until
      // the stream gives a status again. A hidden tab asks nothing, as the
      // loader closes its stream then.
      const poll = () => {
        if (!card.live || !card.polling) return;
        const next = () => {
          if (card.live && card.polling) card.pollTimer = window.setTimeout(poll, POLL_MS);
        };
        if (document.visibilityState === "hidden") next();
        else read().finally(next);
      };
      const stopPolling = () => {
        card.polling = false;
        window.clearTimeout(card.pollTimer);
        card.pollTimer = null;
      };

      ctx.events.subscribe("status", (type, payload) => {
        if (type === "busy") {
          if (!card.polling) {
            card.polling = true;
            poll();
          }
          return;
        }
        if (card.polling) stopPolling();
        render(payload);
      });
      read();
    },
    unmount(el) {
      const card = cards.get(el);
      if (!card) return;
      card.live = false;
      window.clearTimeout(card.pollTimer);
      cards.delete(el);
    },
  });
})();
