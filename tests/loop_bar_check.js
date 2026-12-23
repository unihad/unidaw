// Loop bar 24 px (loop_bar_flow in run_tests.py). Opens the UI of a running
// unidaw instance in headless Chromium (playwright, NODE_PATH) at 1366x768
// with the test project "loop-bar" open:
// - in the timeline "Pluck loop" shows its restarts but has no loop bar
//   (moving the loop changes what sounds: Audio editor);
// - a double-click opens it in the Audio editor; there the loop bar takes
//   clicks 24 px high, the strip drawn in it stays thin, the clip keeps a
//   body above it;
// - a Ctrl+drag that starts just above the strip (inside the 24 px, outside
//   the strip) sends one loopClip and no copy or move of the clip;
// - a plain drag there sends one loopClip (offset).
//   node tests/loop_bar_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); localStorage.setItem('dawd.clipBarHint', '1'); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    const POLL = ['clipPeaks', 'position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState'];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body.op);
    });
    const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
    const CLIP = '.clip[data-name="Pluck loop"]';
    const BAR = '#aeView .aeclip .cloopbar';
    await page.goto(url);
    await page.waitForSelector(CLIP + ' .cloop', { timeout: 30000 });
    await page.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op: 'guideStop' }) }));
    await page.waitForTimeout(800);
    out.timelineBars = await page.evaluate((c) => document.querySelectorAll(c + ' .cloopbar').length, CLIP);
    // Audio editor: double-click on the body of the clip
    const c = await page.locator(CLIP).boundingBox();
    await page.mouse.dblclick(c.x + c.width / 3, c.y + 6);
    await page.waitForSelector(BAR, { timeout: 10000 });
    await page.waitForTimeout(400);

    // Hit area 24 px, strip 10 px, body above it; a point 18 px above the
    // bottom (above the strip) hits the bar, one just above the bar does not
    const measure = (sel) => page.evaluate((sel) => {
      const bar = document.querySelector(sel); const clip = bar.parentElement;
      const r = bar.getBoundingClientRect(), c = clip.getBoundingClientRect();
      const strip = parseFloat(getComputedStyle(bar, '::before').height);
      const x = r.left + r.width / 2;
      const at = (y) => { const t = document.elementFromPoint(x, y); return !!t && t.closest('.cloopbar') === bar; };
      return { h: Math.round(r.height), strip: Math.round(strip), body: Math.round(r.top - c.top),
               above: at(r.bottom - 18), top: at(r.top + 1), outside: at(r.top - 3) };
    }, sel);
    out.editor = await measure(BAR);
    await shot('loop-bar-editor-1366.png');

    const pps = await page.evaluate((sel) => clipPps(document.querySelector(sel).parentElement), BAR);
    // Drag on the bar 18 px above its bottom (outside the strip): x at 3 s
    // into the clip (between the restarts at 2 and 4 s, off their handles),
    // dx in px; mods = keys held during the drag
    const drag = async (dx, mods) => {
      const r = await page.locator(BAR).boundingBox();
      const x = r.x + 3 * pps, y = r.y + r.height - 18;
      for (const m of mods) await page.keyboard.down(m);
      await page.mouse.move(x, y);
      await page.mouse.down();
      for (let i = 1; i <= 8; i++) await page.mouse.move(x + dx * i / 8, y);
      await page.mouse.up();
      for (const m of mods) await page.keyboard.up(m);
      await page.waitForTimeout(800);
    };
    // Ctrl+drag one bar (2 s) to the left: the loop start moves 2 s into the file
    let k = sent.length;
    await drag(-2 * pps, ['Control']);
    out.ctrl = sent.slice(k);
    await page.waitForSelector(BAR, { timeout: 10000 });
    // Plain drag half a bar to the right: offset
    k = sent.length;
    await drag(1 * pps, []);
    out.plain = sent.slice(k);
    await page.waitForSelector(BAR, { timeout: 10000 });

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(600);
      await shot('loop-bar-phone.png');
    }
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
