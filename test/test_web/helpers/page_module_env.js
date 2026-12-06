// =============================================================================
// test/test_web/helpers/page_module_env.js
//
// Runs a shipped data/*.js page module for real, in a vm context with a
// permissive DOM stub, and hands back the seams a test needs to drive it: the
// section loaders it registered with the bootstrap, and a log of the API calls
// it made.
//
// The DOM stub is deliberately permissive - a page module touches dozens of
// elements at load time and none of that is what these tests are about. What
// it is NOT permissive about is the transport: every PAApi call is recorded and
// answered by a per-test responder, so a test can assert on what the module
// actually asked the controller for. Issue #146.
// =============================================================================

import vm from "node:vm";
import { readFileSync } from "fs";
import { fileURLToPath } from "url";
import { dirname, join } from "path";
import { shippedWords } from "./shipped_words.cjs";

const __dirname = dirname(fileURLToPath(import.meta.url));
const dataDir = join(__dirname, "../../../data");

// Extract PART 1 (reducer) from page_bootstrap.js for test harness use
const bootstrapFile = readFileSync(join(dataDir, "page_bootstrap.js"), "utf-8");
const part2Marker = bootstrapFile.indexOf("// =========================== PART 2");
const bootstrapPart1Src = bootstrapFile.substring(bootstrapFile.indexOf("(() => {"), part2Marker);

// The status stream and the Live Reading every surface reads the droid's state
// from, run for real rather than stubbed: a stub here once answered "no stream,
// nothing cached" to every surface, so no test through this harness could see
// what a surface did with a frame (#419).
const statusStreamSrc = readFileSync(join(dataDir, "status_stream.js"), "utf-8");
const liveReadingSrc = readFileSync(join(dataDir, "live_reading.js"), "utf-8");

// What every surface's document loads after data/web_api.js, as data/index.html
// orders it: the overlay (Escape, the question, the receipt; window.PAOverlay)
// and the Operator Shell, which publishes the act every surface draws its
// buttons with (window.PAUi, #460).
const overlaySrc = readFileSync(join(dataDir, "overlay.js"), "utf-8");
const shellSrc = readFileSync(join(dataDir, "shell.js"), "utf-8");

// The shipped data/ files this harness runs or stands in for itself, ahead of
// any surface: PAApi is a stand-in for web_api.js (the transport, plus the
// shipped words table's lookups from helpers/shipped_words.cjs), PART 1 of
// page_bootstrap.js, the overlay, the status stream, the Live Reading, and
// the Operator Shell's PAUi. A page's data-scripts chain minus these is what
// a caller hands loadPageModule as `chain` and the surface.
export const HARNESS_SCRIPTS = [
  "web_api.js", "page_bootstrap.js", "overlay.js", "status_stream.js", "live_reading.js", "shell.js",
];

// A stub element that answers any property access with something plausible, so
// module-level wiring never crashes on an element this test does not care
// about. Writes are accepted and discarded.
const makeElement = () => {
  const own = {
    dataset: {},
    style: {},
    classList: { add() {}, remove() {}, toggle() {}, contains: () => false },
    textContent: "",
    innerHTML: "",
    value: "",
    checked: false,
    disabled: false,
    hidden: false,
    children: [],
    // Handlers this element registered, so a test can drive a control the way
    // an operator does. Without this, addEventListener falls through to the
    // catch-all below and the handler is unreachable -- a page whose only
    // entry point is a keypress could then only be tested by calling internals
    // the browser never calls.
    __listeners: [],
  };
  return new Proxy(own, {
    get(target, key) {
      if (key in target) return target[key];
      if (key === Symbol.toPrimitive || typeof key === "symbol") return undefined;
      if (key === "addEventListener") {
        return (type, handler) => target.__listeners.push({ type, handler });
      }
      if (key === "removeEventListener") {
        return (type, handler) => {
          const at = target.__listeners.findIndex(
            (l) => l.type === type && l.handler === handler
          );
          if (at >= 0) target.__listeners.splice(at, 1);
        };
      }
      // Any unknown property is treated as a method returning a fresh element,
      // which covers querySelector/closest/appendChild/etc. in one rule.
      return (...args) => (key === "querySelectorAll" ? [] : makeElement(args));
    },
    set(target, key, value) {
      target[key] = value;
      return true;
    },
  });
};

