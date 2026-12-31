// A recording that ends by itself in the Flow UI (record_many_tracks_flow in
// run_tests.py): opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) and prints "ready"; the test then lets a
// recording fail. The status line says why, on the desktop and at phone size
// (the window that asks first gets the answer, so both are the same page).
//   node tests/record_ended_check.js --port <port> [--shot <dir>]
// Output: "ready", then one JSON line {desktop, phone, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = name => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const shot = arg('shot');

  try {
    const page = await (await browser.newContext({ viewport: { width: 1366, height: 768 } })).newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    await page.waitForSelector('.ltrow[data-name="T0"]', { timeout: 30000 });
    console.log('ready');
    await page.waitForFunction(() => document.querySelector('#status .msg')?.textContent.includes('ended before'), null, { timeout: 40000 });

    for (const [size, width, height] of [['desktop', 1366, 768], ['phone', 390, 844]]) {
      await page.setViewportSize({ width, height });
      await page.waitForTimeout(500);
      out[size] = await page.evaluate(() => {
        const m = document.querySelector('#status .msg'), r = m.getBoundingClientRect();
        return r.width > 0 && r.top >= 0 && r.bottom <= innerHeight ? m.textContent : 'not visible: ' + m.textContent;
      });
      if (shot) await page.screenshot({ path: path.join(shot, `agent-daw-record-ended-${size}.png`) });
    }
  } catch (e) { out.errors.push(String(e)); }

  console.log(JSON.stringify(out));
  await browser.close();
})();
