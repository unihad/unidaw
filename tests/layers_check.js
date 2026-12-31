// Layers and Cross-check in the Flow UI (layers_flow in run_tests.py): opens
// the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "reference-layers" open and its stems in the
// cache. Over 60 s and without the model only a message; progress and Cancel
// in the card; a second start ends with the layers; Cross-check with the own
// file; phone size, where × ends the job.
//   node tests/layers_check.js --port <port> --own <file> [--shot <dir>]
// Output: one JSON line {tooLong, missing, missingCards, runningText, inside,
// cancelSay, cancelCards, layers, cross, phone, removed, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), own = arg('own'), shot = arg('shot');
const CARD = '#aList .res[data-op="describeLayers"]', CROSS = '#aList .res[data-op="compareSeparated"]';

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const url = `http://127.0.0.1:${port}/ui`;
  const status = page => page.evaluate(() => document.querySelector('#status .msg').textContent);
  const said = (page, text) => page.waitForFunction(t => document.querySelector('#status .msg')?.textContent.includes(t), text, { timeout: 120000 });
  const cards = page => page.evaluate(s => document.querySelectorAll(s).length, CARD);
  const picture = async (page, name) => { if (shot) await page.screenshot({ path: path.join(shot, `agent-daw-layers-${name}.png`) }); };
  const layers = async page => { await page.click('#refPartMenu'); await page.click('#refLayersBtn'); };
  const inside = (page, sel) => page.evaluate(s => {
    const r = document.querySelector(s).getBoundingClientRect(), l = document.getElementById('aList').getBoundingClientRect();
    return r.width > 0 && r.left >= 0 && r.right <= innerWidth && r.top >= l.top - 1 && r.bottom <= l.bottom + 1
      && document.documentElement.scrollWidth <= innerWidth;
  }, sel);

  try {
    const page = await (await browser.newContext({ viewport: { width: 1366, height: 768 } })).newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('dialog', d => d.accept(own));
    await page.goto(url);
    const part = '#refParts [data-part="Loop"]';
    await page.waitForSelector(part, { timeout: 30000 });
    await page.waitForFunction(() => !document.getElementById('refLayersBtn').disabled, null, { timeout: 10000 });
    await page.click(part);

    await page.fill('#refEnd', '61');
    await page.press('#refEnd', 'Tab');
    await layers(page);
    await said(page, 'at most 60 s');
    out.tooLong = await status(page);
    await page.click(part);

    // Without the model: the answer of the op, no card
    const missing = '53-class model missing — run unidaw-fetch-models --mega53';
    const answer = route => JSON.parse(route.request().postData() || '{}').op === 'describeLayers'
      ? route.fulfill({ contentType: 'application/json', body: JSON.stringify({ ok: false, error: missing }) }) : route.continue();
    await page.route('**/command', answer);
    await layers(page);
    await said(page, '53-class model');
    out.missing = await status(page);
    out.missingCards = await cards(page);
    await page.unroute('**/command', answer);

    await layers(page);
    await page.waitForFunction(s => /% · /.test(document.querySelector(s + ' .artrow span')?.textContent), CARD, { timeout: 60000 });
    out.runningText = await page.evaluate(s => document.querySelector(s + ' .artrow span').textContent, CARD);
    out.inside = await inside(page, CARD + ' .artrow');
    await picture(page, 'progress-desktop');
    await page.click(CARD + ' .artrow button');
    await said(page, 'cancelled');
    out.cancelSay = await status(page);
    out.cancelCards = await cards(page);

    await layers(page);
    await page.waitForSelector(CARD + ' .refhints li', { timeout: 180000 });
    out.layers = await page.evaluate(s => [...document.querySelectorAll(s + ' .refhints li')].map(li => li.textContent), CARD);
    await picture(page, 'result-desktop');

    await page.click('#refPartMenu');
    await page.click('#refCrossBtn');
    await page.waitForSelector(CROSS + ' .refhints li', { timeout: 240000 });
    out.cross = await page.evaluate(s => [...document.querySelectorAll(s + ' .refhints li')].map(li => li.textContent), CROSS);
    if (shot) await page.setViewportSize({ width: 1366, height: 1700 });   // tall enough for both cards
    await picture(page, 'cards-desktop');
    await page.context().close();

    const pp = await (await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true })).newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await pp.goto(url);
    await pp.waitForSelector('#layoutBtn', { timeout: 30000 });
    await pp.waitForFunction(() => !document.getElementById('refLayersBtn').disabled, null, { timeout: 15000 });
    await pp.evaluate(sel => { document.querySelector(sel).click(); showComponent('analysis'); document.getElementById('refLayersBtn').click(); }, part);
    await pp.waitForFunction(s => /% · /.test(document.querySelector(s + ' .artrow span')?.textContent), CARD, { timeout: 60000 });
    out.phone = { inside: await inside(pp, CARD + ' .artrow') };
    await picture(pp, 'progress-phone');
    await pp.evaluate(s => document.querySelector(s + ' .rx').click(), CARD);
    await pp.waitForTimeout(1500);
    out.removed = await pp.evaluate(async () => {
      const js = (await api('jobStatus', {}, false)).jobs.filter(j => j.kind === 'describeLayers');
      const last = js.sort((a, b) => +a.job.slice(1) - +b.job.slice(1)).pop().job;
      return (await api('jobStatus', { job: last, wait: 30 }, false)).status;
    });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
