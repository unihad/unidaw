// Tempo curve of a recording in the Flow UI (tempo_curve_flow in run_tests.py):
// opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "tempo-curve" open, clicks Tempo in the
// Reference panel, reads the parts and clicks Build sections; then the same
// with Structure.
//   node tests/tempo_curve_check.js --port <port> [--phone] [--shots <dir>]
// Output: one JSON line { head, lines, grid, buttons, ops, status, inside, structure, errors }
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = name => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), shots = arg('shots'), phone = args.includes('--phone');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await (await browser.newContext({ viewport: phone ? { width: 390, height: 844 } : { width: 1366, height: 768 } })).newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const ops = [];
    page.on('request', r => { if (r.url().endsWith('/command')) { try { ops.push(JSON.parse(r.postData()).op); } catch (e) {} } });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.clip', { state: 'attached', timeout: 30000 });
    await page.waitForTimeout(800);
    if (!await page.isVisible('#refTempoBtn')) {
      await page.evaluate(() => showComponent('reference'));
      await page.waitForSelector('#refTempoBtn', { state: 'visible', timeout: 10000 });
    }
    await page.waitForFunction(() => !document.querySelector('#refTempoBtn').disabled, null, { timeout: 10000 });
    await page.click('#refTempoBtn');
    await page.waitForSelector('.tempocurve', { timeout: 30000 });
    Object.assign(out, await page.evaluate(() => {
      const curve = document.querySelector('.tempocurve'), row = curve.parentElement;
      return { head: row.querySelector('b').textContent, lines: [...curve.children].map(x => x.textContent),
               grid: document.querySelector('#refBpm').value,
               buttons: [...row.querySelectorAll('button')].map(b => b.textContent).filter(t => /section|grid|Use/.test(t)) };
    }));
    await page.evaluate(() => document.querySelector('.tempobuild').scrollIntoView({ block: 'center' }));
    out.inside = await page.evaluate(() => {
      const b = document.querySelector('.tempobuild').getBoundingClientRect(), c = document.querySelector('.tempocurve').getBoundingClientRect();
      return b.left >= 0 && b.right <= innerWidth && b.bottom <= innerHeight && c.left >= 0 && c.right <= innerWidth && b.height >= 20;
    });
    if (shots) await page.screenshot({ path: path.join(shots, 'tempo-curve-result' + (phone ? '-phone' : '') + '.png') });
    ops.length = 0;
    await page.click('.tempobuild');
    await page.waitForSelector('.section[data-name="Tempo 3"]', { state: 'attached', timeout: 15000 });
    await page.waitForTimeout(500);
    out.ops = ops.filter(o => ['batch', 'addSection', 'updateSection', 'updateReference'].includes(o));
    out.status = await page.evaluate(() => document.querySelector('#status').textContent);
    await page.evaluate(() => document.querySelector('.section[data-name="Tempo 2"]').scrollIntoView({ inline: 'center' }));
    await page.waitForTimeout(300);
    if (shots) await page.screenshot({ path: path.join(shots, 'tempo-curve-sections' + (phone ? '-phone' : '') + '.png') });

    // Structure: names the tempos, sets no steady grid, builds the parts
    if (!await page.isVisible('#refStructBtn')) await page.evaluate(() => showComponent('reference'));
    await page.click('#refStructBtn');
    await page.waitForSelector('.structbuild', { timeout: 30000 });
    out.structure = await page.evaluate(() => {
      const b = document.querySelector('.structbuild');
      b.parentElement.scrollIntoView({ block: 'start' });
      return { info: b.parentElement.querySelector('.dim:not(.meta)').textContent, row: b.parentElement.textContent.slice(0, 300), grid: document.querySelector('#refBpm').value };
    });
    if (shots) await page.screenshot({ path: path.join(shots, 'tempo-curve-structure' + (phone ? '-phone' : '') + '.png') });
    const had = await page.evaluate(() => lastState.sections.map(s => s.name));
    await page.click('.structbuild');
    await page.waitForFunction(n => lastState.sections.length > n, had.length, { timeout: 15000 });
    await page.waitForTimeout(500);
    Object.assign(out.structure, await page.evaluate(h => ({ names: lastState.sections.map(s => s.name).filter(n => !h.includes(n)),
                                                             status: document.querySelector('#status').textContent }), had));
  } catch (e) { out.errors.push(String(e).slice(0, 600)); }
  console.log(JSON.stringify(out));
  await browser.close();
})();
