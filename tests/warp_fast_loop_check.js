// "Warp to beats" on a fast drum loop (warp_fast_loop_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), opens the clip in the Audio editor and clicks the button.
//   node tests/warp_fast_loop_check.js --port <port> --track <index> --clip <name> --size <w>x<h>
// Output: one JSON line {ops, status, button, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const [width, height] = arg('size').split('x').map(Number);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], ops: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      const b = JSON.parse(rq.postData() || '{}');
      if (['stretchClip', 'warpClip', 'setClip'].includes(b.op)) { delete b.track; delete b.name; out.ops.push(b); }
    });
    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    const clip = `#linearTracks .ltrow:is([data-track="${arg('track')}"], [data-lane="${arg('track')}"]) .clip[data-name="${arg('clip')}"]`;
    await page.waitForSelector(clip, { timeout: 30000 });
    await page.waitForTimeout(800);
    const c = await page.locator(clip).first().boundingBox();
    await page.mouse.dblclick(c.x + Math.min(c.width / 3, 40), c.y + 6);
    await page.waitForSelector('#aeView .aeclip', { timeout: 10000 });
    await page.click('#aeWarp');
    await page.waitForFunction(() => document.querySelector('#aeWarp').textContent === 'Clear warp', null, { timeout: 10000 }).catch(() => {});
    out.button = await page.textContent('#aeWarp');
    out.status = await page.evaluate(() => (document.querySelector('#status .msg') || {}).textContent || '');
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
