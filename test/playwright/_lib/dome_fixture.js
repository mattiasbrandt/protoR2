// A body page and a dome on two origins, inside one browser context, for the
// dome sections the body's pages load from the dome (#658, data/dome_loader.js).
// Nothing reaches a droid.
//
//   body  http://body.fixture   data/ as the fixture server would serve it,
//                               plus /dome-fixture.html, a bare page with two
//                               mount points that loads status_stream.js and
//                               the loader (?loader=0: without it). The body's status is handed in
//                               with PAStatusStream.seed(): the page never
//                               opens the body's own stream.
//   dome  http://<DOME_IP>      GET /api/identity, /api/events and /body/...,
//                               answered with Access-Control-Allow-Origin as
//                               the dome answers the linked body. /body/shared/
//                               is astropixels/web/shared/, /body/<name>.js is
//                               a fixture section when one is given, else
//                               astropixels/web/body/<name>.js.
//
// /surface-fixture.html?page=<name> is the body surface data/<name>.html: its
// markup, its data-scripts in order, without the Operator Shell itself.
//
// In the page: window.__fx.started counts the timers and listeners the page's
// scripts started, window.__fx.streams lists every EventSource the page opened
// ({ url, closed }), window.__fx.setHidden(bool) hides or shows the tab, and
// window.__fx.addSurface()/showSurface() leave and return to a surface the way
// the Operator Shell does.
// A fixture section records its mounts and unmounts in window.__fx.log.
const fs = require('node:fs');
const path = require('node:path');

const ROOT = path.resolve(__dirname, '..', '..', '..');
const BODY = 'http://body.fixture';
const DOME_IP = '10.0.0.50';
const DOME = `http://${DOME_IP}`;

const page = (withLoader) => `<!doctype html><html lang="en"><head><meta charset="utf-8">
<link rel="stylesheet" href="/style.css"></head>
<body data-page="a"><main class="page" data-surface="a"><section id="m1" class="card"></section><section id="m2" class="card"></section></main>
<script src="/status_stream.js"></script>${withLoader ? '<script src="/dome_loader.js"></script>' : ''}</body></html>`;

// A body surface as the shell would put it on screen: data/<name>.html's body,
// its own inline scripts dropped (the shell never runs them), and each of its
// data-scripts but the shell's own, in order, inside the shell's
// #shell-content > .surface. Stand-ins for the shell's own: PASurface.poll()
// (data/page_bootstrap.js), which never polls, and PAUi's act labels
// (data/shell.js), which data/overlay.js's question uses.
const surface = (name) => {
  const html = fs.readFileSync(path.join(ROOT, 'data', `${name}.html`), 'utf8');
  const scripts = (html.match(/data-scripts="([^"]*)"/) || [, ''])[1].split(',').filter((src) => src && src !== '/shell.js');
  const body = html.slice(html.indexOf('>', html.indexOf('<body')) + 1, html.lastIndexOf('</body>')).replace(/<script[\s\S]*?<\/script>/g, '');
  return `<!doctype html><html lang="en"><head><meta charset="utf-8"><link rel="stylesheet" href="/style.css"></head>
<body data-page="${name}"><div id="shell-content"><main class="page surface" data-surface="${name}">${body}</main></div>
<script>window.PASurface = { poll: () => ({ start() {}, stop() {}, cancelRetry() {} }) };
window.PAUi = { setAct: (button, label) => { button.textContent = label; }, actFace: (icon, label) => label };</script>
${scripts.map((src) => `<script src="${src}"></script>`).join('')}</body></html>`;
};

