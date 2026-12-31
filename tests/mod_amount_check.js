// Suggested amount per target of the mod matrix (mod_amount_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH), opens the card of a module, picks every
// target in turn and clicks + Route with the amount field left empty. Then
// types amounts that do not fit, and after the last one adds a route, changes and
// removes it; the same with a cable if the module has cables.
//   node tests/mod_amount_check.js --port <port> --track <name> --module <name>
//        --wrong '[["<target>", "<amount>"], ...]' [--width <px> --height <px>] [--shot <png>]
// Output: one JSON line {offers: {target: placeholder}, shown: {target: amount
// in the new row}, status: [text per wrong amount], sentWrong,
// after: [[text, is an error] per step that worked after a wrong amount], wide, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), track = arg('track'), mod = arg('module'), shot = arg('shot');
const width = +arg('width', 1366), height = +arg('height', 768);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], offers: {}, shown: {}, status: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.setDefaultTimeout(15000);
    let sent = 0;
    page.on('request', rq => { if (rq.url().endsWith('/command') && /"setModulation"/.test(rq.postData() || '')) sent++; });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof showComponent === 'function' && lastState && lastState.ok);
    await page.evaluate(() => showComponent('routing'));
    await page.click(`.chain[data-name="${track}"] .slot[data-name="${mod}"] .sname`);
    await page.waitForSelector('#modAdd');
    const targets = await page.evaluate(() => [...document.querySelectorAll('#modTarget option')].map(o => o.value));
    await page.selectOption('#modSource', 'lfo1');
    for (const t of targets) {
      await page.selectOption('#modTarget', t);
      out.offers[t] = await page.getAttribute('#modDepth', 'placeholder');
      await page.click('#modAdd');
      const row = `.modroute[data-route="lfo1>${t}"] .moddepth`;
      try {
        await page.waitForSelector(row, { state: 'attached', timeout: 5000 });
        out.shown[t] = await page.inputValue(row);
      } catch (e) {
        out.shown[t] = 'refused: ' + await page.textContent('#status');
      }
    }
    const before = sent;
    for (const [t, amount] of JSON.parse(arg('wrong', '[]'))) {
      await page.selectOption('#modTarget', t);
      await page.fill('#modDepth', amount);
      await page.click('#modAdd');
      out.status.push(await page.textContent('#status'));
    }
    out.sentWrong = sent - before;
    // What works after an error is said, the error does not stay
    out.after = [];
    const works = async (act) => {
      const n = await page.evaluate(() => saySeq);
      await act();
      await page.waitForFunction(k => saySeq > k, n, { timeout: 5000 }).catch(() => {});
      out.after.push(await page.evaluate(() => { const s = document.querySelector('#status'); return [s.textContent, s.classList.contains('err')]; }));
    };
    const enter = (field, text) => async () => { await page.fill(field, text); await page.press(field, 'Enter'); };
    const target = await page.inputValue('#modTarget');
    await page.selectOption('#modSource', 'env1');
    await page.fill('#modDepth', '');
    await works(() => page.click('#modAdd'));
    if (shot) {
      await page.evaluate(() => document.querySelector('#modAdd').scrollIntoView({ block: 'center' }));
      await page.screenshot({ path: shot });
    }
    const route = `.modroute[data-route="env1>${target}"]`;
    await enter(route + ' .moddepth', 'much')();
    await works(enter(route + ' .moddepth', '0.2'));
    await enter(route + ' .moddepth', 'much')();
    await works(() => page.click(route + ' .modx'));
    if (await page.$('#cableAdd')) {
      const cable = '[data-cable="Osc 2>Osc 1 FM"]';
      await page.selectOption('#cableFrom', 'Osc 2');
      await page.selectOption('#cableTo', 'Osc 1 FM');
      await enter('#cableLevel', 'much')();
      await page.fill('#cableLevel', '');
      await works(() => page.click('#cableAdd'));
      await enter(cable + ' .moddepth', 'much')();
      await works(() => page.click(cable + ' .modx'));
    }
    await page.evaluate(() => document.querySelector('#modAdd').scrollIntoView({ block: 'center' }));
    out.wide = await page.evaluate(() => { const b = document.querySelector('#modAdd').closest('.modbox'); return b.scrollWidth > b.clientWidth + 1; });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();