const escapeForTest = (value) =>
  String(value ?? "")
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;");

// The Operator Shell's window.PAUi, from the shipped shell.js run in a context
// of its own. This harness's document is one surface with no shell chrome
// around it, and under the permissive stub every #shell-* lookup would answer:
// run in the surface's own context, the shell would render its rail, load the
// droid's identity and register a section of its own, all of it in the
// request log a test asserts on. So the shell runs beside the surface, the way
// partsGlobals() below runs the parts catalog, and only what it publishes is
// handed over. Its transport never answers and its timers never run.
export const operatorShellUi = () => {
  const never = () => new Promise(() => {});
  const shellWindow = {
    PAApi: { ...shippedWords(), ApiError, request: never, get: never, postForm: never, postJson: never },
    PAUtils: { escapeHtml: escapeForTest, escapeAttr: escapeForTest },
    addEventListener: () => {},
    removeEventListener: () => {},
    location: { origin: "http://device", href: "http://device/", hash: "" },
    localStorage: { getItem: () => null, setItem: () => {}, removeItem: () => {} },
    matchMedia: () => ({ matches: false, addEventListener: () => {}, removeEventListener: () => {} }),
  };
  const noTimer = () => 0;
  const shellContext = {
    window: shellWindow,
    document: {
      readyState: "complete",
      visibilityState: "visible",
      body: makeElement(),
      documentElement: makeElement(),
      getElementById: () => null,
      querySelector: () => null,
      querySelectorAll: () => [],
      createElement: () => makeElement(),
      addEventListener: () => {},
      removeEventListener: () => {},
    },
    console: { log: () => {}, warn: () => {}, error: () => {}, info: () => {} },
    setTimeout: noTimer,
    clearTimeout: () => {},
    setInterval: noTimer,
    clearInterval: () => {},
  };
  Object.assign(shellWindow, { setTimeout: noTimer, clearTimeout: () => {}, setInterval: noTimer, clearInterval: () => {} });
  shellContext.globalThis = shellContext;
  vm.createContext(shellContext);
  for (const [name, src] of [["status_stream.js", statusStreamSrc], ["live_reading.js", liveReadingSrc], ["shell.js", shellSrc]]) {
    vm.runInContext(src, shellContext, { filename: name });
  }
  return shellWindow.PAUi;
};

// The shape data/web_api.js's ApiError carries: a refusal's field, reason,
// accepts and the RC Map entry it echoes are what a page words it from.
class ApiError extends Error {
  constructor(message, {
    kind = "network", status = 0, field = null, reason = null, accepts = null, entry = null,
  } = {}) {
    super(message);
    this.name = "ApiError";
    this.kind = kind;
    this.status = status;
    this.field = field;
    this.reason = reason;
    this.accepts = accepts;
    this.entry = entry;
  }
}