// What the page needs before any script: a visibility it can be told, and a
// record of every EventSource opened and closed.
const INIT = () => {
  let hidden = false;
  Object.defineProperty(document, 'visibilityState', { get: () => (hidden ? 'hidden' : 'visible') });
  // What the page's scripts start while they load: timers and listeners.
  const started = { timers: 0, listeners: 0 };
  const nativeTimeout = window.setTimeout;
  const nativeInterval = window.setInterval;
  window.setTimeout = (...args) => { started.timers++; return nativeTimeout(...args); };
  window.setInterval = (...args) => { started.timers++; return nativeInterval(...args); };
  for (const target of [window, document]) {
    const add = target.addEventListener.bind(target);
    target.addEventListener = (...args) => { started.listeners++; return add(...args); };
  }
  const streams = [];
  const Native = window.EventSource;
  window.EventSource = class extends Native {
    constructor(url, init) {
      super(url, init);
      this.__entry = { url: String(url), closed: false };
      streams.push(this.__entry);
    }
    close() {
      this.__entry.closed = true;
      super.close();
    }
  };
  window.__fx = {
    started,
    streams,
    log: [],
    setHidden(value) {
      hidden = value;
      document.dispatchEvent(new Event('visibilitychange'));
    },
    // The Operator Shell's surface change (data/shell.js mount()): the surface
    // on screen is taken out of the document and kept, then the next one's
    // name goes on <body data-page> and its kept node goes back in. null is a
    // surface with no mount at all.
    surfaces: new Map(),
    addSurface(name, ids) {
      const main = document.createElement('main');
      main.className = 'page';
      main.dataset.surface = name;
      ids.forEach((id) => {
        const section = document.createElement('section');
        section.id = id;
        section.className = 'card';
        main.append(section);
      });
      window.__fx.surfaces.set(name, main);
    },
    showSurface(name) {
      const shown = document.querySelector('main[data-surface]');
      if (shown) {
        window.__fx.surfaces.set(shown.dataset.surface, shown);
        shown.remove();
      }
      document.body.dataset.page = name || 'elsewhere';
      const next = name ? window.__fx.surfaces.get(name) : null;
      if (next) document.body.prepend(next);
    },
  };
};

// A section that records its life and, when told, holds the dome's stream.
const fixtureSection = (name, { subscribe = false } = {}) => `(() => {
  window.PADome.registerSection(${JSON.stringify(name)}, {
    mount(el, ctx) {
      el.textContent = 'section ' + ${JSON.stringify(name)};
      const entry = { name: ${JSON.stringify(name)}, el: el.id, base: ctx.base, version: ctx.identity.version,
        events: [] };
      window.__fx.log.push({ what: 'mount', name: entry.name, el: el.id, base: ctx.base });
      if (${subscribe}) {
        el.__unsubscribe = ctx.events.subscribe('status', (type, payload) => {
          window.__fx.log.push({ what: type, name: entry.name, el: el.id });
        });
      }
      ctx.onDomeLost(() => window.__fx.log.push({ what: 'lost', name: entry.name, el: el.id }));
    },
    unmount(el) {
      if (el.__unsubscribe) el.__unsubscribe();
      window.__fx.log.push({ what: 'unmount', name: ${JSON.stringify(name)}, el: el.id });
    },
  });
})();`;

// The dome's GET /api/status, in part (docs/astropixels-api.md "Status").
const DOME_STATUS = {
  firmware: 'protor2astropixels', firmwareVersion: 'v1.12.0+feat', heapFree: 81920, heapMin: 70000,
  heapLargestBlock: 40960, update: { state: 'proven', previousVersion: '', canGoBack: false },
  wifi: { mode: 'station', ssid: 'HomeNetwork', ip: DOME_IP, apPasswordIsDefault: false },
  link: { transport: 'uart' },
};

const IDENTITY = {
  board: 'astropixels', firmware: 'protor2astropixels', version: 'v1.12.0+feat', provides: ['panels', 'holos', 'lights'],
  shared: ['dome_words.js', 'dome_api.js'],
};

// The body's GET /api/wifi (formatWifiJson(), src/web/api_status_serializers.cpp).
const BODY_WIFI = {
  apSsid: 'protoR2', apIp: '192.168.4.1', staEnabled: true, staConnected: true, staIp: '10.0.0.22',
  staSsid: 'HomeNetwork', wifiRssi: -60, networkRecovery: false,
};
const BODY_SECRET = 'not-for-the-page';

// A dome_link block of the body's /api/status.
const link = (fields = {}) => ({
  state: 'connected', transport: 'uart', firmware: 'protor2astropixels', serves_sections: true,
  version: 'v1.12.0', wifi: 'ok', address: DOME_IP, address_age_ms: 100, wifiShare: 'idle', wifi_share_age_ms: 0,
  ...fields,
});

