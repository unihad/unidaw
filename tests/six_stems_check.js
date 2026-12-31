// Six stems in the Flow UI (six_stems_flow in run_tests.py): opens the
// UI of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// with the test project "six-stems" open, selects the clip and clicks ⧈6 once.
//   node tests/six_stems_check.js --port <port> [--width 1366 --height 768] [--shot <prefix>]
//   --job <id>: the click gets this finished job instead of a new separation
// Output: one JSON line {title, inside, sent, clips, status, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const width = +arg('width', 1366), height = +arg('height', 768);
const shot = arg('shot'), job = arg('job');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], sent: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try { const b = JSON.parse(rq.postData() || '{}'); if (['separateStems', 'batch'].includes(b.op)) out.sent.push(b); } catch (e) {}
    });
    await page.route('**/command', route => {
      const b = JSON.parse(route.request().postData() || '{}');
      if (b.op !== 'separateStems') return route.continue();
      route.fulfill({ contentType: 'application/json', body: JSON.stringify({ ok: true, job, status: 'running' }) });
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    const clip = '.ltrow[data-name="Song"] .clip';
    await page.waitForSelector(clip, { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.click(clip, { position: { x: 30, y: 20 } });
    const btn = page.locator('.sixSplitBtn');
    await btn.waitFor({ timeout: 10000 });
    out.title = await btn.getAttribute('title');
    await btn.scrollIntoViewIfNeeded();
    const box = await btn.boundingBox();
    out.inside = !!box && box.x >= 0 && box.x + box.width <= width && box.y >= 0 && box.y + box.height <= height;
    if (shot) await page.screenshot({ path: shot + '-before.png' });
    await btn.click();
    await page.waitForFunction(() => /→ new tracks/.test(document.querySelector('#status').textContent), null, { timeout: 60000 });
    out.status = await page.evaluate(() => document.querySelector('#status').textContent);
    await page.waitForTimeout(500);
    out.clips = await page.evaluate(() => [...document.querySelectorAll('.clip')].map(c => c.dataset.name));
    if (shot) await page.screenshot({ path: shot + '-after.png' });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
