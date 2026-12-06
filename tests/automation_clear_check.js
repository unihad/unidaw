// Clear an automation in the Flow UI (automation_clear_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "automation-clear" open, opens the A lane
// of the track if it is closed, clicks Clear once and then Undo in the status
// line.
//   node tests/automation_clear_check.js --port <port> --track <name> [--shot <png>]
// Output: one JSON line {before, clearOps, after, status, undoOps, restored, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = arg('track');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                  'listAutomatable', 'guideStatus'];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body.op);
    });

    const row = '.autorow[data-name="' + track + '"]';
    const points = () => page.evaluate(r => document.querySelectorAll(r + ' .apt').length, row);

    await page.goto(`http://127.0.0.1:${port}/ui`);
    const aBtn = '.ltrow[data-name="' + track + '"] .autobtn';
    await page.waitForSelector(aBtn, { timeout: 30000 });
    await page.waitForTimeout(800);
    if (!await page.$(row)) await page.click(aBtn);
    await page.waitForSelector(row + ' .autoclr', { timeout: 10000 });
    await page.waitForTimeout(300);
    out.before = await points();
    if (shot) await page.locator(row).screenshot({ path: shot });

    // One click on Clear: no confirmation, the curve is gone
    let k = sent.length;
    await page.click(row + ' .autoclr');
    await page.waitForFunction(r => !document.querySelector(r + ' .apt') && !document.querySelector(r + ' .autoclr'), row, { timeout: 10000 });
    await page.waitForTimeout(300);
    out.clearOps = sent.slice(k);
    out.after = await points();
    out.status = await page.evaluate(() => document.querySelector('#status .msg').textContent);

    // Undo in the status line brings it back
    k = sent.length;
    await page.click('#status .toastbtn');
    await page.waitForFunction(r => document.querySelector(r + ' .apt'), row, { timeout: 10000 });
    await page.waitForTimeout(300);
    out.undoOps = sent.slice(k);
    out.restored = await points();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
