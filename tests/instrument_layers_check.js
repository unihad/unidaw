// Instrument layers in the Flow UI (instrument_layers_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "instrument-layers" open: + Layer in the
// track window of Keys picks a 4OSC (addLayer), its line takes the highest
// key as a note name (setLayer), a wrong note sends nothing, the check box
// switches the layer off, × (two clicks) removes it.
//   node tests/instrument_layers_check.js --port <port> [--width w --height h] [--shot <png>]
// Output: one JSON line {...results, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const width = +arg('width', 1366);
const height = +arg('height', 768);
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let b = {};
      try { b = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (['addLayer', 'setLayer', 'removeLayer', 'removePlugin', 'setChain', 'pickInstrument', 'connect'].includes(b.op)) sent.push(b);
    });
    const ops = async (fn, wait = 900) => {
      const k = sent.length;
      await fn();
      await page.waitForTimeout(wait);
      return sent.slice(k).map(b => Object.fromEntries(Object.entries(b).filter(([n]) => ['op', 'on', 'highKey', 'name'].includes(n))));
    };
    const box = () => page.evaluate(() => {
      const w = document.querySelector('#trackWin');
      const lines = [...w.querySelectorAll('.layerrow')];
      const r = w.getBoundingClientRect();
      return { names: lines.map(l => l.dataset.name), hi: lines.map(l => l.querySelector('.lkhi').value),
               off: lines.map(l => l.classList.contains('off')),
               heights: lines.map(l => Math.round(l.getBoundingClientRect().height)),
               slots: [...w.querySelectorAll('.chain > .slot .sname')].map(e => e.textContent),
               inside: r.left >= 0 && r.right <= innerWidth + 0.5 && w.scrollWidth <= w.clientWidth + 1 };
    });

    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    const head = '.ltrow[data-name="Keys"]:not(.lanerow) .ltlabel';
    await page.waitForSelector(head, { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.click(head, { position: { x: 20, y: 10 } });
    await page.waitForSelector('#trackWin .addlayer');
    out.before = await page.evaluate(() => document.querySelectorAll('#trackWin .layerrow').length);

    await page.click('#trackWin .addlayer');
    await page.waitForSelector('.instrlist button:not([disabled])', { timeout: 60000 });
    out.add = await ops(() => page.click('.instrlist button:text-is("4OSC")'));
    await page.waitForSelector('#trackWin .layerrow[data-name="4OSC"]');
    out.both = await box();

    const hi = '#trackWin .layerrow[data-name="4OSC"] .lkhi';
    out.key = await ops(async () => { await page.fill(hi, 'B3'); await page.press(hi, 'Enter'); });
    out.split = await box();
    if (shot) await page.screenshot({ path: shot });
    out.wrong = await ops(async () => { await page.fill(hi, 'H9'); await page.press(hi, 'Enter'); });
    out.afterWrong = (await box()).hi;
    out.off = await ops(() => page.click('#trackWin .layerrow[data-name="4OSC"] .lon'));
    out.offBox = await box();
    const del = '#trackWin .layerrow[data-name="4OSC"] .rdel:last-child';
    out.del = await ops(async () => { await page.click(del); await page.click(del); });
    out.after = await box();
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
