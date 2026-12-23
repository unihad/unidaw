// Batch export with many nodes (batch_pick_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) at 1600x757 with a song tree of 23 nodes (two favorite paths)
// and opens the export popover: the rows of "Pick nodes…" keep their own
// height and do not overlap, the list scrolls, a click on the row of node 20
// ticks exactly that node; "Batch export" sends the chosen nodes to
// renderBatch (intercepted, nothing is rendered) — for "Favorite nodes" and
// "This + favorites" only the ends of the favorite paths.
//   node tests/batch_pick_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], sent: {} };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1600, height: 757 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
    // renderBatch is answered here: the test only needs the nodes the UI sends
    let mode = null;
    await page.route('**/command', async route => {
      let body = {};
      try { body = JSON.parse(route.request().postData() || '{}'); } catch (e) {}
      if (body.op !== 'renderBatch') return route.continue();
      out.sent[mode] = body.nodes;
      await route.fulfill({ status: 200, contentType: 'application/json',
                            body: JSON.stringify({ ok: true, renders: [], failed: [], dir: body.dir, renderSec: 0, version: 0 }) });
    });
    await page.goto(url);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && tree.nodes && tree.nodes.length >= 23, null, { timeout: 30000 });
    await page.waitForSelector('#renderBtn', { state: 'visible', timeout: 30000 });
    await page.waitForTimeout(500);

    const openExport = async () => {
      if (!(await page.$('#swatchPop'))) await page.click('#renderBtn');
      await page.waitForSelector('#swatchPop .batchpick', { state: 'attached', timeout: 10000 });
    };
    const nodesSel = () => page.locator('#swatchPop select').filter({ has: page.locator('option[value="pick"]') });
    await openExport();
    await nodesSel().selectOption('pick');
    await page.waitForTimeout(200);

    // Rows: own height, no overlap, checkbox inside its row; the list scrolls
    out.rows = await page.evaluate(() => {
      const list = document.querySelector('#swatchPop .batchpick');
      const labs = [...list.querySelectorAll('label')];
      const fs = parseFloat(getComputedStyle(list).fontSize);
      let overlap = 0, low = 0, boxOut = 0;
      labs.forEach((l, i) => {
        const r = l.getBoundingClientRect();
        if (r.height < fs * 1.3) low++;
        if (i && r.top < labs[i - 1].getBoundingClientRect().bottom - 0.5) overlap++;
        const b = l.querySelector('input').getBoundingClientRect();
        if (b.top < r.top - 0.5 || b.bottom > r.bottom + 0.5) boxOut++;
      });
      return { count: labs.length, overlap, low, boxOut, scrolls: list.scrollHeight > list.clientHeight + 1,
               height: Math.round(list.getBoundingClientRect().height) };
    });
    await shot('batch-pick-desktop.png');

    // A click on the row of node 20 ticks node 20 (and only it besides the current one)
    const row20 = page.locator('#swatchPop .batchpick label', { hasText: /^#20 / });
    await row20.scrollIntoViewIfNeeded();
    await row20.click();
    out.ticked = await page.evaluate(() => [...document.querySelectorAll('#swatchPop .batchpick label')]
      .filter(l => l.querySelector('input').checked).map(l => +l.textContent.match(/^#(\d+)/)[1]));
    await shot('batch-pick-desktop-20.png');

    const batchBtn = page.locator('#swatchPop button', { hasText: /^Batch export$/ });
    for (const m of ['pick', 'fav', 'both']) {
      await openExport();
      if (m !== 'pick') await nodesSel().selectOption(m);
      mode = m;
      await batchBtn.click();
      await page.waitForTimeout(600);
    }

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(400);
      // on the phone Export sits in the ⋯ menu — the screenshot only needs the popover
      if (!(await page.$('#swatchPop'))) await page.evaluate(() => doRender());
      await page.waitForSelector('#swatchPop .batchpick', { state: 'attached', timeout: 10000 });
      await nodesSel().selectOption('pick');
      await page.locator('#swatchPop .batchpick').scrollIntoViewIfNeeded();
      await page.waitForTimeout(300);
      await shot('batch-pick-phone.png');
    }
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
