// Capture automation in the Flow UI (capture_automation_flow in run_tests.py):
// headless Chromium (playwright, NODE_PATH) with the test project
// "capture-automation" open. The button is off at first; play, drag the lane
// fader of the track, stop, click the button: the lane has a curve, the
// status line names it, the button is off again; Undo in the status line
// takes the curve back.
//   node tests/capture_automation_check.js --port <port> --track <name> [--shots <dir>]
// Output: one JSON line {offFirst, onAfterMove, stillPlaying, ops, curve, status,
// offAfter, undone, phone, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = arg('track');
const shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], ops: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', r => {
      if (!r.url().endsWith('/command')) return;
      const op = JSON.parse(r.postData() || '{}').op;
      if (['captureAutomation', 'setAutomation', 'automationRecord', 'undo'].includes(op)) out.ops.push(op);
    });
    const shot = async (name) => { if (shots) await page.screenshot({ path: shots + '/' + name + '.png' }); };
    const off = () => page.evaluate(() => document.querySelector('#autoCapBtn').disabled);
    const curve = () => page.evaluate(t => (lastState.automation || []).some(a => a.param === 't'
      + lastState.trackList.findIndex(x => x.name === t) + '.volume'), track);
    const sel = '.autorow[data-name="' + track + '"] input[type=range]';
    await page.goto(`http://127.0.0.1:${port}/ui`);
    const aBtn = '.ltrow[data-name="' + track + '"] .autobtn';
    await page.waitForSelector(aBtn, { timeout: 30000 });
    await page.waitForTimeout(800);
    if (!await page.$(sel)) await page.click(aBtn);
    await page.waitForSelector(sel, { timeout: 10000 });
    await page.waitForTimeout(300);
    out.offFirst = await off();

    await page.click('#playBtn');
    await page.waitForTimeout(700);
    const box = await page.locator(sel).first().boundingBox();
    const k = await page.evaluate(s => { const el = document.querySelector(s); return (el.value - el.min) / (el.max - el.min); }, sel);
    const x0 = box.x + 5 + k * (box.width - 10), y = box.y + box.height / 2;
    const left = Math.min(50, x0 - box.x - 2);
    await page.mouse.move(x0, y);
    await page.mouse.down();
    for (let i = 1; i <= 25; i++) { await page.mouse.move(x0 - left * i / 25, y); await page.waitForTimeout(40); }
    await page.mouse.up();
    await page.waitForFunction(() => !document.querySelector('#autoCapBtn').disabled, null, { timeout: 5000 }).catch(() => {});
    out.onAfterMove = !await off();
    out.stillPlaying = await page.evaluate(() => playOn);
    await page.click('#playBtn');
    await page.waitForTimeout(1200);
    out.curveBefore = await curve();
    await shot('desktop-before');
    await page.click('#autoCapBtn');
    await page.waitForFunction(() => (lastState.automation || []).length > 0, null, { timeout: 5000 }).catch(() => {});
    await page.waitForTimeout(500);
    out.curve = await curve();
    out.status = await page.evaluate(() => document.body.innerText.split('\n').find(l => l.includes('captured automation')) || '');
    out.offAfter = await off();
    await shot('desktop-after');

    await page.getByRole('button', { name: 'Undo', exact: true }).last().click();
    await page.waitForFunction(() => !(lastState.automation || []).length, null, { timeout: 5000 }).catch(() => {});
    out.undone = !await curve();

    // Phone: shown or an entry of ⋯
    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(500);
    out.phone = await page.evaluate(() => document.querySelector('#autoCapBtn').getClientRects().length ? 'bar' : 'folded');
    if (out.phone === 'folded') {
      await page.click('#moreBtn');
      await page.waitForTimeout(300);
      out.phoneEntry = await page.evaluate(() => document.body.innerText.includes('Capture automation'));
    }
    await shot('phone');
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();
