// The built-in MTC test source in the Flow UI (midi_chase_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with Midi Through set as Chase MTC, opens the audio settings,
// clicks "Send test MTC" and waits until the button reads "Send test MTC"
// again (the source ends after 8 s).
//   node tests/midi_chase_check.js --port <port> [--shot <png>]
// Output: one JSON line {label, ops, running, status, playedWhileRunning, back, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'midiChase' && body.test !== undefined) sent.push(body);
    });

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('#audioBtn', { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.click('#audioBtn');
    const btn = '#midiChaseTestBtn';
    await page.waitForSelector(btn, { timeout: 10000 });
    out.label = await page.textContent(btn);
    if (shot) await page.screenshot({ path: shot });

    await page.click(btn);
    await page.waitForFunction(b => (document.querySelector(b) || {}).textContent === 'Stop test MTC', btn, { timeout: 5000 });
    out.ops = sent.slice();
    out.running = await page.textContent(btn);
    out.status = await page.evaluate(() => document.querySelector('#status .msg').textContent);
    // the transport follows: playing while the source runs
    out.playedWhileRunning = false;
    for (let i = 0; i < 30 && !out.playedWhileRunning; ++i) {
      const r = await page.evaluate(() => api('position', {}, false));
      out.playedWhileRunning = !!(r && r.playing);
      await page.waitForTimeout(100);
    }
    await page.waitForFunction(b => (document.querySelector(b) || {}).textContent === 'Send test MTC', btn, { timeout: 15000 });
    out.back = await page.textContent(btn);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
