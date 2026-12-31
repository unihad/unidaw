// Take ratings in the Flow UI (take_rating_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "take-rating" open: the star in the head
// of Bass rates the takes (scores next to the takes, outlines and hatching in
// their bottom bars, the card), Comp the best, Undo in the status line, Mark
// to redo; then the phone size with the card.
//   node tests/take_rating_check.js --port <port> [--shot <dir>]
// Output: one JSON line {counter, rateOps, scores, pop, best, redoSegs, compOps,
// compRanges, undoButton, undoOps, compAfterUndo, markOps, redoMarks, phone, errors}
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
  const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                'listAutomatable', 'guideStatus', 'guideState', 'clipPeaks', 'takeRatings', 'songGoal', 'listDecisions', 'listReferences',
                'listUiComments', 'agentStatus', 'listViews', 'getView', 'listGuides'];
  const watch = (page, sent) => page.on('request', rq => {
    if (!rq.url().endsWith('/command')) return;
    let body = {};
    try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
    if (!POLL.includes(body.op)) sent.push(body);
  });
  const star = '.ltrow[data-name="Bass"] .ratebtn';
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('dialog', d => d.accept());
    const sent = [];
    watch(page, sent);

    await page.goto(url);
    await page.waitForSelector(star, { timeout: 30000 });
    await page.waitForTimeout(800);

    // The three takes are lanes of one track
    out.counter = await page.textContent('#curState');

    // The star rates and opens the card
    let k = sent.length;
    await page.click(star);
    await page.waitForSelector('#takeRateList li', { timeout: 30000 });
    await page.waitForTimeout(300);
    out.rateOps = sent.slice(k).map(b => b.op);
    out.scores = await page.evaluate(() => Object.fromEntries(['Bass.1', 'Bass.2', 'Bass.3'].map(n =>
      [n, !!document.querySelector('.ltrow[data-name="' + n + '"] .tscore')])));
    out.pop = await page.evaluate(() => ({ list: document.querySelectorAll('#takeRateList li').length,
                                           redo: document.querySelector('#takeRedoText').textContent,
                                           inside: (() => { const r = document.querySelector('#swatchPop').getBoundingClientRect();
                                                            return r.left >= 0 && r.top >= 0 && r.right <= innerWidth && r.bottom <= innerHeight; })() }));
    out.best = await page.evaluate(() => Object.fromEntries(['Bass.1', 'Bass.2', 'Bass.3'].map(n =>
      [n, document.querySelectorAll('.ltrow[data-name="' + n + '"] .compbar .cbest').length])));
    out.redoSegs = await page.evaluate(() => document.querySelectorAll('.compbar .credo').length);
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-take-rating-desktop.png') });

    // Comp the best: one compLane with the ranges, Undo in the status line
    k = sent.length;
    await page.click('#takeCompBest');
    await page.waitForSelector('.ltrow[data-name="Bass.comp"]', { timeout: 10000 });
    await page.waitForTimeout(300);
    out.compOps = sent.slice(k).map(b => b.op);
    const c = sent.slice(k).find(b => b.op === 'compLane');
    out.compRanges = c && c.ranges ? c.ranges.length : 0;
    out.undoButton = !!await page.$('#status .toastbtn');
    k = sent.length;
    await page.click('#status .toastbtn', { timeout: 5000 });
    await page.waitForFunction(() => !document.querySelector('.ltrow[data-name="Bass.comp"]'), null, { timeout: 10000 });
    out.undoOps = sent.slice(k).map(b => b.op);
    out.compAfterUndo = !!await page.$('.ltrow[data-name="Bass.comp"]');
    await page.waitForTimeout(300);
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-take-rating-takes.png') });

    // Mark to redo: a red song mark over bar 4
    await page.click(star);
    await page.waitForSelector('#takeMarkRedo:not([disabled])', { timeout: 10000 });
    k = sent.length;
    await page.click('#takeMarkRedo');
    await page.waitForSelector('.smband', { timeout: 10000 });
    await page.waitForTimeout(300);
    out.markOps = sent.slice(k).map(b => b.op);
    out.redoMarks = await page.evaluate(() => document.querySelectorAll('.smband').length);
    await ctx.close();

    // Phone: the card fits the window
    const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    await pctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
    const pp = await pctx.newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await pp.goto(url);
    await pp.waitForSelector(star, { timeout: 30000 });
    await pp.waitForTimeout(800);
    await pp.click(star);
    await pp.waitForSelector('#takeRateList li', { timeout: 30000 });
    await pp.waitForTimeout(300);
    out.phone = await pp.evaluate(() => {
      const ids = ['takeRateAgain', 'takeMarkRedo', 'takeCompBest'];
      return { inside: ids.every(id => { const r = document.getElementById(id).getBoundingClientRect(); return r.width > 0 && r.left >= 0 && r.right <= innerWidth; }),
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shot) await pp.screenshot({ path: path.join(shot, 'agent-daw-take-rating-phone.png') });
    await pctx.close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