const TYPES = { '.html': 'text/html', '.css': 'text/css', '.js': 'application/javascript' };

// Installs both origins on context. Returns the dome's controls: what it
// answers (dome.identity, dome.identityHang, dome.eventsStatus, dome.sections,
// dome.extraShared; the body's dome.bodyWifi, dome.shareAnswer and
// dome.shareHang) and what it
// was asked (dome.requests, every request's URL on any host but the body's;
// dome.bodyRequests, the body API requests).
const installDomeFixture = async (context) => {
  const dome = {
    identity: { ...IDENTITY },
    identityHang: false,
    eventsStatus: 200,
    sections: {},
    extraShared: {},
    requests: [],
    hosts: new Set(),
    // The body's own answers: GET /api/wifi, POST /api/dome/wifi-share, and
    // every body API request the page made ("GET /api/wifi").
    bodyWifi: { ...BODY_WIFI },
    shareAnswer: { status: 200, body: { ok: true } },
    shareHang: false,
    bodyRequests: [],
    // The dome's GET /api/status and its event stream's status event; the
    // answer to POST /upload/firmware, and the uploads it took.
    status: JSON.parse(JSON.stringify(DOME_STATUS)),
    uploadAnswer: { status: 200, body: { ok: true, result: 'ok' } },
    uploads: [],
    // A promise the dome's upload answer waits on, when set.
    uploadGate: null,
  };
  context.on('request', (request) => {
    const url = new URL(request.url());
    if (url.origin !== BODY) {
      dome.requests.push(request.url());
      dome.hosts.add(url.origin);
    }
  });
  const cors = { 'Access-Control-Allow-Origin': BODY, Vary: 'Origin' };
  await context.route(`${BODY}/**`, async (route) => {
    const url = new URL(route.request().url());
    if (url.pathname === '/surface-fixture.html') {
      return route.fulfill({ status: 200, contentType: 'text/html', body: surface(url.searchParams.get('page')) });
    }
    if (url.pathname === '/dome-fixture.html') {
      return route.fulfill({ status: 200, contentType: 'text/html', body: page(url.searchParams.get('loader') !== '0') });
    }
    if (url.pathname.startsWith('/upload/')) {
      dome.bodyRequests.push(`${route.request().method()} ${url.pathname}`);
      return route.fulfill({ status: 200, contentType: 'application/json', body: '{"ok":true}' });
    }
    if (url.pathname.startsWith('/api/')) {
      dome.bodyRequests.push(`${route.request().method()} ${url.pathname}`);
      if (url.pathname === '/api/wifi') {
        return route.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify(dome.bodyWifi) });
      }
      if (url.pathname === '/api/dome/wifi-share' && route.request().method() === 'POST') {
        if (dome.shareHang) return undefined;  // never answered: the page's own clock decides
        const { status, body } = dome.shareAnswer;
        return route.fulfill({ status, contentType: 'application/json', body: JSON.stringify(body) });
      }
      // A route that would hold a credential, were one ever read: nothing the
      // page does may ask it.
      if (url.pathname === '/api/config') {
        return route.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify({ wifi: { staPassword: BODY_SECRET } }) });
      }
      return route.fulfill({ status: 404, contentType: 'application/json', body: '{"ok":false}' });
    }
    const file = path.join(ROOT, 'data', url.pathname.slice(1));
    if (!fs.existsSync(file)) return route.fulfill({ status: 404, body: '' });
    return route.fulfill({ status: 200, contentType: TYPES[path.extname(file)] || 'text/plain', body: fs.readFileSync(file) });
  });
  await context.route(`${DOME}/**`, async (route) => {
    const url = new URL(route.request().url());
    const json = (status, body) => route.fulfill({ status, headers: cors, contentType: 'application/json', body: JSON.stringify(body) });
    if (url.pathname === '/api/status') return json(200, dome.status);
    if (url.pathname === '/upload/firmware' && route.request().method() === 'POST') {
      dome.uploads.push({ origin: route.request().headers().origin || '', bytes: (route.request().postDataBuffer() || Buffer.alloc(0)).length });
      if (dome.uploadGate) await dome.uploadGate;
      return json(dome.uploadAnswer.status, dome.uploadAnswer.body);
    }
    if (url.pathname === '/api/identity') {
      if (dome.identityHang) return undefined;  // never answered: the loader's own clock decides
      return json(200, dome.identity);
    }
    if (url.pathname === '/api/events') {
      if (dome.eventsStatus !== 200) return json(dome.eventsStatus, { ok: false, recognized: true, result: 'busy' });
      // A long retry, so an ended body is not re-asked during the check.
      const body = `retry: 600000\n\nevent: status\ndata: ${JSON.stringify(dome.status)}\n\n`;
      return route.fulfill({ status: 200, headers: { ...cors, 'Cache-Control': 'no-cache' }, contentType: 'text/event-stream', body });
    }
    const js = (text) => route.fulfill({ status: 200, headers: cors, contentType: 'application/javascript', body: text });
    if (url.pathname.startsWith('/body/shared/')) {
      const name = url.pathname.slice('/body/shared/'.length);
      if (dome.extraShared[name] !== undefined) return js(dome.extraShared[name]);
      const file = path.join(ROOT, 'astropixels', 'web', 'shared', name);
      if (fs.existsSync(file)) return js(fs.readFileSync(file, 'utf8'));
    } else if (url.pathname.startsWith('/body/')) {
      const name = url.pathname.slice('/body/'.length).replace(/\.js$/, '');
      if (dome.sections[name] !== undefined) return js(dome.sections[name]);
      const file = path.join(ROOT, 'astropixels', 'web', 'body', `${name}.js`);
      if (fs.existsSync(file)) return js(fs.readFileSync(file, 'utf8'));
    }
    return json(404, { ok: false, recognized: false, result: 'unknown' });
  });
  return dome;
};

