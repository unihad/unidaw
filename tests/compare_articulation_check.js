// Articulation over 60 s from the result of Compare in the Flow UI
// (compare_articulation_flow in run_tests.py). Opens the UI of a running
// unidaw instance in headless Chromium (playwright, NODE_PATH) with the test
// project "compare-articulation" open: Compare gives a card with the button
// Compare articulation instead of the hint about the API parameter; the
// button sends compareReference with articulation, its progress runs in the
// card, Cancel brings the button back, a second start ends with the hints in
// the same card; × on a card cancels its job; then the phone size.
//   node tests/compare_articulation_check.js --port <port> [--shot <dir>]
// Output: one JSON line {card, params, running, inView, runningText, cancelled, cancelSay, cards,
// done, doneSay, removedJobs, phone, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const url = `http://127.0.0.1:${port}/ui`;
  const CARD = '#aList .res[data-op="compareReference"]';
  // What the newest card shows
  const card = (page) => page.evaluate(sel => {
    const c = document.querySelector(sel);
    return { hints: [...c.querySelectorAll('.refhints li')].map(li => li.textContent), button: !!c.querySelector('.artgo'),
             progress: !!c.querySelector('progress'), rows: c.querySelectorAll('.reftable tbody tr').length };
  }, CARD);
  const status = (page) => page.evaluate(() => document.querySelector('#status .msg').textContent);
  const picture = async (page, name) => {
    if (!shot) return;
    await page.evaluate(sel => document.querySelector(sel + ' .rbody').lastElementChild.scrollIntoView({ block: 'end' }), CARD);
    await page.screenshot({ path: path.join(shot, `agent-daw-compare-articulation-${name}.png`) });
  };
  const running = (page) => page.waitForFunction(sel => {
    const p = document.querySelector(sel + ' progress');
    return p && p.value > 0.05 && p.value < 1;
  }, CARD, { timeout: 120000, polling: 50 });

  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    const page = await ctx.newPage();
    const sent = [];
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try { const b = JSON.parse(rq.postData() || '{}'); if (b.op === 'compareReference') sent.push(b); } catch (e) {}
    });

    await page.goto(url);
    await page.waitForSelector('.clip', { timeout: 30000 });
    await page.waitForFunction(() => !document.getElementById('refCompare').disabled, null, { timeout: 10000 });
    await page.click('#refCompare');
    await page.waitForSelector(CARD + ' .artgo', { timeout: 120000 });
    out.card = await card(page);
    await picture(page, 'button-desktop');

    // Start, progress in the card, Cancel
    await page.click(CARD + ' .artgo');
    await running(page);
    out.running = await card(page);
    out.inView = await page.evaluate(sel => {   // right after the click, without scrolling by hand
      const r = document.querySelector(sel + ' .artrow').getBoundingClientRect(), l = document.getElementById('aList').getBoundingClientRect();
      return r.top >= l.top - 1 && r.bottom <= l.bottom + 1;
    }, CARD);
    out.runningText = await page.evaluate(sel => document.querySelector(sel + ' .artrow span').textContent, CARD);
    await picture(page, 'progress-desktop');
    await page.click(CARD + ' .artrow button');
    await page.waitForSelector(CARD + ' .artgo', { timeout: 30000 });
    out.cancelled = await card(page);
    out.cancelSay = await status(page);

    // Again, to the end: the hints in the same card
    await page.click(CARD + ' .artgo');
    await page.waitForFunction(sel => [...document.querySelectorAll(sel + ' .refhints li')].some(li => li.textContent.startsWith('articulation')), CARD, { timeout: 180000 });
    out.done = await card(page);
    out.doneSay = await status(page);
    out.cards = await page.evaluate(sel => document.querySelectorAll(sel).length, CARD);
    out.params = sent.map(b => [b.articulation, (b.file || '').split('/').pop()]);
    await picture(page, 'result-desktop');
    if (shot) {   // tall enough for the whole card
      await page.setViewportSize({ width: 1366, height: 1500 });
      await picture(page, 'result-whole-card');
    }
    await ctx.close();

    // Phone: button and progress row fit the window; × cancels the job
    const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    const pp = await pctx.newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await pp.goto(url);
    await pp.waitForSelector('#layoutBtn', { timeout: 30000 });
    await pp.waitForFunction(() => !document.getElementById('refCompare').disabled, null, { timeout: 15000 });
    await pp.evaluate(() => { showComponent('analysis'); return doCompareReference(); });
    await pp.waitForSelector(CARD + ' .artgo', { state: 'visible', timeout: 120000 });
    const fits = (sel) => pp.evaluate(s => {
      const r = document.querySelector(s).getBoundingClientRect();
      return r.width > 0 && r.left >= 0 && r.right <= innerWidth && document.documentElement.scrollWidth <= innerWidth;
    }, sel);
    await picture(pp, 'button-phone');
    out.phone = { button: await fits(CARD + ' .artgo') };
    await pp.evaluate(sel => document.querySelector(sel + ' .artgo').click(), CARD);
    await running(pp);
    out.phone.progress = await fits(CARD + ' .artrow');
    await picture(pp, 'progress-phone');
    await pp.evaluate(sel => document.querySelector(sel + ' .rx').click(), CARD);
    await pp.waitForTimeout(1500);
    out.removedJobs = await pp.evaluate(async () => (await api('jobStatus', {}, false)).jobs
      .filter(j => j.kind === 'compareReference').map(j => j.status).sort());
    await pctx.close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
