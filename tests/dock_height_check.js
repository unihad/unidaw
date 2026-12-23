// Dock height per tab (dock_height_flow in run_tests.py, UX review v0.3
// findings 2 and 3). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) at 1366x768 with the test project
// "arrange-layout" open (the test adds a group "Low" with Bass), default layout:
// - Mixer tab: every strip (Keys, Bass, the group Low, Main) with its fader
//   and dB value fully visible, nothing cut by the dock or a scroll box; the
//   faders with their level meters and dB values line up (also at 1920x1080
//   and on the phone, 390x844);
// - MIDI editor tab with the clip "Chords" in the piano roll: the roll shows at
//   least two octaves (24 rows of 12 px), the header is one line (Done in it),
//   the hint is not shortened, the velocity lane is visible;
// - Routing tab: the dock is lower again, the timeline taller;
// - the timeline keeps at least its minimum height (160 px) in every tab.
//   node tests/dock_height_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

// Mixer faders: top and bottom of each fader, of its level meter and of its
// dB value — the group and Main faders line up with the track faders
const faders = p => p.evaluate(() => [...document.querySelectorAll('.mxstrip')].filter(s => s.querySelector('.mxfader input')).map(s => {
  const r = e => { const b = e.getBoundingClientRect(); return [Math.round(b.top), Math.round(b.bottom)]; };
  return { name: s.dataset.name || s.querySelector('.mxhead').textContent.trim(),
    fader: r(s.querySelector('.mxfader input')), meter: r(s.querySelector('.mxmbox > .meter')), value: r(s.querySelector('.mxval')) };
}));

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const shot = async (p, name) => { if (shots) await p.screenshot({ path: path.join(shots, name) }); };
    await page.goto(url);
    await page.waitForSelector('.clip', { timeout: 30000 });
    await page.waitForTimeout(600);
    await page.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op: 'guideStop' }) }));
    await page.waitForTimeout(300);
    // Helpers in the page: the part of an element no scroll box or window cuts
    await page.evaluate(() => {
      window.__cut = el => {
        const r = el.getBoundingClientRect();
        let top = 0, bottom = innerHeight, left = 0, right = innerWidth;
        for (let e = el.parentElement; e; e = e.parentElement) {
          const s = getComputedStyle(e);
          if (s.overflowY === 'visible' && s.overflowX === 'visible') continue;
          const b = e.getBoundingClientRect();
          top = Math.max(top, b.top); bottom = Math.min(bottom, b.bottom);
          left = Math.max(left, b.left); right = Math.min(right, b.right);
        }
        return r.top < top - 0.5 || r.bottom > bottom + 0.5 || r.left < left - 0.5 || r.right > right + 0.5;
      };
      window.__h = sel => { const e = document.querySelector(sel); return e ? Math.round(e.getBoundingClientRect().height) : 0; };
    });
    const heights = () => page.evaluate(() => ({ dock: __h('.larea[data-tabs~="mixer"]'), timeline: __h('.larea[data-tabs~="timeline"]') }));

    // Routing tab (default): the dock as before
    out.routing = await heights();

    // Mixer: head, fader and value of every strip fully visible
    await page.click('.docktab[data-tab="mixer"]');
    await page.waitForSelector('.mxstrip.main', { timeout: 10000 });
    await page.waitForTimeout(400);
    out.mixer = await heights();
    out.mixerStrips = await page.evaluate(() => [...document.querySelectorAll('.mxstrip')].map(s => ({
      name: s.dataset.name || s.querySelector('.mxhead').textContent.trim(),
      cut: [s.querySelector('.mxhead'), s.querySelector('.mxfader input'), s.querySelector('.mxval')].filter(x => !x || __cut(x)).length,
      value: (s.querySelector('.mxval') || {}).textContent })));
    out.faders = { '1366x768': await faders(page) };
    await shot(page, 'dock-mixer-1366x768.png');

    // Notes: the clip Chords in the piano roll
    await page.click('.docktab[data-tab="notes"]');
    await page.waitForTimeout(300);
    await page.dblclick('.clip[data-name="Chords"]');
    await page.waitForFunction(() => document.querySelector('#prDoneBtn').offsetParent !== null, null, { timeout: 10000 });
    await page.waitForTimeout(400);
    out.notes = await heights();
    out.roll = await page.evaluate(() => {
      const w = document.querySelector('#prWrap'), head = document.querySelector('.prhead');
      const hint = head.querySelector('span.prhint'), done = document.querySelector('#prDoneBtn');
      return { rows: Math.floor(w.clientHeight / 12), cut: __cut(w), headH: Math.round(head.getBoundingClientRect().height),
        doneInHead: Math.abs(done.getBoundingClientRect().top - hint.getBoundingClientRect().top) < 12 && !__cut(done),
        hintFull: hint.scrollWidth <= hint.clientWidth + 1, hint: hint.textContent,
        info: document.querySelector('#prEditInfo').textContent, infoTitle: document.querySelector('#prEditInfo').title,
        velCut: __cut(document.querySelector('#velWrap')) };
    });
    await shot(page, 'dock-notes-1366x768.png');
    await page.click('#prDoneBtn');
    await page.waitForTimeout(300);

    // Back to Routing: the dock gets lower again
    await page.click('.docktab[data-tab="routing"]');
    await page.waitForTimeout(400);
    out.routingAgain = await heights();
    await shot(page, 'dock-routing-1366x768.png');

    // Large desktop: the Mixer faders line up there too
    {
      const lctx = await browser.newContext({ viewport: { width: 1920, height: 1080 } });
      await lctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
      const lp = await lctx.newPage();
      lp.on('pageerror', e => out.errors.push('1920: ' + String(e)));
      await lp.goto(url);
      await lp.waitForSelector('.clip', { timeout: 30000 });
      await lp.waitForTimeout(600);
      await lp.click('.docktab[data-tab="mixer"]');
      await lp.waitForSelector('.mxstrip.main', { timeout: 10000 });
      await lp.waitForTimeout(400);
      out.faders['1920x1080'] = await faders(lp);
      await shot(lp, 'dock-mixer-1920x1080.png');
      await lctx.close();
    }

    // Phone: the page opens without an error, the Mixer faders line up
    {
      const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
      await pctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
      const pp = await pctx.newPage();
      pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
      await pp.goto(url);
      await pp.waitForSelector('.clip', { timeout: 30000 });
      await pp.waitForTimeout(800);
      await pp.click('.docktab[data-tab="mixer"]');
      await pp.waitForSelector('.mxstrip.main', { timeout: 10000 });
      await pp.waitForTimeout(500);
      out.faders['390x844'] = await faders(pp);
      await shot(pp, 'dock-mixer-phone-390x844.png');
      if (shots) {
        await pp.click('.docktab[data-tab="notes"]');
        await pp.dblclick('.clip[data-name="Chords"]');
        await pp.waitForTimeout(800);
        await shot(pp, 'dock-notes-phone-390x844.png');
      }
      await pctx.close();
    }
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
