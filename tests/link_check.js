// The section Ableton Link of the settings (ableton_link_flow in run_tests.py):
// headless Chromium (playwright, NODE_PATH) at 1366 x 768 and phone size
// enables Link, starts the test app, waits until the status shows it by
// itself, sets the session tempo, ticks both switches and disables Link.
//   node tests/link_check.js --port <port> [--shots <folder>]
// Output: one JSON line {desktop, phone, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), shots = arg('shots');
const SIZES = { desktop: { width: 1366, height: 768 }, phone: { width: 390, height: 844 } };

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
      if (body.op === 'abletonLink' && Object.keys(body).length > 1) sent.push(body);
    });
    const status = () => page.textContent('#linkStatus');
    const until = (text) => page.waitForFunction(t => (document.querySelector('#linkStatus') || {}).textContent?.includes(t), text, { timeout: 10000 });
    try {
      await page.goto(`http://127.0.0.1:${port}/ui`);
      await page.waitForSelector('#audioBtn', { state: 'attached', timeout: 30000 });
      await page.waitForTimeout(800);
      await page.evaluate(() => document.querySelector('#audioBtn').click());   // folded into the menu on the phone
      await page.waitForSelector('#linkStatus', { timeout: 10000 });
      o.off = await status();
      await page.selectOption('select[name="linkEnabled"]', '1');
      await until('No other app');
      o.alone = await status();
      await page.waitForTimeout(700);
      await page.click('#linkTestBtn');
      await page.mouse.move(5, 5);
      await page.evaluate(() => document.activeElement && document.activeElement.blur());
      await until('132 BPM');
      o.joined = await status();
      const tempo = 'input[name="linkTempo"]:not([disabled])';
      await page.waitForSelector(tempo, { timeout: 5000 });
      o.tempoOn = true;
      await page.locator('#setLink').scrollIntoViewIfNeeded();
      o.inside = await page.evaluate(() => {
        const s = document.querySelector('#setLink');
        return [...s.querySelectorAll('select, input, button, .setval')].every(e => {
          const b = e.getBoundingClientRect();
          return b.left >= 0 && b.right <= innerWidth && b.width > 0;
        });
      });
      if (shots) await page.screenshot({ path: `${shots}/ableton-link-${size}.png` });
      sent = [];
      await page.fill(tempo, '125');
      await page.press(tempo, 'Tab');
      await until('125 BPM');
      o.after = await status();
      o.tempoSent = sent.slice(); sent = [];
      for (const name of ['linkStartStop', 'linkLead']) {
        await page.click(`input[name="${name}"]`);
        await page.waitForFunction(n => document.querySelector(`input[name="${n}"]`)?.checked, name, { timeout: 5000 });
        await page.waitForTimeout(300);
      }
      o.boxes = sent.slice();
      await page.evaluate(() => api('abletonLink', { startStop: false, lead: false }));
      await page.selectOption('select[name="linkEnabled"]', '0');
      await until('Disabled');
      o.end = await status();
    } catch (e) {
      out.errors.push(size + ': ' + String(e).split('\n')[0]);
    }
    await page.close();
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
