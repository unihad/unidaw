// Cables of the modular synth Trellis in the module card (trellis_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) with the test project "trellis-synth",
// opens the card of Patch bass, pulls Osc 2 → Ladder, plugs Osc 2 → Osc 1 FM,
// sets that cable to 50 % with Enter and adds the route LFO 1 → Ladder Cutoff.
//   node tests/trellis_check.js --port <port> [--width <px> --height <px>] [--shot <png>]
// Output: one JSON line {rows, pulled, plugged, typed, level, route, visible, wide, sent, errors}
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
    await page.waitForSelector('#cableAdd');
    out.rows = await page.evaluate(() => [...document.querySelectorAll('[data-cable]')].map(r => r.dataset.cable));

    await page.click('[data-cable="Osc 2>Ladder"] .modx');
    await page.waitForFunction(() => !document.querySelector('[data-cable="Osc 2>Ladder"]'));
    out.pulled = true;
    await page.selectOption('#cableFrom', 'Osc 2');
    await page.selectOption('#cableTo', 'Osc 1 FM');
    await page.evaluate(() => renderRouting());   // a redraw keeps what was picked
    await page.click('#cableAdd');
    const row = '[data-cable="Osc 2>Osc 1 FM"]';
    await page.waitForSelector(row);
    out.plugged = await page.inputValue(row + ' .moddepth');
    // a redraw keeps the focus and what is typed in the field of a row
    const typed = async (field, text) => {
      await page.fill(field, text);
      return page.evaluate(([sel, want]) => {
        renderRouting();
        const e = document.querySelector(sel);
        return e.value === want && document.activeElement === e;
      }, [field, text]);
    };
    out.typed = [await typed(row + ' .moddepth', '50')];
    await page.press(row + ' .moddepth', 'Enter');
    await page.waitForFunction(sel => document.querySelector(sel).value === '50 %', row + ' .moddepth');
    out.level = await page.inputValue(row + ' .moddepth');

    await page.selectOption('#modSource', 'lfo1');
    await page.selectOption('#modTarget', 'Ladder Cutoff');
    await page.fill('#modDepth', '0.15');
    await page.click('#modAdd');
    await page.waitForSelector('.modroute[data-route="lfo1>Ladder Cutoff"]');
    out.route = true;
    const depth = '.modroute[data-route="lfo1>Ladder Cutoff"] .moddepth';
    out.typed.push(await typed(depth, '0.2'));
    await page.press(depth, 'Escape');   // the value of the route comes back
    out.typed.push(await page.evaluate(sel => { renderRouting(); return !document.querySelector(sel).value.includes('0.2'); }, depth));
    // so do the fields of the add rows: the rest of the number lands there too
    for (const field of ['#cableLevel', '#modDepth']) {
      await page.fill(field, '');
      await page.keyboard.type('4');
      await page.evaluate(() => renderRouting());
      await page.keyboard.type('2');
      out.typed.push(await page.inputValue(field) === '42');
      await page.fill(field, '');
    }
    await page.waitForTimeout(500);   // the card may draw once more (state poll)
    await page.evaluate(() => document.querySelector('#cableAdd').scrollIntoView({ block: 'center' }));
    out.visible = await page.evaluate(() => {
      const r = document.querySelector('#cableAdd').getBoundingClientRect();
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
