// The card of the subtractive synth Pergola (pergola_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "pergola-synth", opens the card of Patch
// bass, swaps Trestle for Thistle and Trivet for Facet, plugs a second
// filter in and pulls it again.
//   node tests/pergola_check.js --port <port> [--width <px> --height <px>] [--shot <png>]
// Output: one JSON line {first, offers, swapped, digital, both, back, visible, wide, sent, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), shot = arg('shot');
const width = +arg('width', 1366), height = +arg('height', 768);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.setDefaultTimeout(15000);
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (/^set(Cable|Modulation|Parameter)$/.test(body.op)) sent.push(body);
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof showComponent === 'function' && lastState && lastState.ok);
    await page.evaluate(() => showComponent('routing'));
    await page.click('.chain[data-name="Bass"] .slot[data-name="Patch bass"] .sname');
    await page.waitForSelector('#swapGo');

    // Which modules show knobs, the headings of modules, the line below, empty rows of the grid
    const card = () => page.evaluate(() => {
      const mods = openPatch.values().next().value.outputs, els = [...document.querySelectorAll('.dvgrid .dvel')];
      const rows = new Set();
      for (const e of els) for (let y = +e.style.gridRowStart; y < +e.style.gridRowStart + +e.style.gridRowEnd.replace('span ', ''); y++) rows.add(y);
      return {
        knobs: mods.filter(m => els.some(e => (e.dataset.param || '').startsWith(m + ' '))),
        heads: mods.filter(m => els.some(e => e.dataset.type === 'label' && e.textContent.startsWith(m + ':'))),
        idle: (document.querySelector('.dvidle') || {}).textContent || '',
        gaps: Math.max(...rows) - rows.size,
        first: document.querySelector('.patchbox').getBoundingClientRect().top < document.querySelector('.dvgrid').getBoundingClientRect().top,
      };
    });
    const swap = async (a, b) => {
      await page.selectOption('#swapFrom', a);
      await page.selectOption('#swapWith', b);
      await page.evaluate(() => renderRouting());   // a redraw keeps what was picked
      await page.click('#swapGo');
      await page.waitForSelector(`[data-cable^="${b}>"]`);
      await page.waitForSelector(`.dvel[data-param^="${b} "]`);
    };
    out.first = await card();
    await page.selectOption('#swapFrom', 'Trivet');
    out.offers = [await page.$$eval('#swapWith option', l => l.map(o => o.value))];
    await page.selectOption('#swapFrom', 'Trestle');
    out.offers.push(await page.$$eval('#swapWith option', l => l.map(o => o.value)));

    await swap('Trestle', 'Thistle');
    out.swapped = await card();
    out.cutoff = await page.$eval('.dvel[data-param="Thistle Cutoff"] .dvval', e => e.value);
    out.route = !!await page.$('.modroute[data-route="env1>Thistle Cutoff"]');
    await swap('Trivet', 'Facet');
    out.digital = await card();

    // A second filter shows only once it is on a way to Amp
    const plug = async (a, b) => {
      await page.selectOption('#cableFrom', a);
      await page.selectOption('#cableTo', b);
      await page.click('#cableAdd');
      await page.waitForSelector(`[data-cable="${a}>${b}"]`);
    };
    await plug('Weir', 'Junction');
    const half = (await card()).knobs.includes('Junction');
    await plug('Junction', 'Step');
    out.both = [half, (await card()).knobs.includes('Junction')];
    await page.click('[data-cable="Junction>Step"] .modx');
    await page.waitForFunction(() => !document.querySelector('.dvel[data-param^="Junction "]'));
    out.back = true;

    await page.waitForTimeout(500);   // the card may draw once more (state poll)
    await page.evaluate(() => document.querySelector('#swapGo').scrollIntoView({ block: 'center' }));
    out.visible = await page.evaluate(() => {
      const r = document.querySelector('#swapGo').getBoundingClientRect();
      return r.width > 0 && r.left >= 0 && r.right <= innerWidth + 1 && r.top >= 0 && r.bottom <= innerHeight + 1;
    });
    out.wide = await page.evaluate(() => { const b = document.querySelector('.patchbox'); return b.scrollWidth > b.clientWidth + 1; });
    if (shot) await page.screenshot({ path: shot });
    out.sent = sent.map(({ op, plugin, ...rest }) => ({ op, ...rest }));
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();
