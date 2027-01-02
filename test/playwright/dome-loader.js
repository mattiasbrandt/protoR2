// The body's loader for the dome's sections (data/dome_loader.js, #658),
// offline: a body page and a dome on two origins (_lib/dome_fixture.js), at
// desktop width. Nothing reaches a droid.
//
// WHAT IT PROVES.
//   a  With today's status (no dome_link), disabled, not_seen, a bare
//      heartbeat, or a lost bare heartbeat, every mount is empty and the page
//      asks no other host anything.
//   z  Loaded and never mounted, the loader asks nothing, starts no timer,
//      adds no listener and opens no stream: the page is as without it.
//   b  Each line of the loader's table shows, and nothing is sent to the dome
//      while a line shows (Starting and the not-on-this-network lines ask only
//      the identity); heard over WiFi, the off-network line says so, and the
//      body moving to the slip ring changes the words and asks nothing.
//   c  A mount with needs "panels" shows the cannot-set-up line when the
//      identity lacks it, or is not a protoR2astropixels dome; a mount without
//      needs then shows nothing.
//   d  The shared modules load in the identity's `shared` order, and a module
//      added to that list loads with no change to the loader.
//   e  Two mounts of one section load dome_words.js, dome_api.js and the
//      section once each.
//   f  Every module URL carries the identity's version, encoded.
//   g  When dome_link goes lost, the section's unmount() runs and the line
//      replaces it; when it is heard again and the identity answers, it mounts
//      again. Off this network, the identity is asked again every 10 s.
//   h  Two sections share one dome stream, which closes when the last one
//      leaves and when the tab is hidden, and opens again when it is shown; a
//      refused stream reaches both as busy.
//   i  Races: the address changes while the identity is on its way (only the
//      new address's dome is mounted); the link goes lost while a module
//      loads (nothing mounts); a mount taken out of the page is dropped.
//   j  The Operator Shell's surface change: a mount whose surface was left is
//      parked - its section unmounted, its stream gone, nothing asked of the
//      dome for it - and comes back to the situation of that moment at once:
//      after the link changed while away, with a stream open, and while a
//      module was loading. Two surfaces with mounts both work.
//   k  The same dome, still connected at the same address, with a new
//      version (an update over WiFi): a new identity, the section mounted
//      again from URLs with the new version; a version briefly absent takes
//      nothing down.
//   i2 A section the dome does not serve, or one that loads and never
//      registers, shows the cannot-set-up line on its own mount only; the
//      section beside it stays up.
//   s1 The WiFi share button is on the line in the three not-on-this-network
//      states on the slip ring, only on a mount made with offerWifiShare; never
//      while the link is on WiFi, and it goes when the link moves there.
//   s2 It names the body's network from the body's GET /api/wifi (its station
//      name, or its own access point's), and the page asks no route that holds
//      a password and holds none.
//   s3 A press posts POST /api/dome/wifi-share to the body, and nothing to the
//      dome; the button is the same node, still focused, across status frames.
//   s4 sent, ok and bad show their lines for a press made on this page, an old
//      outcome never does, a refusal shows the body's own reason with the
//      button back, and a share with no answer for 30 s says so.
//   s5 "is joining" ends when the line it stands under changes - ok, then
//      Cannot join WiFi; ok, then Starting and back to Hosting - and 60 s after
//      it came at the latest: the fresh line stands alone with its button.
//   s6 A press the body never answers gives up after 5 s with the button back.
//   c1 The Maintenance surface mounts the Dome Controller card: its heading,
//      Answering, the dome's address, version, heapFree and heapLargestBlock
//      with the body's names; with no dome serving sections, no card at all.
//   c2 The default-password line shows while the dome's status says
//      apPasswordIsDefault, and goes when it turns false.
//   c3 The reachable card offers the WiFi share only while the dome's
//      wifi.ssid differs from the body's network, and never over WiFi.
//   f1 The Firmware surface mounts the Dome Controller section: its version,
//      and an upload of a protoR2astropixels image to the dome's address that
//      goes on while the link drops and the section is taken down, refuses the
//      body's own upload meanwhile, and reaches the builder from the new
//      firmware's section after the restart.
//   f2 The version notice shows when the dome's and the body's release parts
//      differ, either way round, and not when they match or a side is a local
//      build.
//   f3 The body's own firmware upload still works beside the section.
//   f4 No script on any of these pages posts to /api/cmd, on either host.
//   f5 A finished upload's outcome stays in the page view that ran it, across
//      a visit to another page; left from an earlier page view, it is shown
//      once and gone at the next reload.
//   f6 Back on another version than the uploaded one is a failure that says
//      so; back on the uploaded one while the dome still proves it says
//      "being proven", and "kept" only once it is.
//   c4 The card's fallback poll asks nothing while the tab is hidden, and
//      stops once the stream gives a status again.
//
// RUN:
//   NODE_PATH=$HOME/.npm/_npx/e41f203b7505f1fb/node_modules HEADLESS=true \
//     node test/playwright/dome-loader.js
const { chromium } = require('playwright');
const {
  DOME, DOME_IP, IDENTITY, DOME_STATUS, BODY_WIFI, BODY_SECRET, link, openSurface, firmwareImage, fixtureSection, installDomeFixture, openBodyPage, seedStatus, mountText,
} = require('./_lib/dome_fixture');

const HEADLESS = process.env.HEADLESS === 'true';
const rows = [];
const add = (id, what, ok, detail) => rows.push({ id, what, verdict: ok ? 'PASS' : 'FAIL', detail });
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

const mount = (page, id, options) =>
  page.evaluate(([el, opts]) => window.PADome.mountSection(document.getElementById(el), opts), [id, options]);

// Waits until the mount's text satisfies want, or the time is up; the text.
const waitText = async (page, id, want, timeoutMs = 4000) => {
  const until = Date.now() + timeoutMs;
  let text = await mountText(page, id).catch(() => '');
  while (!want(text) && Date.now() < until) {
    await sleep(50);
    text = await mountText(page, id).catch(() => '');
  }
  return text;
};

const log = (page) => page.evaluate(() => window.__fx.log.slice());
const streams = (page) => page.evaluate(() => window.__fx.streams.map((s) => ({ ...s })));

