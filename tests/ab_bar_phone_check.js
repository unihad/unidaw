// The A/B bar of the song tree lies inside the window (ab_bar_phone_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH), at 390x844 like a phone and at 1366x768:
// A/B on, every node prepared by a click in the tree; then the bar and each of
// its controls lie inside the window, nothing covers them, none overlap, and a
// click on ✕ closes the bar.
//   node tests/ab_bar_phone_check.js --port <port> --nodes <id,id,…> [--shots <dir>]
// Output: one JSON line
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), nodes = arg('nodes').split(',').map(Number), shots = arg('shots');

const measure = page => page.evaluate(() => {
  const bar = document.querySelector('#abBar');
  const W = document.documentElement.clientWidth, H = window.innerHeight;
  const inside = r => r.left >= 0 && r.top >= 0 && r.right <= W + 0.5 && r.bottom <= H + 0.5;
  const els = [...bar.querySelectorAll('button, input, b, #abTime')];
  const name = el => el.id || el.textContent;
  const rects = els.map(el => el.getBoundingClientRect());
  const overlap = [];
  rects.forEach((a, i) => rects.forEach((b, k) => {
    if (i < k && Math.min(a.right, b.right) - Math.max(a.left, b.left) > 0.5 && Math.min(a.bottom, b.bottom) - Math.max(a.top, b.top) > 0.5)
      overlap.push(name(els[i]) + ' / ' + name(els[k]));
  }));
  const r = bar.getBoundingClientRect();
  return {
    bar: [r.left, r.top, r.right, r.bottom].map(Math.round), barInside: inside(r),
    controls: els.map(name), overlap,
    outside: els.filter((el, i) => !inside(rects[i])).map(name),
    covered: els.filter((el, i) => {
      const hit = document.elementFromPoint(rects[i].left + rects[i].width / 2, rects[i].top + rects[i].height / 2);
      return !hit || !el.contains(hit);
    }).map(name),
    slider: Math.round(document.querySelector('#abPos').getBoundingClientRect().width),
    pageWidth: document.documentElement.scrollWidth, width: W,
  };
});

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    for (const [name, w, h] of [['phone', 390, 844], ['desktop', 1366, 768]]) {
      const phone = name === 'phone';
      const ctx = await browser.newContext({ viewport: { width: w, height: h }, isMobile: phone, hasTouch: phone });
      const page = await ctx.newPage();
      page.on('pageerror', e => out.errors.push(name + ': ' + e));
      await page.goto(`http://127.0.0.1:${port}/ui`);
      await page.waitForSelector(`.node[data-node="${nodes[0]}"]`, { state: 'attached', timeout: 30000 });
      await page.waitForTimeout(800);
      if (phone) await page.click('#sideBtn');   // the song tree is in the side panel
      await page.click('#abBtn');
      const m = out[name] = {};
      await page.waitForFunction(() => compareActive === tree.current, null, { timeout: 60000 });
      m.one = await measure(page);
      for (const id of nodes) {
        await page.locator(`.node[data-node="${id}"]`).click({ position: { x: 4, y: 4 } });
        await page.waitForFunction(i => compareActive === i, id, { timeout: 60000 });
      }
      m.all = await measure(page);
      if (shots) await page.screenshot({ path: path.join(shots, `agent-daw-ab-bar-${name}.png`) });
      await page.click('#abBar button[title="Leave A/B"]', { timeout: 5000 });
      m.closed = await page.evaluate(() => !compareOn && !document.querySelector('#abBar').getClientRects().length);
      await ctx.close();
    }
  } catch (e) { out.errors.push(String(e)); }
  await browser.close();
  console.log(JSON.stringify(out));
})();
