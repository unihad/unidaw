// A slower tempo cuts off no notes: what the status line says
// (section_tempo_notes_flow in run_tests.py). Opens the UI of a running unidaw
// instance in headless Chromium (playwright, NODE_PATH) with A (2 bars at 120,
// 8 notes) and B (own 90): 60 BPM in the tempo popover of A, Undo, A dragged
// behind B, Undo, the left edge of B dragged into A, Undo (the drags on the
// desktop only).
//   node tests/section_tempo_notes_check.js --port <port> [--shots <dir>]
// Output: one JSON line {desktop, phone, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port');
const shots = arg('shots');

const run = async (browser, viewport, name, out) => {
  const page = await browser.newPage({ viewport });
  page.on('pageerror', e => out.errors.push(name + ': ' + e));
  const A = '#linearSections .section[data-name="A"]', B = '#linearSections .section[data-name="B"]';
  const status = () => page.evaluate(() => document.querySelector('#status .msg').textContent);
  const end = (t) => page.waitForFunction(t => Math.abs(lastState.sections[lastState.sections.length - 1].end - t) < 0.01, t, { timeout: 10000 });
  const shot = (n) => shots ? page.screenshot({ path: `${shots}/section-tempo-${n}-${name}.png` }) : null;
  const res = {};
  await page.goto(`http://127.0.0.1:${port}/ui`);
  await page.waitForSelector(B, { timeout: 30000 });
  await page.waitForTimeout(800);
  const full = await page.evaluate(() => lastState.sections[1].end);

  await page.evaluate(s => document.querySelector(s).click(), A + ' .sectempo');
  await page.fill('#swatchPop input[type=number]', '60');
  await page.click('#swatchPop .primary');
  await end(full + 4);
  await page.waitForFunction(() => /60 BPM/.test(document.querySelector('#status .msg').textContent), null, { timeout: 5000 });
  res.tempo = await status();
  await page.waitForTimeout(400);
  await shot('60');
  await page.evaluate(() => document.querySelector('#undoBtn').click());
  await end(full);

  if (name === 'desktop') {
    await page.waitForTimeout(400);
    const a = await page.locator(A).boundingBox(), b = await page.locator(B).boundingBox();
    await page.mouse.move(a.x + 14, a.y + 14);
    await page.mouse.down();
    await page.mouse.move(b.x + b.width / 2, a.y + 14, { steps: 8 });
    await page.mouse.move(b.x + b.width + 20, a.y + 14, { steps: 4 });
    await page.mouse.up();
    await end(full + 4 / 3);
    await page.waitForFunction(() => /^moved/.test(document.querySelector('#status .msg').textContent), null, { timeout: 5000 });
    res.move = await status();
    await page.waitForTimeout(400);
    await shot('moved');
    await page.evaluate(() => document.querySelector('#undoBtn').click());
    await end(full);

    await page.waitForTimeout(400);
    const from = await page.locator(B).boundingBox(), sa = await page.locator(A).boundingBox();
    await page.mouse.move(from.x + 3, from.y + 14);
    await page.mouse.down();
    await page.mouse.move(sa.x + sa.width / 2 + 3, from.y + 14, { steps: 8 });
    await page.mouse.up();
    await page.waitForFunction(() => /^"B": /.test(document.querySelector('#status .msg').textContent), null, { timeout: 5000 });
    res.border = await status();
    await end(full + 2 / 3);   // 4 beats of A at 90 instead of 120
    await page.waitForTimeout(400);
    await shot('border');
    await page.evaluate(() => document.querySelector('#undoBtn').click());
    await end(full);
  }
  out[name] = res;
  await page.close();
};

(async () => {
  const out = { errors: [] };
  const browser = await chromium.launch();
  try {
    await run(browser, { width: 1366, height: 768 }, 'desktop', out);
    await run(browser, { width: 390, height: 844 }, 'phone', out);
  } catch (e) { out.errors.push(String(e)); }
  await browser.close();
  console.log(JSON.stringify(out));
})();
