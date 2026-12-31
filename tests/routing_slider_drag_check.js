// Drag a slider in the Routing tab (Simple) — the wet control of a module in
// a chain slot or the level of a send (routing_slider_drag_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH), shows Routing, presses the slider at its
// knob and moves it 30 px left in 30 steps of 40 ms. The chain slot is
// draggable (reorder): the slider must keep the pointer anyway and follow
// the mouse to the release; afterwards the slot is draggable again.
//   node tests/routing_slider_drag_check.js --port <port> --sel <css>
// Output: one JSON line {start, during, end, events, draggableAfter, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const sel = arg('sel');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof showComponent === 'function' && lastState && lastState.ok, null, { timeout: 30000 });
    await page.evaluate(() => showComponent('routing'));
    await page.waitForSelector(sel, { timeout: 10000 });
    await page.waitForTimeout(300);

    const box = await page.locator(sel).first().boundingBox();
    const k = await page.evaluate(s => {
      const el = document.querySelector(s);
      window.__sl = el;
      window.__ev = [];
      const row = el.closest('.chain');
      for (const t of ['dragstart', 'pointercancel']) row.addEventListener(t, () => window.__ev.push(t), true);
      return (el.value - el.min) / (el.max - el.min);
    }, sel);
    out.start = await page.evaluate(() => +window.__sl.value);
    const x0 = box.x + 5 + k * (box.width - 10), y = box.y + box.height / 2;
    await page.mouse.move(x0, y);
    await page.mouse.down();
    for (let i = 1; i <= 30; i++) { await page.mouse.move(x0 - 30 * i / 30, y); await page.waitForTimeout(40); }
    out.during = await page.evaluate(() => +window.__sl.value);
    await page.mouse.up();
    await page.waitForTimeout(1200);
    out.end = await page.evaluate(s => +document.querySelector(s).value, sel);
    out.events = await page.evaluate(() => window.__ev);
    out.draggableAfter = await page.evaluate(s => {
      const slot = document.querySelector(s).closest('.slot');
      return slot ? slot.draggable : null;
    }, sel);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();