(async () => {
  const browser = await chromium.launch({ headless: HEADLESS });
  try {
    const context = await browser.newContext({ viewport: { width: 1440, height: 900 } });
    const dome = await installDomeFixture(context);
    const reset = () => {
      dome.identity = { ...IDENTITY };
      dome.identityHang = false;
      dome.eventsStatus = 200;
      dome.sections = { probe: fixtureSection('probe'), panels: fixtureSection('panels') };
      dome.extraShared = {};
      dome.requests.length = 0;
      dome.hosts.clear();
      dome.bodyWifi = { ...BODY_WIFI };
      dome.shareAnswer = { status: 200, body: { ok: true } };
      dome.shareHang = false;
      dome.bodyRequests.length = 0;
      dome.status = JSON.parse(JSON.stringify(DOME_STATUS));
      dome.uploadAnswer = { status: 200, body: { ok: true, result: 'ok' } };
      dome.uploads.length = 0;
      dome.uploadGate = null;
    };
    // Every request to /api/cmd, on either host, in the whole run (f4).
    const cmdPosts = [];
    context.on('request', (request) => {
      if (new URL(request.url()).pathname === '/api/cmd') cmdPosts.push(`${request.method()} ${request.url()}`);
    });

    // z
    {
      reset();
      const counts = [];
      for (const withLoader of [false, true]) {
        const page = await openBodyPage(context, { withLoader });
        await seedStatus(page, link());
        await sleep(300);
        counts.push(await page.evaluate(() => ({ ...window.__fx.started, streams: window.__fx.streams.length,
          loaded: typeof window.PADome === 'object' })));
        await page.close();
      }
      const [without, withIt] = counts;
      add('z', 'loaded, never mounted: no request, no timer, no listener, no stream',
        withIt.loaded && withIt.timers === without.timers && withIt.listeners === without.listeners &&
          withIt.streams === 0 && dome.requests.length === 0,
        `timers ${without.timers}/${withIt.timers}, listeners ${without.listeners}/${withIt.listeners} (without/with), ${withIt.streams} stream(s), ${dome.requests.length} request(s) off the body`);
    }

    // a
    {
      reset();
      const page = await openBodyPage(context);
      const loaded = await page.evaluate(() => typeof window.PADome === 'object');
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await mount(page, 'm2', { section: 'panels', needs: 'panels' }).catch(() => {});
      const cases = [
        ['today', undefined],
        ['disabled', { state: 'disabled', transport: 'none', serves_sections: false, address: '' }],
        ['not_seen', { state: 'not_seen', transport: 'none', serves_sections: false, address: '' }],
        ['bare heartbeat', link({ firmware: 'unknown', serves_sections: false, address: '' })],
        ['lost bare heartbeat', link({ state: 'lost', firmware: 'unknown', serves_sections: false })],
      ];
      const shown = [];
      for (const [name, dl] of cases) {
        await seedStatus(page, dl);
        await sleep(300);
        const t1 = await mountText(page, 'm1');
        const t2 = await mountText(page, 'm2');
        if (t1 || t2) shown.push(`${name}: "${t1}" "${t2}"`);
      }
      add('a', 'today\'s status or a bare heartbeat: every mount empty, no request to another host',
        loaded && shown.length === 0 && dome.requests.length === 0 && page.__errors.length === 0,
        !loaded ? 'PADome not loaded' : `${shown.join('; ') || 'all empty'}; ${dome.requests.length} request(s) off the body${page.__errors.length ? `; ${page.__errors[0]}` : ''}`);
      await page.close();
    }

    // b
    {
      const lines = [
        ['auth', link({ wifi: 'auth', address: '' }), 'Cannot join WiFi: wrong password'],
        ['nf', link({ wifi: 'nf', address: '' }), 'Cannot join WiFi: network not found'],
        ['noip', link({ wifi: 'noip', address: '' }), 'Cannot join WiFi: no address from the network'],
        ['err', link({ wifi: 'err', address: '' }), 'Cannot join WiFi'],
        ['ap', link({ wifi: 'ap', address: '192.168.4.1' }), 'Hosting its own network'],
        ['rec', link({ wifi: 'rec', address: '' }), 'Hosting its own network'],
        ['lost', link({ state: 'lost', serves_sections: false }), 'Not heard'],
      ];
      const bad = [];
      for (const [name, dl, want] of lines) {
        reset();
        const page = await openBodyPage(context);
        await mount(page, 'm1', { section: 'probe' }).catch(() => {});
        await seedStatus(page, dl);
        const text = await waitText(page, 'm1', (t) => t.startsWith(want), 1500);
        if (!text.startsWith(want) || dome.requests.length !== 0) bad.push(`${name}: "${text}", ${dome.requests.length} request(s)`);
        if (name === 'ap' && !text.includes('Join AstroPixels to set its WiFi.')) bad.push('ap: no join sentence');
        if (name === 'err' && text !== 'Cannot join WiFi') bad.push(`err: "${text}"`);
        await page.close();
      }
      // Starting, then the not-on-this-network line once 2000 ms pass unanswered.
      reset();
      dome.identityHang = true;
      const page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link());
      const starting = await waitText(page, 'm1', (t) => t === 'Starting', 1000);
      const off = await waitText(page, 'm1', (t) => t.startsWith('On the slip ring, not on this network'), 3500);
      const asked = dome.requests.filter((u) => !u.endsWith('/api/identity'));
      if (starting !== 'Starting') bad.push(`starting: "${starting}"`);
      if (!off.startsWith('On the slip ring, not on this network') || !off.includes('Its setup needs the dome and this computer on the same network.')) bad.push(`off network: "${off}"`);
      if (asked.length) bad.push(`asked ${asked.join(', ')}`);
      await page.close();
      // Heard over WiFi: the same line without the slip ring; moving to the
      // slip ring changes the words and asks nothing more.
      reset();
      dome.identityHang = true;
      const wifiPage = await openBodyPage(context);
      await mount(wifiPage, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(wifiPage, link({ transport: 'wifi' }));
      const overWifi = await waitText(wifiPage, 'm1', (t) => t.startsWith('Not on this network'), 3500);
      const asks = dome.requests.length;
      await seedStatus(wifiPage, link({ transport: 'uart' }));
      const overUart = await waitText(wifiPage, 'm1', (t) => t.startsWith('On the slip ring'), 1000);
      if (overWifi !== 'Not on this network. Its setup needs the dome and this computer on the same network.') bad.push(`wifi: "${overWifi}"`);
      if (!overUart.startsWith('On the slip ring, not on this network') || dome.requests.length !== asks) bad.push(`back on uart: "${overUart}", ${dome.requests.length - asks} more request(s)`);
      await wifiPage.close();
      add('b', 'each state of the table shows its line; nothing but the identity is sent to the dome',
        bad.length === 0, bad.join('; ') || `${lines.length + 3} lines shown`);
    }

    // c
    {
      const bad = [];
      for (const [name, identity] of [
        ['provides lacks panels', { ...IDENTITY, provides: ['holos'] }],
        ['not a protoR2astropixels dome', { ...IDENTITY, board: 'other' }],
      ]) {
        reset();
        dome.identity = identity;
        const page = await openBodyPage(context);
        await mount(page, 'm1', { section: 'probe' }).catch(() => {});
        await mount(page, 'm2', { section: 'panels', needs: 'panels' }).catch(() => {});
        await seedStatus(page, link());
        const t2 = await waitText(page, 'm2', (t) => t.startsWith('The Dome Controller runs'), 3000);
        await sleep(300);
        const t1 = await mountText(page, 'm1');
        if (t2 !== 'The Dome Controller runs firmware that this page cannot set up.') bad.push(`${name}: needs mount "${t2}"`);
        const wantM1 = name === 'provides lacks panels' ? 'section probe' : '';
        if (t1 !== wantM1) bad.push(`${name}: mount without needs "${t1}"`);
        if (dome.requests.some((u) => u.includes('/body/panels.js'))) bad.push(`${name}: loaded panels.js`);
        await page.close();
      }
      add('c', 'needs not in provides: cannot-set-up line; a mount without needs shows nothing beyond its own section',
        bad.length === 0, bad.join('; ') || 'both cases');
    }

    // d, e, f
    {
      reset();
      dome.identity = { ...IDENTITY, shared: ['dome_words.js', 'extra_mod.js', 'dome_api.js'] };
      dome.extraShared['extra_mod.js'] = 'window.__fx.log.push({ what: "extra", words: !!window.PADomeWords, api: !!window.PADomeApi });';
      const page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await mount(page, 'm2', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link());
      await waitText(page, 'm2', (t) => t === 'section probe', 4000);
      await sleep(200);
      const modules = dome.requests.filter((u) => u.includes('/body/'));
      const names = modules.map((u) => new URL(u).pathname);
      const wantOrder = ['/body/shared/dome_words.js', '/body/shared/extra_mod.js', '/body/shared/dome_api.js', '/body/probe.js'];
      const extra = (await log(page)).find((e) => e.what === 'extra');
      add('d', 'shared modules load in the identity\'s order; a module added to the list loads with no loader change',
        JSON.stringify(names) === JSON.stringify(wantOrder) && extra && extra.words && !extra.api,
        `${names.join(' > ')}; extra ran ${extra ? `after words ${extra.words}, before api ${!extra.api}` : 'never'}`);
      const texts = [await mountText(page, 'm1'), await mountText(page, 'm2')];
      add('e', 'two mounts load dome_words.js, dome_api.js and a shared section once each',
        names.length === new Set(names).size && texts.every((t) => t === 'section probe'),
        `${modules.length} module request(s) for ${new Set(names).size} modules; mounts "${texts.join('", "')}"`);
      const version = encodeURIComponent(IDENTITY.version);
      add('f', 'every module URL carries the identity version',
        modules.length > 0 && modules.every((u) => new URL(u).search === `?v=${version}`),
        modules.map((u) => new URL(u).search).join(' '));
      await page.close();
    }

    // g
    {
      reset();
      const page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link());
      const first = await waitText(page, 'm1', (t) => t === 'section probe');
      await seedStatus(page, link({ state: 'lost', serves_sections: false }));
      const lost = await waitText(page, 'm1', (t) => t === 'Not heard');
      const afterLost = await log(page);
      await seedStatus(page, link());
      const again = await waitText(page, 'm1', (t) => t === 'section probe');
      const events = (await log(page)).map((e) => e.what);
      const okLost = afterLost.some((e) => e.what === 'unmount') && afterLost.some((e) => e.what === 'lost');
      // Off this network: the identity is asked again within 10 s.
      dome.identityHang = true;
      await seedStatus(page, link({ address: '10.0.0.51' }));
      const off = await waitText(page, 'm1', (t) => t.startsWith('On the slip ring'), 3500);
      // A tick that changes only the address's age changes nothing, and asks nothing.
      dome.identityHang = false;
      const asksBefore = dome.requests.filter((u) => u.endsWith('/api/identity')).length;
      await seedStatus(page, link({ address: '10.0.0.51', address_age_ms: 200 }));
      await sleep(300);
      const stillOff = await mountText(page, 'm1');
      add('g', 'lost: unmount() runs and the line replaces it; heard again with an answer: mounted again',
        first === 'section probe' && lost === 'Not heard' && okLost && again === 'section probe' &&
          events.filter((w) => w === 'mount').length === 2 && off.startsWith('On the slip ring') &&
          stillOff.startsWith('On the slip ring') && dome.requests.filter((u) => u.endsWith('/api/identity')).length === asksBefore,
        `"${first}" > "${lost}" > "${again}"; ${events.join(',')}; off network "${off.slice(0, 40)}", a tick that changes nothing asks nothing`);
      await page.close();
    }
    {
      reset();
      dome.identityHang = true;
      const page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link());
      await waitText(page, 'm1', (t) => t.startsWith('On the slip ring'), 3500);
      dome.identityHang = false;
      const started = Date.now();
      const back = await waitText(page, 'm1', (t) => t === 'section probe', 12000);
      const took = Date.now() - started;
      add('g2', 'off this network, the identity is asked again every 10 s and the section mounts once it answers',
        back === 'section probe' && took <= 11000, `"${back}" after ${took} ms`);
      await page.close();
    }

    // h
    {
      reset();
      dome.sections = { probe: fixtureSection('probe', { subscribe: true }), panels: fixtureSection('panels', { subscribe: true }) };
      const page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await mount(page, 'm2', { section: 'panels', needs: 'panels' }).catch(() => {});
      await seedStatus(page, link());
      await waitText(page, 'm2', (t) => t === 'section panels', 4000);
      await sleep(500);
      const open = await streams(page);
      const heard = (await log(page)).filter((e) => e.what === 'status').map((e) => e.name);
      await page.evaluate(() => window.__fx.setHidden(true));
      const hidden = await streams(page);
      await page.evaluate(() => window.__fx.setHidden(false));
      await sleep(200);
      const shown = await streams(page);
      // One section leaves its subscription: the stream stays for the other;
      // the last one leaves: it closes.
      await page.evaluate(() => (document.getElementById('m1').__unsubscribe || (() => {}))());
      const oneLeft = await streams(page);
      await page.evaluate(() => (document.getElementById('m2').__unsubscribe || (() => {}))());
      const gone = await streams(page);
      const one = open.length === 1 && open[0].url === `${DOME}/api/events`;
      add('h', 'two sections share one dome stream; it closes when the tab is hidden and when the last leaves',
        one && heard.includes('probe') && heard.includes('panels') && hidden.every((s) => s.closed) &&
          shown.length === 2 && !shown[1].closed && !!oneLeft[1] && !oneLeft[1].closed && gone.every((s) => s.closed),
        `${open.length} open with both mounted, heard by ${heard.join('+')}; hidden: ${hidden.filter((s) => s.closed).length} closed; shown: ${shown.length} opened in all; one left: ${oneLeft[1] && !oneLeft[1].closed ? 'open' : 'closed'}; last left: ${gone.filter((s) => !s.closed).length} open`);
      await page.close();
    }
    {
      reset();
      dome.eventsStatus = 503;
      dome.sections = { probe: fixtureSection('probe', { subscribe: true }), panels: fixtureSection('panels', { subscribe: true }) };
      const page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await mount(page, 'm2', { section: 'panels' }).catch(() => {});
      await seedStatus(page, link());
      await waitText(page, 'm2', (t) => t === 'section panels', 4000);
      const until = Date.now() + 3000;
      let busy = [];
      while (Date.now() < until) {
        busy = (await log(page)).filter((e) => e.what === 'busy').map((e) => e.name);
        if (busy.length >= 2) break;
        await sleep(100);
      }
      add('h2', 'a refused dome stream reaches both sections as busy',
        busy.includes('probe') && busy.includes('panels'), `busy heard by ${busy.join('+') || 'nobody'}`);
      await page.close();
    }

    // i
    {
      const bad = [];
      reset();
      dome.identityHang = true;
      let page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link({ address: '10.0.0.51' }));
      await sleep(200);
      dome.identityHang = false;
      await seedStatus(page, link());
      const text = await waitText(page, 'm1', (t) => t === 'section probe', 4000);
      const bases = (await log(page)).filter((e) => e.what === 'mount').map((e) => e.base);
      if (text !== 'section probe' || bases.length !== 1 || bases[0] !== DOME) bad.push(`address change: "${text}", mounted on ${bases.join(',')}`);
      await page.close();

      reset();
      let release;
      const held = new Promise((resolve) => { release = resolve; });
      await context.route(`${DOME}/body/probe.js*`, async (route) => { await held; return route.fallback(); });
      page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link());
      await sleep(400);
      await seedStatus(page, link({ state: 'lost', serves_sections: false }));
      release();
      await sleep(400);
      const lostText = await mountText(page, 'm1');
      if (lostText !== 'Not heard' || (await log(page)).some((e) => e.what === 'mount')) bad.push(`lost while loading: "${lostText}"`);
      await context.unroute(`${DOME}/body/probe.js*`);
      await page.close();

      reset();
      page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await mount(page, 'm2', { section: 'probe' }).catch(() => {});
      await page.evaluate(() => document.getElementById('m1').remove());
      await seedStatus(page, link());
      await waitText(page, 'm2', (t) => t === 'section probe', 4000);
      const mounts = (await log(page)).filter((e) => e.what === 'mount').map((e) => e.el);
      if (mounts.join(',') !== 'm2') bad.push(`removed mount: mounted ${mounts.join(',')}`);
      if (page.__errors.length) bad.push(page.__errors[0]);
      await page.close();
      add('i', 'races: an address change mid-identity, lost mid-load, a mount taken out of the page',
        bad.length === 0, bad.join('; ') || 'all three');
    }
    {
      const bad = [];
      for (const [name, panels] of [['not served', undefined], ['never registers', '/* registers nothing */']]) {
        reset();
        dome.sections = { probe: fixtureSection('probe') };
        if (panels !== undefined) dome.sections.panels = panels;
        const page = await openBodyPage(context);
        await mount(page, 'm1', { section: 'probe' }).catch(() => {});
        await mount(page, 'm2', { section: 'panels', needs: 'panels' }).catch(() => {});
        await seedStatus(page, link());
        const t2 = await waitText(page, 'm2', (t) => t.startsWith('The Dome Controller runs'), 4000);
        const t1 = await waitText(page, 'm1', (t) => t === 'section probe', 2000);
        await sleep(300);
        const unmounts = (await log(page)).filter((e) => e.what === 'unmount').length;
        if (t2 !== 'The Dome Controller runs firmware that this page cannot set up.' || t1 !== 'section probe' || unmounts)
          bad.push(`${name}: "${t1}" / "${t2}", ${unmounts} unmount(s)`);
        await page.close();
      }
      add('i2', 'a section not served, or never registered: its own mount says so; the one beside it stays up',
        bad.length === 0, bad.join('; ') || 'both cases');
    }
    // j
    {
      const bad = [];
      const identities = () => dome.requests.filter((u) => u.endsWith('/api/identity')).length;
      const modules = () => dome.requests.filter((u) => u.includes('/body/')).length;
      const leave = (page) => page.evaluate(() => window.__fx.showSurface(null));
      const back = (page, name = 'a') => page.evaluate((n) => window.__fx.showSurface(n), name);

      // Leave, change the link, return.
      reset();
      let page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link());
      await waitText(page, 'm1', (t) => t === 'section probe');
      await leave(page);
      await sleep(100);
      const unmountedOnLeave = (await log(page)).some((e) => e.what === 'unmount');
      await seedStatus(page, link({ state: 'lost', serves_sections: false }));
      await sleep(100);
      await back(page);
      const onReturn = await waitText(page, 'm1', (t) => t === 'Not heard', 500);
      if (!unmountedOnLeave) bad.push('leaving left the section mounted');
      if (onReturn !== 'Not heard') bad.push(`lost while away, back: "${onReturn}"`);
      // Away again; the dome comes back at a new address: nothing is asked until the return.
      await leave(page);
      const asked = identities();
      await seedStatus(page, link({ address: '10.0.0.50', address_age_ms: 5 }));
      await sleep(300);
      const askedAway = identities() - asked;
      await back(page);
      const remounted = await waitText(page, 'm1', (t) => t === 'section probe', 4000);
      if (askedAway !== 0) bad.push(`asked the dome ${askedAway} time(s) while away`);
      if (remounted !== 'section probe') bad.push(`heard again while away, back: "${remounted}"`);
      // Back with no change of the link at all: the section comes back by itself.
      await leave(page);
      await sleep(100);
      await back(page);
      const unchanged = await waitText(page, 'm1', (t) => t === 'section probe', 1000);
      if (unchanged !== 'section probe') bad.push(`no change while away, back: "${unchanged}"`);
      await page.close();

      // Leave with a stream open.
      reset();
      dome.sections = { probe: fixtureSection('probe', { subscribe: true }) };
      page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link());
      await waitText(page, 'm1', (t) => t === 'section probe');
      await sleep(300);
      const before = await streams(page);
      await leave(page);
      await sleep(200);
      const away = await streams(page);
      await back(page);
      await waitText(page, 'm1', (t) => t === 'section probe', 2000);
      await sleep(300);
      const returned = await streams(page);
      if (before.length !== 1 || !away.every((x) => x.closed)) bad.push(`stream while away: ${away.filter((x) => !x.closed).length} open`);
      if (returned.filter((x) => !x.closed).length !== 1) bad.push(`stream after return: ${returned.filter((x) => !x.closed).length} open`);
      await page.close();

      // Leave while a module loads.
      reset();
      let release;
      const held = new Promise((resolve) => { release = resolve; });
      await context.route(`${DOME}/body/probe.js*`, async (route) => { await held; return route.fallback(); });
      page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link());
      await sleep(400);
      await leave(page);
      release();
      await sleep(400);
      const mountedAway = (await log(page)).filter((e) => e.what === 'mount').length;
      await context.unroute(`${DOME}/body/probe.js*`);
      await back(page);
      const loadedBack = await waitText(page, 'm1', (t) => t === 'section probe', 3000);
      if (mountedAway !== 0) bad.push(`mounted ${mountedAway} time(s) while away`);
      if (loadedBack !== 'section probe') bad.push(`left mid-load, back: "${loadedBack}"`);
      await page.close();

      // Two surfaces with mounts in one session.
      reset();
      page = await openBodyPage(context);
      await page.evaluate(() => window.__fx.addSurface('b', ['m3']));
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link());
      await waitText(page, 'm1', (t) => t === 'section probe');
      await back(page, 'b');
      await mount(page, 'm3', { section: 'probe' }).catch(() => {});
      const onB = await waitText(page, 'm3', (t) => t === 'section probe', 3000);
      await back(page, 'a');
      const onA = await waitText(page, 'm1', (t) => t === 'section probe', 3000);
      await back(page, 'b');
      const onBAgain = await waitText(page, 'm3', (t) => t === 'section probe', 3000);
      if ([onB, onA, onBAgain].some((t) => t !== 'section probe')) bad.push(`two surfaces: "${onB}", "${onA}", "${onBAgain}"`);
      if (modules() === 0) bad.push('no module asked');
      await page.close();

      // A new situation while no mount was on screen, then a first visit to a
      // surface that mounts late, as the shell attaches a surface before its
      // scripts have run: the mount asks the dome at once.
      reset();
      page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link());
      await waitText(page, 'm1', (t) => t === 'section probe');
      await leave(page);
      await seedStatus(page, link({ state: 'lost', serves_sections: false }));
      await seedStatus(page, link());
      await sleep(200);
      let asksBefore = identities();
      await page.evaluate(() => { window.__fx.addSurface('b', ['m3', 'm4']); window.__fx.showSurface('b'); });
      await sleep(100);
      // Two mounts at once: one identity request between them.
      await page.evaluate(() => {
        window.PADome.mountSection(document.getElementById('m3'), { section: 'probe' });
        window.PADome.mountSection(document.getElementById('m4'), { section: 'probe' });
      });
      const lateMount = await waitText(page, 'm3', (t) => t === 'section probe', 3000);
      const lateSecond = await waitText(page, 'm4', (t) => t === 'section probe', 1000);
      if (lateMount !== 'section probe' || lateSecond !== 'section probe' || identities() - asksBefore !== 1) {
        bad.push(`first visit after a change away: "${lateMount}" / "${lateSecond}", ${identities() - asksBefore} identity ask(s)`);
      }
      await page.close();

      // The same with a retry that came due while nothing was on screen.
      reset();
      dome.identityHang = true;
      page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link());
      await waitText(page, 'm1', (t) => t.startsWith('On the slip ring'), 3500);
      await leave(page);
      dome.identityHang = false;
      await sleep(10500);
      asksBefore = identities();
      await page.evaluate(() => { window.__fx.addSurface('b', ['m3']); window.__fx.showSurface('b'); });
      await sleep(100);
      await mount(page, 'm3', { section: 'probe' }).catch(() => {});
      const afterRetry = await waitText(page, 'm3', (t) => t === 'section probe', 3000);
      if (afterRetry !== 'section probe' || identities() - asksBefore !== 1) {
        bad.push(`first visit after a retry came due away: "${afterRetry}", ${identities() - asksBefore} identity ask(s)`);
      }
      await page.close();

      add('j', 'a left surface parks its mount; back, it shows the situation of that moment',
        bad.length === 0, bad.join('; ') || 'link changed away, stream open, module loading, two surfaces, late first mounts');
    }
    // k
    {
      reset();
      const page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe' }).catch(() => {});
      await seedStatus(page, link({ version: 'v1.12.0' }));
      await waitText(page, 'm1', (t) => t === 'section probe');
      const asked = dome.requests.filter((u) => u.endsWith('/api/identity')).length;
      // A frame without the version, then one with it empty: nothing changes.
      await seedStatus(page, link({ version: undefined }));
      await seedStatus(page, link({ version: '' }));
      await sleep(300);
      const quiet = (await log(page)).filter((e) => e.what === 'unmount').length;
      dome.identity = { ...IDENTITY, version: 'v1.13.0' };
      await seedStatus(page, link({ version: 'v1.13.0' }));
      const until = Date.now() + 4000;
      let mounts = [];
      while (Date.now() < until) {
        mounts = (await log(page)).filter((e) => e.what === 'mount');
        if (mounts.length >= 2) break;
        await sleep(50);
      }
      const reasked = dome.requests.filter((u) => u.endsWith('/api/identity')).length - asked;
      const newUrls = dome.requests.filter((u) => u.includes('/body/') && u.endsWith('?v=v1.13.0'));
      add('k', 'same dome, same address, new version: new identity, remounted from the new version\'s URLs',
        quiet === 0 && reasked === 1 && mounts.length === 2 && newUrls.some((u) => u.includes('/body/probe.js')),
        `${quiet} unmount(s) on an empty version; ${reasked} identity ask(s) after the new one; ${mounts.length} mount(s); new-version URLs ${newUrls.length}`);
      await page.close();
    }
    // s1 - s4: the WiFi share button.
    const shareButton = (page, id) => page.evaluate((el) => {
      const button = document.getElementById(el).querySelector('button');
      return button ? { text: button.textContent.trim(), disabled: button.disabled } : null;
    }, id);
    const waitButton = async (page, id, want, timeoutMs = 2000) => {
      const until = Date.now() + timeoutMs;
      let button = await shareButton(page, id);
      while (!want(button) && Date.now() < until) {
        await sleep(50);
        button = await shareButton(page, id);
      }
      return button;
    };
    const offering = async (dl) => {
      const page = await openBodyPage(context);
      await mount(page, 'm1', { section: 'probe', offerWifiShare: true }).catch(() => {});
      await mount(page, 'm2', { section: 'probe' }).catch(() => {});
      await seedStatus(page, dl);
      return page;
    };
    const press = (page) => page.click('#m1 button', { timeout: 1000 }).catch(() => {});
    const SHARE_NOTE = 'The body sends its WiFi name and password to the Dome Controller over the slip ring.';
    // s1
    {
      const bad = [];
      const states = [
        ['hosting', link({ wifi: 'ap', address: '192.168.4.1' }), 'Hosting its own network'],
        ['wrong password', link({ wifi: 'auth', address: '' }), 'Cannot join WiFi: wrong password'],
        ['cannot join', link({ wifi: 'err', address: '' }), 'Cannot join WiFi'],
        ['off network', link(), 'On the slip ring, not on this network'],
      ];
      for (const [name, dl, want] of states) {
        for (const transport of ['uart', 'wifi']) {
          reset();
          dome.identityHang = true;
          const page = await offering({ ...dl, transport });
          const wantLine = transport === 'wifi' && name === 'off network' ? 'Not on this network' : want;
          const text = await waitText(page, 'm1', (t) => t.startsWith(wantLine), 3500);
          const button = await waitButton(page, 'm1', (b) => (transport === 'uart' ? b !== null : false), transport === 'uart' ? 2000 : 500);
          const other = await shareButton(page, 'm2');
          if (!text.startsWith(wantLine)) bad.push(`${name}/${transport}: "${text}"`);
          if (transport === 'uart' && (!button || !text.includes(SHARE_NOTE))) bad.push(`${name}/uart: no button or no note`);
          if (transport === 'wifi' && button) bad.push(`${name}/wifi: a button`);
          if (other) bad.push(`${name}/${transport}: a button on the mount without offerWifiShare`);
          if (transport === 'uart') {
            // The link moves to WiFi: the button goes.
            await seedStatus(page, { ...dl, transport: 'wifi' });
            const gone = await waitButton(page, 'm1', (b) => b === null, 1000);
            if (gone) bad.push(`${name}: the button stayed once the link was on WiFi`);
          }
          await page.close();
        }
      }
      add('s1', 'the share button: the three off-network states on the slip ring, offerWifiShare mount only, never on WiFi',
        bad.length === 0, bad.join('; ') || `${states.length} states, both transports`);
    }
    // s2
    {
      const bad = [];
      for (const [name, wifi, want] of [
        ['station', { ...BODY_WIFI }, 'Put the Dome Controller on HomeNetwork'],
        ['own access point', { ...BODY_WIFI, staEnabled: false, staConnected: false, staSsid: '', apSsid: 'R2body' }, 'Put the Dome Controller on R2body'],
      ]) {
        reset();
        dome.bodyWifi = wifi;
        const page = await offering(link({ wifi: 'ap', address: '192.168.4.1' }));
        const button = await waitButton(page, 'm1', (b) => b && b.text === want);
        const html = await page.evaluate(() => document.documentElement.outerHTML);
        if (!button || button.text !== want) bad.push(`${name}: "${button && button.text}"`);
        if (dome.bodyRequests.some((r) => r !== 'GET /api/wifi')) bad.push(`${name}: asked ${dome.bodyRequests.join(', ')}`);
        if (html.includes(BODY_SECRET) || /password"?\s*[:=]/i.test(html)) bad.push(`${name}: a password on the page`);
        await page.close();
      }
      add('s2', 'the button names the body\'s network from GET /api/wifi; no password is asked or held',
        bad.length === 0, bad.join('; ') || 'station and access point');
    }
    // s3
    {
      reset();
      const page = await offering(link({ wifi: 'auth', address: '' }));
      await waitButton(page, 'm1', (b) => b !== null);
      await page.evaluate(() => {
        const button = document.getElementById('m1').querySelector('button');
        window.__fx.shareButton = button;
        if (button) button.focus();
      });
      const domeBefore = dome.requests.length;
      // Status frames while the builder's hand is on the button change nothing under it.
      await seedStatus(page, link({ wifi: 'auth', address: '', address_age_ms: 900 }));
      await seedStatus(page, link({ wifi: 'auth', address: '', address_age_ms: 1900 }));
      const kept = await page.evaluate(() => !!window.__fx.shareButton && document.activeElement === window.__fx.shareButton && window.__fx.shareButton.isConnected);
      await press(page);
      await sleep(300);
      const posts = dome.bodyRequests.filter((r) => r.startsWith('POST'));
      add('s3', 'a press posts POST /api/dome/wifi-share to the body only; the button keeps its node and focus across frames',
        kept && posts.length === 1 && posts[0] === 'POST /api/dome/wifi-share' && dome.requests.length === domeBefore,
        `focus kept ${kept}; body posts ${posts.join(', ') || 'none'}; ${dome.requests.length - domeBefore} request(s) to the dome`);
      await page.close();
    }
    // s4
    {
      const bad = [];
      const feedbackText = (page) => page.evaluate(() => {
        const line = document.querySelector('#m1 .feedback');
        return line ? line.textContent.trim() : '';
      });
      const waitFeedback = async (page, want, timeoutMs = 2000) => {
        const until = Date.now() + timeoutMs;
        let text = await feedbackText(page);
        while (!want(text) && Date.now() < until) {
          await sleep(50);
          text = await feedbackText(page);
        }
        return text;
      };
      const auth = (fields) => link({ wifi: 'auth', address: '', ...fields });

      // A day-old ok before any press on this page: no outcome shown.
      reset();
      let page = await offering(auth({ wifiShare: 'ok', wifi_share_age_ms: 86400000 }));
      await waitButton(page, 'm1', (b) => b !== null);
      await sleep(200);
      const before = await feedbackText(page);
      if (before !== '') bad.push(`an old ok before a press: "${before}"`);
      // Pressed: an old ok still is not this press's; then sent, ok, and bad.
      await press(page);
      await seedStatus(page, auth({ wifiShare: 'ok', wifi_share_age_ms: 86400000 }));
      const pending = await waitFeedback(page, (t) => t === 'Sending...');
      const pendingButton = await shareButton(page, 'm1');
      if (pending !== 'Sending...' || !(pendingButton || {}).disabled) bad.push(`after the press, an old ok: "${pending}", disabled ${(pendingButton || {}).disabled}`);
      await seedStatus(page, auth({ wifiShare: 'sent', wifi_share_age_ms: 0 }));
      const sent = await waitFeedback(page, (t) => t === 'Sending...');
      await seedStatus(page, auth({ wifiShare: 'ok', wifi_share_age_ms: 0 }));
      const ok = await waitFeedback(page, (t) => t.startsWith('The Dome Controller is joining'));
      if (sent !== 'Sending...') bad.push(`sent: "${sent}"`);
      if (ok !== 'The Dome Controller is joining HomeNetwork.') bad.push(`ok: "${ok}"`);
      await press(page);
      await seedStatus(page, auth({ wifiShare: 'sent', wifi_share_age_ms: 0 }));
      await seedStatus(page, auth({ wifiShare: 'bad', wifi_share_age_ms: 0 }));
      const badLine = await waitFeedback(page, (t) => t.startsWith('The settings'));
      const badButton = await shareButton(page, 'm1');
      if (badLine !== 'The settings did not arrive whole. Press again.' || (badButton || {}).disabled) bad.push(`bad: "${badLine}", disabled ${(badButton || {}).disabled}`);
      await page.close();

      // A refusal: the body's own reason, and the button back.
      reset();
      dome.shareAnswer = { status: 409, body: { ok: false, error: 'the body is on no WiFi network of its own' } };
      page = await offering(auth({}));
      await waitButton(page, 'm1', (b) => b !== null);
      await press(page);
      const refused = await waitFeedback(page, (t) => t !== '' && t !== 'Sending...');
      const refusedButton = await shareButton(page, 'm1');
      if (refused !== 'The body is on no WiFi network of its own.' || (refusedButton || {}).disabled) bad.push(`refused: "${refused}", disabled ${(refusedButton || {}).disabled}`);
      await page.close();

      // Sent, and no answer for 30 s.
      reset();
      page = await offering(auth({}));
      await waitButton(page, 'm1', (b) => b !== null);
      await press(page);
      await seedStatus(page, auth({ wifiShare: 'sent', wifi_share_age_ms: 0 }));
      const silent = await waitFeedback(page, (t) => t.startsWith('No answer'), 32000);
      const silentButton = await shareButton(page, 'm1');
      if (silent !== 'No answer from the Dome Controller. Press again.' || (silentButton || {}).disabled) bad.push(`no answer: "${silent}", disabled ${(silentButton || {}).disabled}`);
      await page.close();
      add('s4', 'sent, ok and bad for this page\'s press; an old outcome never; a refusal in the body\'s words; 30 s with no answer',
        bad.length === 0, bad.join('; ') || 'old ok, sent, ok, bad, refusal, no answer');
    }
    // s5
    {
      const bad = [];
      const feedbackOf = (page) => page.evaluate(() => {
        const line = document.querySelector('#m1 .feedback');
        return line ? line.textContent.trim() : '';
      });
      const hosting = (fields) => link({ wifi: 'ap', address: '192.168.4.1', ...fields });
      // The body's age of its ok, counted from the frame that brought it.
      let okAt = 0;
      const okAge = () => ({ wifiShare: 'ok', wifi_share_age_ms: Date.now() - okAt });
      const joined = async (page, start) => {
        await waitButton(page, 'm1', (b) => b !== null);
        await press(page);
        await seedStatus(page, start({ wifiShare: 'sent', wifi_share_age_ms: 0 }));
        await seedStatus(page, start({ wifiShare: 'ok', wifi_share_age_ms: 0 }));
        okAt = Date.now();
        const until = Date.now() + 2000;
        let text = await feedbackOf(page);
        while (!text.startsWith('The Dome Controller is joining') && Date.now() < until) {
          await sleep(50);
          text = await feedbackOf(page);
        }
        return text;
      };
      // ok, then Cannot join WiFi.
      reset();
      let page = await offering(hosting({}));
      let before = await joined(page, hosting);
      await seedStatus(page, link({ wifi: 'auth', address: '', ...okAge() }));
      await waitText(page, 'm1', (t) => t.startsWith('Cannot join WiFi: wrong password'), 1000);
      await sleep(200);
      let after = await feedbackOf(page);
      let button = await shareButton(page, 'm1');
      if (!before.startsWith('The Dome Controller is joining')) bad.push(`ok: "${before}"`);
      if (after !== '' || !button || button.disabled) bad.push(`then auth: "${after}", disabled ${button && button.disabled}`);
      await page.close();
      // ok, then Starting, then back to Hosting.
      reset();
      page = await offering(hosting({}));
      before = await joined(page, hosting);
      await seedStatus(page, link({ wifi: 'ok', address: '', ...okAge() }));
      await seedStatus(page, hosting(okAge()));
      await waitButton(page, 'm1', (b) => b !== null);
      await sleep(200);
      after = await feedbackOf(page);
      if (after !== '') bad.push(`then back to hosting: "${after}"`);
      await page.close();
      // ok, and the line stays: gone 60 s after it came.
      reset();
      page = await offering(hosting({}));
      before = await joined(page, hosting);
      const started = Date.now();
      let late = await feedbackOf(page);
      while (late !== '' && Date.now() - started < 63000) {
        await sleep(250);
        late = await feedbackOf(page);
      }
      const took = Date.now() - started;
      if (late !== '' || took < 58000) bad.push(`ok on one line: "${late}" after ${took} ms`);
      await page.close();
      add('s5', '"is joining" ends when its line changes (to auth; via Starting back to hosting), and after 60 s',
        bad.length === 0, bad.join('; ') || 'auth, back to hosting, 60 s');
    }
    // s6
    {
      reset();
      dome.shareHang = true;
      const page = await offering(link({ wifi: 'auth', address: '' }));
      await waitButton(page, 'm1', (b) => b !== null);
      await press(page);
      const started = Date.now();
      let text = '';
      while (Date.now() - started < 8000) {
        text = await page.evaluate(() => (document.querySelector('#m1 .feedback') || {}).textContent || '');
        if (text.startsWith('The body did not answer')) break;
        await sleep(100);
      }
      const took = Date.now() - started;
      const button = await shareButton(page, 'm1');
      add('s6', 'a press the body never answers gives up after 5 s, with the button back',
        text === 'The body did not answer. Press again.' && button && !button.disabled && took < 7000,
        `"${text}" after ${took} ms, disabled ${button && button.disabled}`);
      await page.close();
    }

    // c1 - c3: the Dome Controller card on Maintenance.
    const CARD = 'dome-controller-card';
    const cardText = (page) => page.evaluate((id) => {
      const card = document.getElementById(id);
      if (!card) return null;
      // innerText, so a hidden line is not read; lower case, as CSS may set a
      // heading's case.
      return card.hidden ? '' : card.innerText.replace(/\s+/g, ' ').trim().toLowerCase();
    }, CARD);
    const waitCard = async (page, want, timeoutMs = 4000) => {
      const until = Date.now() + timeoutMs;
      let text = await cardText(page);
      while (!want(text || '') && Date.now() < until) {
        await sleep(50);
        text = await cardText(page);
      }
      return text;
    };
    // c1
    {
      const bad = [];
      reset();
      let page = await openSurface(context, 'maintenance');
      await seedStatus(page, link({ firmware: 'unknown', serves_sections: false, address: '' }));
      await sleep(300);
      const none = await cardText(page);
      if (none !== '') bad.push(`a bare heartbeat: card "${none}"`);
      await page.close();

      reset();
      page = await openSurface(context, 'maintenance');
      await seedStatus(page, link());
      const text = await waitCard(page, (t) => t.includes('largest block') && t.includes('40 kb'));
      for (const want of ['Dome Controller', 'Answering', DOME_IP, 'v1.12.0+feat', 'Memory free', '80 KB', 'Largest block', '40 KB']) {
        if (!(text || '').includes(want.toLowerCase())) bad.push(`missing "${want}"`);
      }
      // The card sits right after Serial links.
      const after = await page.evaluate((id) => {
        const card = document.getElementById(id);
        const prev = card && card.previousElementSibling;
        return prev ? prev.textContent.trim().split('\n')[0] : '';
      }, CARD);
      if (!after.startsWith('Serial links')) bad.push(`after "${after}"`);
      if (page.__errors.length) bad.push(page.__errors[0]);
      add('c1', 'the Maintenance surface mounts the card: address, version, heapFree, heapLargestBlock; none without a dome',
        bad.length === 0, bad.join('; ') || `"${text}"`);
      await page.close();
    }
    // c2
    {
      const bad = [];
      reset();
      dome.eventsStatus = 503;  // the card reads the dome's status itself, every 5 s
      dome.status.wifi.apPasswordIsDefault = true;
      const page = await openSurface(context, 'maintenance');
      await seedStatus(page, link());
      const LINE = "The dome's own network still has the default password. Change it on the dome's WiFi page.".toLowerCase();
      const shown = await waitCard(page, (t) => t.includes(LINE));
      const href = await page.evaluate((id) => {
        const card = document.getElementById(id);
        const a = card && card.querySelector('a');
        return a ? a.href : '';
      }, CARD);
      if (!(shown || '').includes(LINE)) bad.push(`true: "${shown}"`);
      if (href !== `${DOME}/wifi.html`) bad.push(`link "${href}"`);
      dome.status.wifi.apPasswordIsDefault = false;
      const gone = await waitCard(page, (t) => t.includes('answering') && !t.includes('default password'), 7000);
      if ((gone || '').includes('default password')) bad.push(`false: still "${gone}"`);
      add('c2', 'the default-password line shows with apPasswordIsDefault true, and goes when it turns false',
        bad.length === 0, bad.join('; ') || 'shown, then gone');
      await page.close();
    }
    // c3
    {
      const bad = [];
      for (const [name, ssid, transport, want] of [
        ['same network', 'HomeNetwork', 'uart', false],
        ['another network', 'OtherNet', 'uart', true],
        ['another network over WiFi', 'OtherNet', 'wifi', false],
      ]) {
        reset();
        dome.status.wifi.ssid = ssid;
        const page = await openSurface(context, 'maintenance');
        await seedStatus(page, link({ transport }));
        await waitCard(page, (t) => t.includes('answering'));
        await sleep(500);
        const button = await page.evaluate((id) => {
          const card = document.getElementById(id);
          const b = card && card.querySelector('button');
          return b && b.offsetParent !== null ? b.textContent.trim() : '';
        }, CARD);
        if (want && button !== 'Put the Dome Controller on HomeNetwork') bad.push(`${name}: "${button}"`);
        if (!want && button) bad.push(`${name}: a button "${button}"`);
        if (want) {
          await page.click(`#${CARD} button`, { timeout: 1000 }).catch(() => bad.push(`${name}: no press`));
          await sleep(300);
          if (!dome.bodyRequests.includes('POST /api/dome/wifi-share')) bad.push(`${name}: the press posted nothing to the body`);
          if (dome.requests.some((u) => u.includes('wifi'))) bad.push(`${name}: asked the dome about WiFi`);
        }
        await page.close();
      }
      add('c3', 'the reachable card offers the share only when the dome\'s wifi.ssid differs, never over WiFi',
        bad.length === 0, bad.join('; ') || 'same, other, other over WiFi');
    }
    // f1 - f4: the Dome Controller section on Firmware.
    const SECTION = 'dome-firmware-card';
    const sectionText = (page) => page.evaluate((id) => {
      const card = document.getElementById(id);
      if (!card) return null;
      return card.hidden ? '' : card.innerText.replace(/\s+/g, ' ').trim().toLowerCase();
    }, SECTION);
    const waitSection = async (page, want, timeoutMs = 4000) => {
      const until = Date.now() + timeoutMs;
      let text = await sectionText(page);
      while (!want(text || '') && Date.now() < until) {
        await sleep(50);
        text = await sectionText(page);
      }
      return text || '';
    };
    const confirm = (page) => page.getByRole('button', { name: 'Upload it' }).click({ timeout: 2000 });
    // f1
    {
      const bad = [];
      reset();
      let release;
      dome.uploadGate = new Promise((resolve) => { release = resolve; });
      const page = await openSurface(context, 'firmware');
      await seedStatus(page, link());
      const first = await waitSection(page, (t) => t.includes('v1.12.0+feat'));
      if (!first.includes('dome controller firmware') || !first.includes('v1.12.0+feat')) bad.push(`section "${first}"`);
      await page.setInputFiles(`#${SECTION} input[type=file]`, firmwareImage('protor2astropixels', 'v1.13.0'), { timeout: 2000 })
        .catch(() => bad.push('no file input'));
      await page.click(`#${SECTION} button`, { timeout: 2000 }).catch(() => bad.push('no upload button'));
      await confirm(page).catch(() => bad.push('no confirm'));
      const uploading = await waitSection(page, (t) => t.includes('uploading'));
      if (!uploading.includes('uploading firmware.bin')) bad.push(`uploading: "${uploading}"`);
      // The body's own upload is refused while the dome's runs.
      await page.setInputFiles('#fw-file', firmwareImage('protor2', 'v1.13.0'));
      await page.click('#upload-fw-button');
      await confirm(page).catch(() => {});
      await sleep(300);
      const bodyRefusal = await page.evaluate(() => document.getElementById('fw-feedback').textContent.trim());
      if (bodyRefusal !== 'Another upload is already in progress.') bad.push(`the body's upload meanwhile: "${bodyRefusal}"`);
      if (dome.bodyRequests.includes('POST /upload/firmware')) bad.push('the body took an upload meanwhile');
      // The heartbeat stops while the flash is written: the section goes.
      await seedStatus(page, link({ state: 'lost', serves_sections: false }));
      const down = await waitSection(page, (t) => t.includes('not heard'));
      if (!down.includes('not heard')) bad.push(`link lost mid-upload: "${down}"`);
      // The upload goes on; the dome answers and restarts into the new firmware.
      dome.identity = { ...IDENTITY, version: 'v1.13.0' };
      dome.status.firmwareVersion = 'v1.13.0';
      release();
      await sleep(500);
      await seedStatus(page, link({ version: 'v1.13.0' }));
      const back = await waitSection(page, (t) => t.includes('is back'), 12000);
      if (!back.includes('the dome controller is back, running v1.13.0, kept.')) bad.push(`after the restart: "${back}"`);
      const upload = dome.uploads[0];
      if (dome.uploads.length !== 1 || upload.origin !== 'http://body.fixture') bad.push(`${dome.uploads.length} upload(s) to the dome, origin ${upload && upload.origin}`);
      const newModule = dome.requests.some((u) => u.includes('/body/firmware.js?v=v1.13.0'));
      if (!newModule) bad.push('the section did not come back from the new firmware\'s URL');
      if (page.__errors.length) bad.push(page.__errors[0]);
      add('f1', 'the section uploads to the dome\'s address; the upload outlives the section; the outcome comes back after the restart',
        bad.length === 0, bad.join('; ') || `"${back}"`);
      await page.close();
    }
    // f2
    {
      const bad = [];
      const notice = async (domeVersion, bodyVersion) => {
        reset();
        dome.identity = { ...IDENTITY, version: domeVersion };
        dome.status.firmwareVersion = domeVersion;
        const page = await openSurface(context, 'firmware');
        await seedStatus(page, link({ version: domeVersion }), { firmwareVersion: bodyVersion });
        const text = await waitSection(page, (t) => t.includes(domeVersion.toLowerCase()));
        await page.close();
        const at = text.indexOf('dome controller runs ');
        return at < 0 ? '' : text.slice(at, text.indexOf(': update the ', at) + ': update the dome'.length);
      };
      const cases = [
        ['v1.11.0', 'v1.12.0', 'dome controller runs 1.11.0; the body runs 1.12.0: update the dome'],
        ['v1.13.0+feat-x', 'v1.12.0', 'dome controller runs 1.13.0; the body runs 1.12.0: update the body'],
        ['v1.12.0+feat', 'v1.12.0', ''],
        ['v1.11.1-15-g3a5af25e', 'v1.12.0', ''],
        ['v1.11.0', 'v0.0.0-dev', ''],
      ];
      for (const [d, b, want] of cases) {
        const got = await notice(d, b);
        if (got !== want) bad.push(`${d} / ${b}: "${got}"`);
      }
      add('f2', 'the version notice: release parts differ either way; none when they match or a side is a local build',
        bad.length === 0, bad.join('; ') || `${cases.length} cases`);
    }
    // f3
    {
      reset();
      const page = await openSurface(context, 'firmware');
      await seedStatus(page, link());
      await waitSection(page, (t) => t.includes('v1.12.0+feat'));
      await page.setInputFiles('#fw-file', firmwareImage('protor2', 'v1.13.0'));
      await page.click('#upload-fw-button');
      await confirm(page).catch(() => {});
      await sleep(500);
      const posted = dome.bodyRequests.filter((r) => r === 'POST /upload/firmware').length;
      add('f3', 'the body\'s own firmware upload still works beside the section',
        posted === 1 && dome.uploads.length === 0 && page.__errors.length === 0,
        `${posted} body upload(s), ${dome.uploads.length} to the dome${page.__errors.length ? `; ${page.__errors[0]}` : ''}`);
      await page.close();
    }
    // c4
    {
      reset();
      dome.eventsStatus = 503;
      const page = await openSurface(context, 'maintenance');
      await seedStatus(page, link());
      await waitCard(page, (t) => t.includes('answering'));
      const reads = () => dome.requests.filter((u) => u.endsWith('/api/status')).length;
      await sleep(6000);
      const polled = reads();
      await page.evaluate(() => window.__fx.setHidden(true));
      const hiddenFrom = reads();
      await sleep(11000);
      const whileHidden = reads() - hiddenFrom;
      dome.eventsStatus = 200;
      await page.evaluate(() => window.__fx.setHidden(false));
      await sleep(1500);
      const shownFrom = reads();
      await sleep(11000);
      const afterStream = reads() - shownFrom;
      add('c4', 'the card\'s fallback poll asks nothing while hidden, and stops once the stream gives a status',
        polled >= 2 && whileHidden === 0 && afterStream === 0,
        `${polled} read(s) polling, ${whileHidden} while hidden, ${afterStream} after the stream came back`);
      await page.close();
    }
    // f5
    {
      const bad = [];
      const feedback = (page) => page.evaluate((id) => {
        const line = document.querySelector(`#${id} .feedback`);
        return line ? line.textContent.trim() : '';
      }, SECTION);
      // The page view that ran it: through a visit to another page.
      reset();
      let page = await openSurface(context, 'firmware');
      await seedStatus(page, link());
      await waitSection(page, (t) => t.includes('v1.12.0+feat'));
      dome.identity = { ...IDENTITY, version: 'v1.13.0' };
      dome.status.firmwareVersion = 'v1.13.0';
      await page.setInputFiles(`#${SECTION} input[type=file]`, firmwareImage('protor2astropixels', 'v1.13.0'), { timeout: 2000 }).catch(() => {});
      await page.click(`#${SECTION} button`, { timeout: 2000 }).catch(() => {});
      await confirm(page).catch(() => {});
      await seedStatus(page, link({ version: 'v1.13.0' }));
      const done = await waitSection(page, (t) => t.includes('is back'), 12000);
      await page.evaluate(() => window.__fx.showSurface(null));
      await sleep(200);
      await page.evaluate(() => window.__fx.showSurface('firmware'));
      await sleep(500);
      const backAgain = await feedback(page);
      if (!done.includes('is back') || !backAgain.includes('is back')) bad.push(`same page view: "${done.slice(-60)}", after a visit "${backAgain}"`);
      // A reload: shown once, then gone.
      await page.reload();
      await seedStatus(page, link({ version: 'v1.13.0' }));
      await waitSection(page, (t) => t.includes('v1.13.0'));
      await sleep(300);
      const once = await feedback(page);
      await page.reload();
      await seedStatus(page, link({ version: 'v1.13.0' }));
      await waitSection(page, (t) => t.includes('v1.13.0'));
      await sleep(300);
      const twice = await feedback(page);
      if (!once.includes('is back')) bad.push(`first reload: "${once}"`);
      if (twice.includes('is back')) bad.push(`second reload: still "${twice}"`);
      await page.close();
      add('f5', 'a finished outcome stays in its page view; after a reload it is shown once',
        bad.length === 0, bad.join('; ') || 'kept across a visit, once after a reload');
    }
    // f6
    {
      const bad = [];
      const upload = async (backOn, state) => {
        reset();
        const page = await openSurface(context, 'firmware');
        await seedStatus(page, link());
        await waitSection(page, (t) => t.includes('v1.12.0+feat'));
        dome.identity = { ...IDENTITY, version: backOn };
        dome.status.firmwareVersion = backOn;
        dome.status.update.state = state;
        await page.setInputFiles(`#${SECTION} input[type=file]`, firmwareImage('protor2astropixels', 'v1.13.0'), { timeout: 2000 }).catch(() => {});
        await page.click(`#${SECTION} button`, { timeout: 2000 }).catch(() => {});
        await confirm(page).catch(() => {});
        await seedStatus(page, link({ version: backOn }));
        return page;
      };
      const line = (page) => page.evaluate((id) => {
        const el = document.querySelector(`#${id} .feedback`);
        return el ? { text: el.textContent.trim(), className: el.className } : { text: '', className: '' };
      }, SECTION);
      const waitLine = async (page, want, timeoutMs) => {
        const until = Date.now() + timeoutMs;
        let got = await line(page);
        while (!want(got.text) && Date.now() < until) {
          await sleep(100);
          got = await line(page);
        }
        return got;
      };
      let page = await upload('v1.12.0', 'proven');
      const other = await waitLine(page, (t) => t.startsWith('The Dome Controller came back') || t.includes('is back'), 12000);
      if (other.text !== 'The Dome Controller came back on v1.12.0, not v1.13.0.' || !other.className.includes('error')) {
        bad.push(`back on the old version: "${other.text}" (${other.className})`);
      }
      await page.close();
      page = await upload('v1.13.0', 'pending');
      const proving = await waitLine(page, (t) => t.includes('is back'), 12000);
      if (proving.text !== 'The Dome Controller is back, running v1.13.0, being proven.' || proving.className.includes('success')) {
        bad.push(`being proven: "${proving.text}" (${proving.className})`);
      }
      dome.status.update.state = 'proven';
      const kept = await waitLine(page, (t) => t.endsWith('kept.'), 8000);
      if (kept.text !== 'The Dome Controller is back, running v1.13.0, kept.' || !kept.className.includes('success')) {
        bad.push(`kept: "${kept.text}" (${kept.className})`);
      }
      await page.close();
      add('f6', 'back on another version is a failure; being proven is not final; kept is',
        bad.length === 0, bad.join('; ') || 'another version, being proven, kept');
    }
    // f4
    add('f4', 'no script posts to /api/cmd, on either host', cmdPosts.length === 0, cmdPosts.join(', ') || 'none in the whole run');
  } finally {
    await browser.close();
  }

  const width = Math.max(...rows.map((r) => r.what.length));
  for (const r of rows) console.log(`${r.verdict.padEnd(4)}  ${r.id.padEnd(3)} ${r.what.padEnd(width)}  ${r.detail}`);
  const failed = rows.filter((r) => r.verdict !== 'PASS').length;
  console.log(`\n${rows.length - failed} of ${rows.length} rows PASS`);
  process.exit(failed ? 1 : 0);
})().catch((error) => {
  console.error(error);
  process.exit(1);
});
