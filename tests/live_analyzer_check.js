// Live analyzer in the Flow UI (live_analyzer_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "live-analyzer" open: adds Spectrum,
// Goniometer and Loudness from the Layout menu, puts them side by side below
// the timeline, presses play and checks that all three draw; the goniometer
// on Bass reads about +1; after stop all three are idle again. Needs an audio
// output (playback). --shots <dir> keeps desktop and phone screenshots.
//   node tests/live_analyzer_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;
const COMPS = ['spectrum', 'goniometer', 'loudness'];
const ROOTS = ['#spectrumStrip', '#gonioStrip', '#loudStrip'];

const idle = page => page.evaluate(r => r.map(s => document.querySelector(s + ' .livebox').classList.contains('idle')), ROOTS);
// Lit pixels per canvas (anything drawn beyond the empty background)
const inked = page => page.evaluate(() => ['#specCanvas', '#gonioCanvas', '#loudCanvas'].map(id => {
  const c = document.querySelector(id);
  if (!c.width || !c.height) return 0;
  const d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data;
  let n = 0;
  for (let i = 3; i < d.length; i += 4) if (d[i] > 0) n++;
  return n;
}));

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1400, height: 900 } });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(url);
    await page.waitForSelector('.ltrow[data-name="Bass"]', { timeout: 30000 });
    await page.waitForTimeout(800);

    // Add the three from the Layout menu
    out.menuAdds = [];
    for (const c of COMPS) {
      await page.click('#layoutBtn');
      await page.click(`#layoutMenu [data-add="${c}"]`);
      await page.waitForTimeout(200);
      if (await page.evaluate(id => shown(id), c)) out.menuAdds.push(c);
    }
    // Side by side below the timeline (the layout of the window, as a drag would leave it)
    await page.evaluate(() => {
      const ana = ['spectrum', 'goniometer', 'loudness'];
      for (const a of layoutAreas()) {
        a.tabs = a.tabs.filter(t => !ana.includes(t));
        if (!a.tabs.includes(a.active)) a.active = a.tabs[0];
      }
      const tl = areaOf('timeline');
      const p = layoutParent(tl);
      p.parent.children[p.index] = { split: 'column', sizes: [55, 45], children: [
        tl, { split: 'row', sizes: [40, 25, 35], children: ana.map(t => ({ tabs: [t] })) }] };
      layout = layoutNormalize(layout);
      layoutChanged();
    });
    await page.waitForTimeout(400);
    out.idleBefore = await idle(page);

    // Play: all three draw
    await page.click('#playBtn');
    await page.waitForTimeout(3600);   // short-term LUFS needs 3 s
    // ... of audio: under load playback starts late or the poll lags, so wait
    // until S shows a number instead of reading after a fixed time
    await page.waitForFunction(() => /S-?\d/.test(document.querySelector('#loudNums').textContent.replace(/\s+/g, '')),
                               null, { timeout: 15000 }).catch(() => {});
    out.idlePlaying = await idle(page);
    out.inked = await inked(page);
    out.corr = await page.textContent('#corrVal');
    out.loud = (await page.textContent('#loudNums')).replace(/\s+/g, '');
    if (shots) await page.screenshot({ path: path.join(shots, 'agent-daw-live-analyzer-desktop.png') });

    // Goniometer on Bass: mono
    await page.selectOption('#gonioSrc', 'Bass');
    // The tap of the track needs a few blocks after it is attached, and the
    // display shows Main until then — under load longer than a fixed wait
    await page.waitForFunction(() => parseFloat(document.querySelector('#corrVal').textContent) >= 0.95,
                               null, { timeout: 10000 }).catch(() => {});
    out.bassCorr = await page.textContent('#corrVal');

    // Phone: only the main column — Goniometer as the active tab there
    if (shots) {
      const phone = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
      const pp = await phone.newPage();
      pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
      await pp.goto(url);
      await pp.waitForSelector('.ltrow[data-name="Bass"]', { timeout: 30000 });
      await pp.evaluate(() => {
        const ana = ['spectrum', 'goniometer', 'loudness'];
        for (const a of layoutAreas()) {
          a.tabs = a.tabs.filter(t => !ana.includes(t));
          if (!a.tabs.includes(a.active)) a.active = a.tabs[0];
        }
        const tl = areaOf('timeline');
        tl.tabs.push('goniometer', 'spectrum', 'loudness');
        tl.active = 'goniometer';
        layout = layoutNormalize(layout);
        layoutChanged();
      });
      await pp.waitForTimeout(1500);
      await pp.screenshot({ path: path.join(shots, 'agent-daw-live-analyzer-phone.png') });
      await phone.close();
    }

    // Stop: idle again
    await page.click('#playBtn');
    await page.waitForTimeout(600);
    out.idleAfter = await idle(page);
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
