// An effect from the search goes to the track clicked last
// (search_effect_track_flow in run_tests.py). Headless Chromium (playwright,
// NODE_PATH), test project "track-window": click the heads of the tracks in
// --clicks in turn, Ctrl+K, type the plugin, Enter on its hit.
//   node tests/search_effect_track_check.js --port <port> --clicks Guitar,Keys --plugin Chorus [--width w --height h] [--shot <file>]
// Output: one JSON line {ops, status, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), width = +arg('width', 1366), height = +arg('height', 768), shot = arg('shot');
const clicks = arg('clicks').split(','), plugin = arg('plugin');

(async () => {
  const browser = await chromium.launch();
  const out = { ops: [], errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let b = {};
      try { b = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (['addPlugin', 'connect', 'setChain'].includes(b.op)) out.ops.push(b);
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(800);
    for (const name of clicks) {
      await page.click(`.ltrow[data-name="${name}"] .ltname`);
      await page.waitForSelector(`.ltrow.sel[data-name="${name}"]`, { timeout: 5000 });
      await page.waitForTimeout(400);
      await page.keyboard.press('Escape');   // the track window
      await page.waitForTimeout(300);
    }
    await page.keyboard.press('Control+k');
    await page.waitForFunction(() => document.activeElement && document.activeElement.id === 'paletteInput', null, { timeout: 5000 });
    await page.keyboard.type(plugin);
    const sel = `#paletteList .phit[data-kind="plugin"][data-title="${plugin}"]`;
    await page.waitForSelector(sel, { timeout: 15000 });
    await page.waitForTimeout(300);
    const idx = await page.evaluate(s => [...document.querySelectorAll('#paletteList .phit')].indexOf(document.querySelector(s)), sel);
    for (let i = 0; i < idx; i++) await page.keyboard.press('ArrowDown');
    await page.keyboard.press('Enter');
    await page.waitForFunction(p => new RegExp('added ' + p + '|' + p + ' not added').test((document.querySelector('#status .msg') || {}).textContent),
                               plugin, { timeout: 15000 });
    out.status = await page.evaluate(() => (document.querySelector('#status .msg') || {}).textContent);
    await page.waitForTimeout(800);
    if (shot) await page.screenshot({ path: shot });
  } catch (e) { out.errors.push(String(e).split('\n')[0]); }
  await browser.close();
  console.log(JSON.stringify(out));
})();