// A fresh page on the body's fixture page.
// withLoader false serves the same page without data/dome_loader.js.
const openBodyPage = async (context, { withLoader = true } = {}) => {
  const tab = await context.newPage();
  tab.__errors = [];
  tab.on('pageerror', (error) => tab.__errors.push(String(error)));
  await tab.addInitScript(INIT);
  await tab.goto(`${BODY}/dome-fixture.html${withLoader ? '' : '?loader=0'}`);
  return tab;
};

// A fresh page on a body surface (surface() above).
const openSurface = async (context, name) => {
  const tab = await context.newPage();
  tab.__errors = [];
  tab.on('pageerror', (error) => tab.__errors.push(String(error)));
  await tab.addInitScript(INIT);
  await tab.goto(`${BODY}/surface-fixture.html?page=${name}`);
  return tab;
};

// The body's status, handed to the page as the shell's one read would be.
// fields, when given, join it (the body's own firmwareVersion, say).
const seedStatus = (page, domeLink, fields = {}) =>
  page.evaluate(([dl, extra]) => {
    const status = { firmwareVersion: 'v1.12.0', estop: false, ...extra };
    if (dl !== null) status.dome_link = dl;
    window.PAStatusStream.seed(status);
  }, [domeLink === undefined ? null : domeLink, fields]);

// A firmware image's first bytes, as data/update_flow.js readIdentity() reads
// them (include/image_identity.h): the image magic, the app description's
// magic, and "PA-FW:" <name> NUL <version> NUL.
const firmwareImage = (name, version) => {
  const bytes = Buffer.alloc(4096, 0);
  bytes[0] = 0xe9;
  bytes.writeUInt32LE(0xabcd5432, 32);
  Buffer.from(`PA-FW:${name}\0${version}\0`, 'latin1').copy(bytes, 32 + 256);
  return { name: 'firmware.bin', mimeType: 'application/octet-stream', buffer: bytes };
};

const mountText = (page, id) => page.evaluate((el) => {
  const node = document.getElementById(el);
  return node.hidden ? '' : node.textContent.trim();
}, id);

module.exports = {
  BODY, DOME, DOME_IP, IDENTITY, DOME_STATUS, BODY_WIFI, BODY_SECRET, link, fixtureSection, installDomeFixture, openBodyPage,
  openSurface, seedStatus, mountText, firmwareImage,
};
