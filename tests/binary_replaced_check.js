// Hint "unidaw was rebuilt" in the Flow UI (binary_replaced_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH), waits for a few polls of GET /progress
// and reads the hint bar.
//   node tests/binary_replaced_check.js --port <port> [--shot <png>]
// Output: one JSON line {visible, text, errors}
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
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('#rebuiltBar', { state: 'attached', timeout: 30000 });
    await page.waitForTimeout(2500);   // the page polls /progress once per second
    out.visible = await page.isVisible('#rebuiltBar');
    out.text = await page.evaluate(() => document.querySelector('#rebuiltBar').textContent);
    if (shot) await page.screenshot({ path: shot });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
