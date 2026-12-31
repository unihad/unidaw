// Find similar, Presets while the plugin scan runs (find_presets_scanning_flow
// in run_tests.py). Opens the UI of a running unidaw instance that has not
// scanned its plugins yet, in headless Chromium (playwright, NODE_PATH), with the
// test project "find-similar-presets" open: one page at 1366 x 768, one at phone
// size. Each page holds an old plugin list, as after a restart of unidaw. The
// scan starts, Presets is clicked on both: the hint first, the hits by
// themselves after the scan. A plugin keeps the scan running until the file
// --release exists; the script writes it once both pages showed the hint.
//   node tests/find_similar_scanning_check.js --port <port> --release <file> [--shot <png prefix>]
// Output: one JSON line {pages: {<width>: {during, after}}, errors}
const { chromium } = require('playwright');
const fs = require('fs');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), shot = arg('shot'), release = arg('release');

(async () => {
  const browser = await chromium.launch();
  const out = { pages: {}, errors: [] };
  try {
    const pages = [];
    for (const [width, height] of [[1366, 768], [390, 844]]) {
      const page = await browser.newPage({ viewport: { width, height } });
      page.on('pageerror', e => out.errors.push(String(e)));
      await page.goto(`http://127.0.0.1:${port}/ui`);
      await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .clip[data-name="Bass line"]'), null, { timeout: 30000 });
      await page.waitForTimeout(500);
      const b = await page.locator('#linearTracks .clip[data-name="Bass line"]').first().boundingBox();
      await page.mouse.dblclick(b.x + b.width * 0.4, b.y + b.height / 2);
      await page.waitForFunction(() => shown('audioed') && !!document.querySelector('#aeView .aeclip svg.wave'), null, { timeout: 15000 });
      await page.waitForTimeout(300);
      await page.click('#aeSimilar');
      await page.waitForFunction(() => { const l = document.querySelector('#similarList'); return l && l.children.length && !/^searching/.test(l.textContent); }, null, { timeout: 60000 });
      await page.evaluate(() => { pluginCatalog = []; });
      pages.push([width, page]);
    }
    const win = (page) => page.evaluate(() => {
      const p = document.querySelector('#similarPop'), r = p.getBoundingClientRect();
      return { rows: [...p.querySelectorAll('.samplerow')].map(x => x.dataset.name), list: p.querySelector('#similarList').textContent,
               foot: p.querySelector('#similarFoot').textContent,
               inside: r.left >= 0 && r.top >= 0 && r.right <= innerWidth && r.bottom <= innerHeight };
    });
    await pages[0][1].evaluate(() => { api('listPlugins', {}, false); });
    await pages[0][1].waitForTimeout(500);
    for (const [, page] of pages) await page.evaluate(() => document.querySelector('#similarPresets').click());
    for (const [width, page] of pages) {
      await page.waitForFunction(() => { const l = document.querySelector('#similarList'); return l.children.length && !/^searching/.test(l.textContent); }, null, { timeout: 60000 });
      out.pages[width] = { during: await win(page) };
      if (shot) await page.screenshot({ path: shot + '-' + width + '-scanning.png' });
    }
    if (release) fs.writeFileSync(release, '');
    for (const [width, page] of pages) {
      await page.waitForFunction(() => document.querySelector('#similarList .samplerow') && !/Still scanning/.test(document.querySelector('#similarPop').textContent), null, { timeout: 120000 });
      out.pages[width].after = await win(page);
      if (shot) await page.screenshot({ path: shot + '-' + width + '-done.png' });
    }
  } catch (e) {
    out.errors.push(String(e).split('\n').slice(0, 3).join(' '));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