// Loads data/<file> and returns the handles a test drives it through.
//
// respond(path, opts) is the whole transport: return a value to resolve the
// call with (wrapped as { data } unless it already looks like a response), or
// throw to fail it. Every call is appended to `requests` first, so a rejected
// call is still visible to the test.
//
// chain names shipped data/ files the surface's document loads between the Live
// Reading and the surface itself (its data-scripts), run in this same context
// as a browser runs them. A module the page shares a window with - data/outputs.js
// reads the surface registry and the Live Reading from it - is chained rather
// than handed in as an override built in a context of its own, where neither
// exists.
//
// seed sets properties on elements by id before anything loads: a data island
// the page's document carries, such as Wiring's
// <script type="application/json" id="wiring-product-cards">, whose text the
// module parses at load. The permissive stub would answer it with "".
export const loadPageModule = (file, { respond = () => ({}), fetchImpl = null, overrides = {}, chain = [], seed = {} } = {}) => {
  const source = readFileSync(join(dataDir, file), "utf-8");
  const requests = [];
  const fetches = [];
  const sections = new Map();
  const elements = new Map();
  const intervals = [];
  const timeouts = [];
  const cleared = { intervals: [], timeouts: [] };
  const listeners = { window: [], document: [] };

  // Stable per-id elements: a module looks an element up once and holds the
  // reference, so a test must be able to reach the same object afterwards.
  const elementById = (id) => {
    if (!elements.has(id)) elements.set(id, makeElement());
    return elements.get(id);
  };
  for (const [id, props] of Object.entries(seed)) Object.assign(elementById(id), props);

  // Timers are recorded rather than run. A page module installs polling at load
  // time, and a live interval would keep the test process alive; recording also
  // lets a test fire a specific timer and assert on what it did.
  const addTimer = (list, fn, ms) => {
    const id = list.length + 1;
    list.push({ id, fn, ms });
    return id;
  };

  const call = async (method, path, opts = {}) => {
    requests.push({ method, path, opts });
    // When fetchImpl is provided (for transport-level tests like profiler), route
    // PAApi through the mock fetch so calls are recorded in env.fetches and
    // responses/errors are mapped to the real ApiError shape.
    if (fetchImpl) {
      try {
        const response = await context.fetch(path, opts);
        // Mock fetch returns a Response-like object
        if (response && typeof response.ok === "boolean") {
          const payload = response.json ? await response.json() : {};
          if (!response.ok) {
            throw new ApiError(
              payload && typeof payload === "object" ? payload.error : `HTTP ${response.status}`,
              { kind: "http", status: response.status }
            );
          }
          return { data: payload };
        }
      } catch (error) {
        // If it's already an ApiError, re-throw it
        if (error instanceof ApiError) throw error;
        // Network/other errors become network ApiError
        throw new ApiError("Network request failed", { kind: "network" });
      }
    }
    // When fetchImpl is absent, use respond like before
    const result = await respond(path, { ...opts, method });
    return result && typeof result === "object" && "data" in result ? result : { data: result ?? {} };
  };

  const windowMock = {
    PAApi: {
      // The shipped words table's lookups (helpers/shipped_words.cjs).
      ...shippedWords(),
      ApiError,
      // data/web_api.js's own request(): the method is the caller's, as a
      // DELETE is sent (data/seq.js, data/maintenance.js).
      request: (path, opts = {}) => call(opts.method || "GET", path, opts),
      get: (path, opts) => call("GET", path, opts),
      postForm: (path, body, opts) => call("POST", path, { ...opts, body }),
      postJson: (path, body, opts) => call("POST", path, { ...opts, body }),
      messageFor: (error) => error?.message || "Request failed",
      gateControls: () => {},
    },
    PAUtils: {
      showFeedback: () => {},
      // Mirrors data/web_api.js's escaping rather than passing values through.
      // A stub that did not escape would let a module drop its escapeHtml call
      // without any test noticing. web_api.js's own escaping is proven
      // separately in test_pautils_validation.js.
      escapeHtml: escapeForTest,
      escapeAttr: escapeForTest,
      debounce: (fn) => fn,
    },
    PABootstrap: {
      registerSection: (name, load, opts = {}) => sections.set(name, { load, opts }),
      setResourceLabels: () => {},
      declareSections: () => {},
      retryNow: () => {},
      refreshSections: () => {},
      getState: () => ({}),
    },
    setInterval: (fn, ms) => addTimer(intervals, fn, ms),
    clearInterval: (id) => cleared.intervals.push(id),
    setTimeout: (fn, ms) => addTimer(timeouts, fn, ms),
    clearTimeout: (id) => cleared.timeouts.push(id),
    addEventListener: (type, handler) => listeners.window.push({ type, handler }),
    removeEventListener: () => {},
    location: { origin: "http://device", href: "http://device/" },
    localStorage: {
      getItem: () => null,
      setItem: () => {},
      removeItem: () => {},
      clear: () => {},
    },
    // data/firmware.js reads its post-flash note from here at load.
    sessionStorage: {
      getItem: () => null,
      setItem: () => {},
      removeItem: () => {},
      clear: () => {},
    },
    matchMedia: () => ({ matches: false, addEventListener: () => {}, removeEventListener: () => {} }),
    requestAnimationFrame: (fn) => addTimer(timeouts, fn, 0),
    getSelection: () => null,
    PAUi: operatorShellUi(),
    ...overrides,
  };

  const documentMock = {
    readyState: "complete",
    visibilityState: "visible",
    body: makeElement(),
    documentElement: makeElement(),
    currentScript: { dataset: {} },
    getElementById: (id) => elementById(id),
    querySelector: () => makeElement(),
    querySelectorAll: () => [],
    createElement: () => makeElement(),
    // data/component_picker.js draws its product art as SVG.
    createElementNS: () => makeElement(),
    createTextNode: () => makeElement(),
    createDocumentFragment: () => makeElement(),
    addEventListener: (type, handler) => listeners.document.push({ type, handler }),
    removeEventListener: () => {},
  };

  const context = {
    window: windowMock,
    document: documentMock,
    console: { log: () => {}, warn: () => {}, error: () => {}, info: () => {} },
    navigator: { userAgent: "node" },
    setTimeout: windowMock.setTimeout,
    clearTimeout: windowMock.clearTimeout,
    setInterval: windowMock.setInterval,
    clearInterval: windowMock.clearInterval,
    Event: class {},
    CustomEvent: class {},
    AbortController,
    URLSearchParams,
    JSON,
    Math,
    Date,
    Number,
    String,
    Boolean,
    Array,
    Object,
    Set,
    Map,
    Promise,
    Error,
    TypeError,
    RegExp,
    isNaN,
    parseInt,
    parseFloat,
    encodeURIComponent,
    decodeURIComponent,
    // Some modules reach for the platform fetch directly rather than going
    // through PAApi. Record those calls too, so the same test can see them.
    fetch: (url, init) => {
      fetches.push({ url, init });
      if (!fetchImpl) return Promise.reject(new Error("page_module_env: no fetch configured"));
      return Promise.resolve().then(() => fetchImpl(url, init));
    },
  };
  context.globalThis = context;
  // Page modules read globals both as `window.X` and bare `X`, the way a
  // browser resolves them. Mirror the published objects onto the context.
  // A browser resolves every window property as a bare global, so what a test
  // hands in as an override (a FileReader, a published module) is mirrored the
  // same way the built-in objects are.
  for (const key of ["PAApi", "PAUtils", "PABootstrap", "PAUi", "sessionStorage", ...Object.keys(overrides)]) {
    context[key] = windowMock[key];
  }

  // Load PART 1 of page_bootstrap.js first to populate window.PageBootstrap
  vm.runInNewContext(bootstrapPart1Src, context);
  vm.runInNewContext(overlaySrc, context, { filename: "overlay.js" });
  context.PAOverlay = windowMock.PAOverlay;
  // Then the chain every document loads ahead of a surface: the stream (unless
  // a test hands in its own) and the Live Reading, started the way the
  // Operator Shell starts it. This context has no EventSource, so the Live
  // Reading runs its one fallback poll, recorded like every other timer.
  if (!overrides.PAStatusStream) vm.runInNewContext(statusStreamSrc, context, { filename: "status_stream.js" });
  context.PAStatusStream = windowMock.PAStatusStream;
  vm.runInNewContext(liveReadingSrc, context, { filename: "live_reading.js" });
  context.PALiveReading = windowMock.PALiveReading;
  windowMock.PALiveReading.start();
  // A browser's window is the global: what a chained script publishes on
  // window is a bare name to every script after it (data/parts.js reads
  // PAParts bare).
  const publishBare = () => {
    for (const key of Object.keys(windowMock)) {
      if (!(key in context)) context[key] = windowMock[key];
    }
  };
  chain.forEach((name) => {
    vm.runInNewContext(readFileSync(join(dataDir, name), "utf-8"), context, { filename: name });
    publishBare();
  });
  // Then load the page module itself
  vm.runInNewContext(source, context, { filename: file });

  // Lets a module's own async load settle. Page modules kick work off at load
  // time and nothing here is fake-timed, so a test has to yield before it can
  // assert on the result.
  const settle = async (turns = 3) => {
    for (let i = 0; i < turns; i += 1) {
      await new Promise((resolve) => setImmediate(resolve));
    }
  };

  return {
    window: windowMock,
    document: documentMock,
    requests,
    fetches,
    intervals,
    timeouts,
    cleared,
    settle,
    element: elementById,
    // Fires a recorded timer callback the way the browser eventually would.
    fireTimeout: (id) => timeouts.find((t) => t.id === id)?.fn(),
    fireInterval: (id) => intervals.find((t) => t.id === id)?.fn(),
    // Delivers a window/document event to the handlers the module registered.
    emit: (target, type, event = {}) => {
      const matching = listeners[target].filter((l) => l.type === type);
      if (matching.length === 0) {
        throw new Error(`page_module_env: ${file} registered no ${target} "${type}" listener`);
      }
      matching.forEach(({ handler }) => handler(event));
    },
    sectionNames: () => [...sections.keys()],
    // Runs a registered section loader the way the bootstrap would.
    runSection: (name, opts = {}) => {
      const entry = sections.get(name);
      if (!entry) throw new Error(`page_module_env: ${file} registered no "${name}" section`);
      return entry.load(opts);
    },
    sectionOptions: (name) => sections.get(name)?.opts ?? null,
    // Delivers an event to the handlers an ELEMENT registered, the way a real
    // interaction would. Throws when nothing is listening, so a test cannot
    // silently assert on a control that was never wired.
    emitOn: (id, type, event = {}) => {
      const el = elementById(id);
      const matching = el.__listeners.filter((l) => l.type === type);
      if (matching.length === 0) {
        throw new Error(`page_module_env: #${id} in ${file} registered no "${type}" listener`);
      }
      matching.forEach(({ handler }) => handler(event));
    },
    pathsRequested: () => requests.map((r) => r.path),
    // A status frame reaching the page the way the Operator Shell's read hands
    // one over: through the real stream, into the real Live Reading.
    pushStatus: (frame) => windowMock.PAStatusStream.seed(frame),
  };
};

export { ApiError };

// The shipped parts catalog and the shared mapping module, in the order
// data/servo.html loads them before a surface that reads them - Servos names
// each Output's Parts and moves a Part through PAParts. Chained, not handed in
// as overrides: PAParts asks its move question through the page's own
// window.PAOverlay and window.PAUi (#456, #460), which a context of its own
// does not have.
export const PARTS_CHAIN = ["droid_parts.js", "droid_part_kind.js", "outputs.js", "parts_mapping.js"];

// The same catalog evaluated on its own, for a test that only reads it.
export const partsGlobals = () => {
  const context = { window: {}, console };
  for (const file of ["droid_parts.js", "droid_part_kind.js", "parts_mapping.js"]) {
    vm.runInNewContext(readFileSync(join(dataDir, file), "utf-8"), context, { filename: file });
  }
  const { DroidParts, DroidPartKind, PAParts } = context.window;
  return { DroidParts, DroidPartKind, PAParts };
};
