// Mod matrix of a 4OSC in the module card (fourosc_mod_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "pitch-envelope" open, shows Routing,
// clicks the module in the chain of the track, adds the route Mod Env 1 →
// Tune 1 with "24 st", sets it to "36 st" with Enter and removes it with ×.
//   node tests/fourosc_mod_check.js --port <port> --track <name> --module <name>
//        [--width <px> --height <px>] [--shot <png>]
// Output: one JSON line {sources, targets, added, changed, removed, sent, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = arg('track');
const mod = arg('module');
const shot = arg('shot');
const width = +arg('width', 1366), height = +arg('height', 768);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'setModulation') sent.push(body);
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof showComponent === 'function' && lastState && lastState.ok, null, { timeout: 30000 });
    await page.evaluate(() => showComponent('routing'));
    const slot = `.chain[data-name="${track}"] .slot[data-name="${mod}"] .sname`;
    await page.waitForSelector(slot, { timeout: 10000 });
    await page.click(slot);
    await page.waitForSelector('#modAdd', { timeout: 10000 });
    out.sources = await page.evaluate(() => [...document.querySelectorAll('#modSource option')].map(o => o.textContent));
    out.targets = await page.evaluate(() => [...document.querySelectorAll('#modTarget option')].map(o => o.value));

    await page.selectOption('#modSource', 'env1');
    await page.selectOption('#modTarget', 'Tune 1');
    await page.fill('#modDepth', '24 st');
    await page.click('#modAdd');
    const route = '.modroute[data-route="env1>Tune 1"]';
    await page.waitForSelector(route, { timeout: 10000 });
    await page.waitForTimeout(500);   // the card may draw once more (state poll)
    out.added = await page.inputValue(route + ' .moddepth');
    await page.evaluate(sel => document.querySelector(sel).scrollIntoView({ block: 'nearest' }), '#modAdd');
    out.visible = await page.evaluate(sel => {
      const r = document.querySelector(sel).getBoundingClientRect();
      return r.width > 0 && r.left >= 0 && r.right <= innerWidth + 1 && r.top >= 0 && r.bottom <= innerHeight + 1;
    }, '#modAdd');
    if (shot) await page.screenshot({ path: shot });

    await page.fill(route + ' .moddepth', '36 st');
    await page.press(route + ' .moddepth', 'Enter');
    await page.waitForFunction(sel => document.querySelector(sel).value === '+36 st', route + ' .moddepth', { timeout: 10000 });
    out.changed = await page.inputValue(route + ' .moddepth');

    await page.click(route + ' .modx');
    await page.waitForFunction(sel => !document.querySelector(sel), route, { timeout: 10000 });
    out.removed = true;
    out.sent = sent.map(b => ({ target: b.target, source: b.source, real: b.real, depth: b.depth, clear: b.clear }));
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();
