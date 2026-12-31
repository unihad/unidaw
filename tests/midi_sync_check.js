// MTC rate in the section MIDI sync of the settings (midi_sync_flow in
// run_tests.py): headless Chromium (playwright, NODE_PATH) at 1366 x 768 and
// phone size — greyed out with the port Off, on after choosing the port,
// 25 fps sends exactly one midiSync, a reload keeps it, back to 24 and Off.
// Then the port conflict with Sync in, both ways: the field goes back, the
// reason stands in the section and is not covered, its button sets the port.
//   node tests/midi_sync_check.js --port <port> [--shots <folder>]
// Output: one JSON line {desktop, phone, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), shots = arg('shots');
const SIZES = { desktop: { width: 1366, height: 768 }, phone: { width: 390, height: 844 } };
const PORT = 'select[name="midiSyncPort"]', FPS = 'select[name="midiSyncFps"]';

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  for (const [size, viewport] of Object.entries(SIZES)) {
    const o = out[size] = {};
    const page = await browser.newPage({ viewport });
    page.on('pageerror', e => out.errors.push(size + ': ' + String(e)));
    let sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'midiSync' && Object.keys(body).length > 1) sent.push(body);
    });
    const open = async () => {
      await page.goto(`http://127.0.0.1:${port}/ui`);
      await page.waitForSelector('#audioBtn', { state: 'attached', timeout: 30000 });
      await page.waitForTimeout(800);
      await page.evaluate(() => document.querySelector('#audioBtn').click());   // folded into the menu on the phone
      await page.waitForSelector(FPS, { timeout: 10000 });
    };
    const rate = (v, on) => page.waitForFunction(([s, v, on]) => {
      const e = document.querySelector(s);
      return e && e.value === v && !e.disabled === on;
    }, [FPS, v, on], { timeout: 5000 });
    try {
      await open();
      o.options = await page.$$eval(FPS + ' option', l => l.map(e => e.textContent));
      await rate('24', false);
      await page.selectOption(PORT, 'Midi Through Port-0');
      await rate('24', true);
      sent = [];
      await page.selectOption(FPS, '25');
      await page.waitForFunction(() => document.body.innerText.includes('MTC rate 25 fps'), null, { timeout: 5000 });
      o.sent = sent.slice();
      await open();
      await rate('25', true);
      await page.locator(FPS).scrollIntoViewIfNeeded();
      o.inside = await page.$eval(FPS, e => { const b = e.getBoundingClientRect(); return b.left >= 0 && b.right <= innerWidth && b.width > 40; });
      if (shots) await page.screenshot({ path: `${shots}/mtc-rate-${size}.png` });
      await page.selectOption(FPS, '24');
      await rate('24', true);
      await page.selectOption(PORT, '');
      await rate('24', false);
      const LOOP = 'Midi Through Port-0', CHASE = 'select[name="midiChasePort"]';
      const is = (sel, v) => page.waitForFunction(([s, v]) => (document.querySelector(s) || {}).value === v, [sel, v], { timeout: 5000 });
      const refused = async (id) => {
        await page.waitForSelector('#' + id + 'Fix', { timeout: 5000 });
        await page.locator('#' + id + 'Fix').scrollIntoViewIfNeeded();
        return page.evaluate((id) => {
          const seen = [id, id + 'Fix'].every(i => {
            const e = document.getElementById(i), b = e.getBoundingClientRect();
            return b.left >= 0 && b.right <= innerWidth && e.contains(document.elementFromPoint(b.x + b.width / 2, b.y + b.height / 2));
          });
          return { text: document.getElementById(id).textContent, seen };
        }, id);
      };
      await page.selectOption(CHASE, LOOP);
      await page.waitForSelector('#midiChaseTestBtn', { timeout: 5000 });
      await page.selectOption(PORT, LOOP);
      o.syncRefused = await refused('midiSyncRefused');
      await is(PORT, '');
      if (shots) await page.screenshot({ path: `${shots}/port-in-use-${size}.png` });
      await page.click('#midiSyncRefusedFix');
      await is(PORT, LOOP); await is(CHASE, ''); await rate('24', true);
      o.syncLineGone = await page.locator('#midiSyncRefused').count() === 0;
      await page.selectOption(CHASE, LOOP);
      o.chaseRefused = await refused('midiChaseRefused');
      await is(CHASE, '');
      await page.click('#midiChaseRefusedFix');
      await is(CHASE, LOOP); await rate('24', false);
      await page.selectOption(CHASE, '');
      await page.waitForSelector('#midiChaseTestBtn', { state: 'detached', timeout: 5000 });
      await page.selectOption(PORT, '');
      await rate('24', false);
      o.end = true;
    } catch (e) {
      out.errors.push(size + ': ' + String(e).split('\n')[0]);
    }
    await page.close();
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
