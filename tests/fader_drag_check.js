// Drag the volume fader in the A lane of a track while the first value opens
// an auto node (automation_record_branch_flow in run_tests.py). Opens the UI
// of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// with the test project "automation-record" open, presses the fader at its
// knob and moves it left in small steps, then back a bit. The redraw for the
// new node waits for the release: the pressed slider stays the same element
// and follows the mouse to the end of the drag.
//   node tests/fader_drag_check.js --port <port> --track <name>
// Output: one JSON line {start, min, end, sameElement, replacedAfter, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = arg('track');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const row = '.autorow[data-name="' + track + '"]';
    const sel = row + ' input[type=range]';
    await page.goto(`http://127.0.0.1:${port}/ui`);
    const aBtn = '.ltrow[data-name="' + track + '"] .autobtn';
    await page.waitForSelector(aBtn, { timeout: 30000 });
    await page.waitForTimeout(800);
    if (!await page.$(row)) await page.click(aBtn);
    await page.waitForSelector(sel, { timeout: 10000 });
    await page.waitForTimeout(300);

    const box = await page.locator(sel).first().boundingBox();
    const k = await page.evaluate(s => { const el = document.querySelector(s); window.__fader = el;
      return (el.value - el.min) / (el.max - el.min); }, sel);
    out.start = await page.evaluate(() => +window.__fader.value);
    const x0 = box.x + 5 + k * (box.width - 10), y = box.y + box.height / 2;
    await page.mouse.move(x0, y);
    await page.mouse.down();
    // 40 steps left over 2 s: the first value opens the node, its redraw comes meanwhile
    const left = Math.min(50, x0 - box.x - 2);
    for (let i = 1; i <= 40; i++) { await page.mouse.move(x0 - left * i / 40, y); await page.waitForTimeout(50); }
    out.min = await page.evaluate(() => +window.__fader.value);
    for (let i = 1; i <= 10; i++) { await page.mouse.move(x0 - left + left * 0.4 * i / 10, y); await page.waitForTimeout(50); }
    out.end = await page.evaluate(() => +window.__fader.value);
    out.sameElement = await page.evaluate(s => document.querySelector(s) === window.__fader, sel);
    await page.mouse.up();
    await page.waitForTimeout(1500);
    out.replacedAfter = await page.evaluate(s => document.querySelector(s) !== window.__fader, sel);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();
