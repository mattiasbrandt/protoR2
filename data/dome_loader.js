// =============================================================================
// data/dome_loader.js
//
// The loader for the Dome Controller's sections on the body's pages (#658).
// The sections live in the dome's firmware and are loaded from it over WiFi;
// the body keeps only this loader and the lines for when the dome cannot be
// reached. A page gives it a mount point and a section name, and nothing else:
//
//   PADome.mountSection(el, { section: "panels", needs: "panels" });
//
// `section` names the module the dome serves at /body/<section>.js; `needs`
// is one value of the identity's `provides`, or absent for a section every
// protoR2astropixels dome has.
//
// Finding the dome, once per page view and shared by every mount: the body's
// status (data/status_stream.js) says through dome_link whether the dome it
// hears serves sections and at which address; GET http://<address>/api/identity
// must answer board "astropixels" within 2000 ms. Then the modules the identity
// names in `shared` load from /body/shared/, in that order, then each mounted
// section's /body/<section>.js, each once, as a plain <script>, each URL with
// ?v=<identity version> so a section is always the running firmware's.
//
// A section registers itself:
//
//   PADome.registerSection("panels", { mount(el, ctx) {...}, unmount(el) {...} });
//
// ctx gives it base (the dome's address), identity, api (dome_api.js bound to
// base), words (dome_words.js), events (the page's one dome stream:
// subscribe(type, fn) calls fn(type, payload) and returns an unsubscribe; a
// refused stream calls every subscriber with "busy") and onDomeLost(fn). A
// section never finds the dome itself, never reads dome_link, and never opens
// an EventSource of its own: the dome allows two streams in all.
//
// While it cannot show a section, a mount shows one line, the wording below,
// and nothing is sent to the dome (the identity, the way back, aside). The
// loader acts on changes of dome_link, not on every status frame. Everything
// from the dome is text from the network: a module name that is not a plain
// file name is not loaded, and nothing from the dome is set as HTML.
//
// Inert until the first mountSection(): it reads, asks and opens nothing at
// load, so a page that mounts nothing behaves exactly as before.
// =============================================================================
(() => {
  const IDENTITY_TIMEOUT_MS = 2000;
  const RETRY_MS = 10000;
  const MODULE_NAME = /^[a-z0-9_]+\.js$/;
  const SECTION_NAME = /^[a-z0-9_]+$/;
  const DOME_BOARD = "astropixels";
  // Read in this one place, and only to tell "the dome we knew went quiet"
  // from another dome firmware once serves_sections is false.
  const FIRMWARE_SERVING_SECTIONS = "protor2astropixels";

  // The loader's own wording: the dome may be unreachable, so no dome module
  // can carry it. .note-act where the builder has something to do.
  const LINES = {
    starting: { title: "Starting", act: false },
    offNetwork: {
      title: "On the slip ring, not on this network",
      detail: "Its setup needs the dome and this computer on the same network.",
      act: true,
    },
    offNetworkWifi: {
      title: "Not on this network",
      detail: "Its setup needs the dome and this computer on the same network.",
      act: true,
    },
    auth: { title: "Cannot join WiFi: wrong password", act: true },
    nf: { title: "Cannot join WiFi: network not found", act: true },
    noip: { title: "Cannot join WiFi: no address from the network", act: true },
    err: { title: "Cannot join WiFi", act: true },
    hosting: { title: "Hosting its own network", detail: "Join AstroPixels to set its WiFi.", act: true },
    notHeard: { title: "Not heard", act: false },
    cannotSetUp: { title: "The Dome Controller runs firmware that this page cannot set up.", act: true },
  };
  const WIFI_TROUBLE = { auth: "auth", nf: "nf", noip: "noip", err: "err", ap: "hosting", rec: "hosting" };

  // What dome_link means for every mount: nothing (the page as before), a
  // line, or a dome to ask at an address.
  const situationOf = (dl) => {
    if (!dl || typeof dl !== "object") return { kind: "none" };
    if (dl.state === "lost") {
      return dl.firmware === FIRMWARE_SERVING_SECTIONS ? { kind: "line", line: "notHeard" } : { kind: "none" };
    }
    if (dl.state !== "connected" || dl.serves_sections !== true) return { kind: "none" };
    const trouble = WIFI_TROUBLE[dl.wifi];
    if (trouble) return { kind: "line", line: trouble };
    const address = typeof dl.address === "string" ? dl.address : "";
    if (address === "") return { kind: "line", line: "starting" };
    const version = typeof dl.version === "string" ? dl.version : "";
    return { kind: "dome", address, transport: dl.transport, version };
  };
  const keyOf = (s) => `${s.kind}|${s.line || ""}|${s.address || ""}`;

  const mounts = [];
  const registry = new Map();
  const scripts = new Map();  // URL -> the promise of its load
  let watching = false;
  let current = { kind: "none" };
  let currentKey = keyOf(current);
  // Every change of situation starts a new generation; anything still on its
  // way from an older one finds gen moved on and does nothing.
  let gen = 0;
  // The transport and the version are not in the key. The body moving between
  // the slip ring and WiFi changes only the words of the off-network line,
  // never a section. A new version from the same dome is a new generation
  // (onStatus()), so its sections are the new firmware's; a version briefly
  // empty or absent is no change.
  // The dome asked in this generation: reach is "asking", "off" (no answer)
  // or "answered", with identity (null when it is not a dome this page sets
  // up), api and words; inFlight while the identity is on its way, and wanted
  // when it is to be asked once a mount is on screen again.
  let dome = null;
  let retryTimer = null;

  const report = (what, error) => console.error(`[dome_loader] ${what}:`, error);

  // --- The lines ---------------------------------------------------------------

  // Written only when it changes, so a status tick never rebuilds a mount.
  const show = (m, line) => {
    if (m.shown === line) return;
    m.shown = line;
    if (line === null) {
      m.el.replaceChildren();
      m.el.hidden = true;
      return;
    }
    const words = LINES[line];
    const p = document.createElement("p");
    p.className = `note ${words.act ? "note-act" : "note-info"}`;
    p.setAttribute("role", "status");
    const title = document.createElement("b");
    title.textContent = words.title;
    p.append(title);
    if (words.detail) p.append(`. ${words.detail}`);
    // The WiFi share's button (slice 658b) joins this line on a mount made
    // with offerWifiShare, for the lines where the dome is off this network.
    m.el.replaceChildren(p);
    m.el.hidden = false;
  };

  // --- The one dome stream -----------------------------------------------------

  const stream = { source: null, listeners: new Set(), bound: new Set() };

  // Over a copy: a listener that subscribes again from inside its own call is
  // not handed the same event again.
  const dispatch = (type, payload) => {
    [...stream.listeners].forEach((entry) => {
      if (type !== "busy" && entry.type !== type) return;
      try {
        entry.fn(type, payload);
      } catch (error) {
        report(`a section's ${type} listener threw`, error);
      }
    });
  };

  const bindType = (type) => {
    if (!stream.source || stream.bound.has(type)) return;
    stream.bound.add(type);
    stream.source.addEventListener(type, (event) => {
      if (type !== "status") {
        dispatch(type, event.data);
        return;
      }
      let parsed;
      try {
        parsed = JSON.parse(event.data);
      } catch (error) {
        report("the dome's status event was not JSON", error);
        return;
      }
      dispatch(type, parsed);
    });
  };

  const closeStream = () => {
    if (!stream.source) return;
    stream.source.close();
    stream.source = null;
    stream.bound.clear();
  };

  const openStream = () => {
    if (stream.source || stream.listeners.size === 0 || document.visibilityState === "hidden") return;
    if (!dome || dome.reach !== "answered" || !dome.api) return;
    const source = dome.api.events();
    stream.source = source;
    // CLOSED after an error is a refusal - the dome's busy for a third
    // stream, or any answer that is not a stream - where a dropped connection
    // leaves it CONNECTING, and the browser tries again by itself.
    source.onerror = () => {
      if (source !== stream.source || source.readyState !== EventSource.CLOSED) return;
      closeStream();
      dispatch("busy", null);
    };
    stream.listeners.forEach((entry) => bindType(entry.type));
  };

  const subscribe = (type, fn) => {
    const entry = { type: String(type), fn };
    stream.listeners.add(entry);
    if (stream.source) bindType(entry.type);
    else openStream();
    return () => {
      stream.listeners.delete(entry);
      if (stream.listeners.size === 0) closeStream();
    };
  };

  // --- The sections ------------------------------------------------------------

  const unmountSection = (m, lost) => {
    if (!m.impl) return;
    const { impl } = m;
    m.impl = null;
    if (lost) {
      m.lostFns.forEach((fn) => {
        try {
          fn();
        } catch (error) {
          report(`${m.section}'s onDomeLost threw`, error);
        }
      });
    }
    m.lostFns = [];
    // Whatever the section left subscribed ends with it, so a section that
    // forgets cannot keep the dome stream open.
    m.subs.forEach((unsubscribe) => unsubscribe());
    m.subs.clear();
    try {
      if (typeof impl.unmount === "function") impl.unmount(m.el);
    } catch (error) {
      report(`${m.section}'s unmount threw`, error);
    }
    m.el.replaceChildren();
    m.shown = undefined;
  };

  // Every section down and the stream closed: the dome went, or moved.
  const leaveDome = () => {
    mounts.forEach((m) => unmountSection(m, true));
    closeStream();
    stream.listeners.clear();
  };

  const loadScript = (url) => {
    if (scripts.has(url)) return scripts.get(url);
    const loading = new Promise((resolve, reject) => {
      const script = document.createElement("script");
      script.src = url;
      script.onload = () => resolve();
      script.onerror = () => reject(new Error(`${url} did not load`));
      document.head.append(script);
    });
    // A failed load is asked again next time, not remembered.
    loading.catch(() => scripts.delete(url));
    scripts.set(url, loading);
    return loading;
  };

  const moduleUrl = (path) => `${dome.base}${path}?v=${encodeURIComponent(dome.identity.version)}`;

  // The identity's shared modules, in order, once per dome version.
  const loadShared = () => {
    if (!dome.sharedLoad) {
      dome.sharedLoad = dome.identity.shared.reduce((chain, name) => {
        if (typeof name !== "string" || !MODULE_NAME.test(name)) {
          console.warn("[dome_loader] not a module name; not loaded:", name);
          return chain;
        }
        return chain.then(() => loadScript(moduleUrl(`/body/shared/${name}`)));
      }, Promise.resolve());
    }
    return dome.sharedLoad;
  };

  const sectionCtx = (m) => ({
    base: dome.base,
    identity: dome.identity,
    api: dome.api,
    words: window.PADomeWords,
    events: {
      subscribe: (type, fn) => {
        const unsubscribe = subscribe(type, fn);
        const once = () => {
          if (!m.subs.delete(once)) return;
          unsubscribe();
        };
        m.subs.add(once);
        return once;
      },
    },
    onDomeLost: (fn) => {
      if (typeof fn === "function") m.lostFns.push(fn);
    },
  });

  const loadSection = async (m, g) => {
    m.loading = g;
    const url = moduleUrl(`/body/${m.section}.js`);
    try {
      await loadShared();
      if (!scripts.has(url)) registry.delete(m.section);
      await loadScript(url);
    } catch (error) {
      if (g !== gen || !mounts.includes(m) || !m.el.isConnected) return;
      // The dome has just answered, so a module it does not serve is firmware
      // this page cannot set up. Only this mount is affected, and a later
      // mount asks again: a failed load is not remembered.
      report("a dome module did not load", error);
      dome.sharedLoad = null;
      show(m, m.needs ? "cannotSetUp" : null);
      return;
    } finally {
      if (m.loading === g) m.loading = null;
    }
    // Left while it loaded: it is parked, and settles again on its return.
    if (g !== gen || !mounts.includes(m) || !m.el.isConnected) return;
    if (!dome.api && window.PADomeApi) dome.api = window.PADomeApi.bind(dome.base);
    const impl = registry.get(m.section);
    if (!impl) {
      report(`${m.section} loaded but did not register`, new Error("no section"));
      show(m, m.needs ? "cannotSetUp" : null);
      return;
    }
    // The section owns the element from here until it is unmounted.
    m.shown = "section";
    m.el.replaceChildren();
    m.el.hidden = false;
    m.impl = impl;
    try {
      impl.mount(m.el, sectionCtx(m));
    } catch (error) {
      report(`${m.section}'s mount threw`, error);
    }
  };

  // A mount whose element is out of the document is parked, not dropped: the
  // Operator Shell takes a surface it leaves out of the document and keeps it
  // (data/shell.js detach()), and that surface's scripts never mount again
  // when it comes back. Parked, its section is down and its subscriptions
  // ended, and nothing is asked of the dome for it.
  const park = (m) => {
    if (m.parked) return;
    m.parked = true;
    unmountSection(m, false);
    m.shown = undefined;
  };

  const onScreen = () => mounts.some((m) => m.el.isConnected);

  // One mount brought to the situation. Called on every change of situation,
  // for a mount made after one, and when a surface is left or shown again.
  const settle = (m) => {
    if (!m.el.isConnected) {
      park(m);
      return;
    }
    if (m.parked) {
      m.parked = false;
      m.shown = undefined;
    }
    if (current.kind === "none") {
      show(m, null);
      return;
    }
    if (current.kind === "line") {
      show(m, current.line);
      return;
    }
    // A mount on screen that finds the dome still to be asked asks it now,
    // however it got here: a surface shown again, or one the shell attached
    // before its scripts ran and that mounts late. askWhenWanted() sends one
    // request for every mount that meets it.
    if (dome && dome.wanted) askWhenWanted();
    if (!dome || dome.reach === "asking") {
      show(m, "starting");
      return;
    }
    if (dome.reach === "off") {
      show(m, current.transport === "wifi" ? "offNetworkWifi" : "offNetwork");
      return;
    }
    const fit = dome.identity !== null && (!m.needs || dome.identity.provides.includes(m.needs));
    if (!fit) {
      show(m, m.needs ? "cannotSetUp" : null);
      return;
    }
    if (m.impl || m.loading === gen) return;
    loadSection(m, gen);
  };

  const settleAll = () => mounts.slice().forEach(settle);

  // The situation's identity, asked only while a mount is on screen.
  const askWhenWanted = () => {
    if (!dome || dome.inFlight || dome.reach === "answered") return;
    if (!onScreen()) {
      dome.wanted = true;
      return;
    }
    dome.wanted = false;
    ask(gen);
  };

  // --- Finding the dome --------------------------------------------------------

  // The identity as this page can use it, or null.
  const usableIdentity = (json) => {
    if (!json || typeof json !== "object" || json.board !== DOME_BOARD) return null;
    if (typeof json.version !== "string" || json.version === "") return null;
    const strings = (list) => (Array.isArray(list) ? list.filter((v) => typeof v === "string") : []);
    return { ...json, provides: strings(json.provides), shared: strings(json.shared) };
  };

  const cannotReach = (g) => {
    dome.reach = "off";
    settleAll();
    if (retryTimer !== null) return;
    retryTimer = window.setTimeout(() => {
      retryTimer = null;
      if (g === gen) askWhenWanted();
    }, RETRY_MS);
  };

  const ask = async (g) => {
    const abort = new AbortController();
    const timer = window.setTimeout(() => abort.abort(), IDENTITY_TIMEOUT_MS);
    let json;
    const asking = dome;
    asking.inFlight = true;
    try {
      const response = await fetch(`${dome.base}/api/identity`, { signal: abort.signal });
      json = await response.json();
    } catch (_error) {
      // Not reached within the time, or no answer to read: the dome is off
      // this network, which is what the line says.
      if (g === gen) cannotReach(g);
      return;
    } finally {
      window.clearTimeout(timer);
      asking.inFlight = false;
    }
    if (g !== gen) return;
    dome.reach = "answered";
    dome.identity = usableIdentity(json);
    settleAll();
    openStream();
  };

  const enter = (next) => {
    gen++;
    if (retryTimer !== null) {
      window.clearTimeout(retryTimer);
      retryTimer = null;
    }
    leaveDome();
    current = next;
    dome = next.kind === "dome"
      ? { base: `http://${next.address}`, reach: "asking", identity: null, api: null, sharedLoad: null,
        inFlight: false, wanted: false }
      : null;
    settleAll();
    askWhenWanted();
  };

  const onStatus = (type, status) => {
    if (type !== "status") return;
    try {
      const next = situationOf(status && status.dome_link);
      const key = keyOf(next);
      if (key === currentKey) {
        if (next.kind === "dome" && next.version && current.version && next.version !== current.version) {
          enter(next);
          return;
        }
        if (next.kind === "dome" && !next.version) next.version = current.version;
        const transportMoved = next.transport !== current.transport;
        current = next;
        // A mount the page took out or put back itself, with no surface
        // change, is parked or brought back here.
        if (transportMoved) settleAll();
        else mounts.slice().forEach((m) => { if (m.parked === m.el.isConnected) settle(m); });
        return;
      }
      currentKey = key;
      enter(next);
    } catch (error) {
      report("the body's status could not be read", error);
    }
  };

  // The shell names the surface it puts on screen on <body data-page>, after
  // the last one's node left the document and before this one's goes back in;
  // the observer runs once both have happened.
  const onSurfaceChange = () => settleAll();

  const onVisibility = () => {
    if (document.visibilityState === "hidden") closeStream();
    else openStream();
  };

  window.PADome = {
    mountSection(el, options = {}) {
      try {
        const section = options && options.section;
        if (!el || typeof el.replaceChildren !== "function" || typeof section !== "string" || !SECTION_NAME.test(section)) {
          report("mountSection needs an element and a section name", new Error(String(section)));
          return;
        }
        if (mounts.some((m) => m.el === el)) return;
        const m = {
          el,
          section,
          needs: typeof options.needs === "string" ? options.needs : "",
          impl: null,
          lostFns: [],
          subs: new Set(),
          shown: undefined,
          loading: null,
          parked: false,
        };
        mounts.push(m);
        show(m, null);
        if (!watching) {
          if (!window.PAStatusStream) {
            report("no status stream on this page", new Error("PAStatusStream"));
            return;
          }
          watching = true;
          document.addEventListener("visibilitychange", onVisibility);
          new MutationObserver(onSurfaceChange).observe(document.body, {
            attributes: true,
            attributeFilter: ["data-page"],
          });
          // Hands over the last status at once when the page holds one.
          window.PAStatusStream.subscribe(onStatus);
        }
        settle(m);
      } catch (error) {
        report("mountSection failed", error);
      }
    },
    registerSection(name, impl) {
      if (typeof name !== "string" || !SECTION_NAME.test(name) || !impl || typeof impl.mount !== "function") {
        report("registerSection needs a section name and a mount()", new Error(String(name)));
        return;
      }
      registry.set(name, impl);
    },
  };
})();
