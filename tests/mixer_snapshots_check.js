// Mixer snapshots in the Flow UI (mixer_snapshots_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "mixer-snapshots" open: Mixer tab, Save…
// (prompt "Verse"), the Chords fader down, Recall, Undo in the status line,
// Delete (confirm); then the phone size with the Mixer tab.
//   node tests/mixer_snapshots_check.js --port <port> [--shot <dir>]
// Output: one JSON line {saveOps, options, faderMoved, recallOps, recalled,
// status, undoButton, undone, deleteOps, afterDelete, phone, errors}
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
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('dialog', d => d.type() === 'prompt' ? d.accept('Verse') : d.accept());
    const sent = [];
    const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                  'listAutomatable', 'guideStatus', 'guideState', 'clipPeaks'];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body.op);
    });

    const strip = '.mxstrip[data-name="Chords"]';
    const value = () => page.evaluate(s => document.querySelector(s + ' .mxval').textContent, strip);
    const options = () => page.evaluate(() => [...document.querySelectorAll('#mxSnapSel option')].map(o => o.value));

    await page.goto(url);
    await page.waitForSelector('.clip', { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.click('.docktab[data-tab="mixer"]');
    await page.waitForSelector('#mxSnapSave', { timeout: 10000 });
    out.empty = await page.evaluate(() => ({ disabled: document.querySelector('#mxSnapRecall').disabled,
                                             text: document.querySelector('#mxSnapSel').textContent }));

    // Save… asks for the name
    let k = sent.length;
    await page.click('#mxSnapSave');
    await page.waitForFunction(() => [...document.querySelectorAll('#mxSnapSel option')].some(o => o.value === 'Verse'), null, { timeout: 10000 });
    out.saveOps = sent.slice(k);
    out.options = await options();
    out.before = await value();

    // The fader down by hand
    await page.evaluate(s => {
      const f = document.querySelector(s + ' .mxfader input');
      f.value = -20;
      f.dispatchEvent(new Event('input'));
      f.dispatchEvent(new Event('change'));
    }, strip);
    await page.waitForFunction(s => /-20\.0/.test(document.querySelector(s + ' .mxval').textContent), strip, { timeout: 10000 });
    out.faderMoved = await value();
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-mixer-snapshots-desktop.png') });

    // Recall: the fader jumps back, Undo in the status line
    k = sent.length;
    await page.click('#mxSnapRecall');
    await page.waitForFunction(s => /-3\.0/.test(document.querySelector(s + ' .mxval').textContent), strip, { timeout: 10000 });
    await page.waitForTimeout(300);
    out.recallOps = sent.slice(k);
    out.recalled = await value();
    out.status = await page.evaluate(() => document.querySelector('#status .msg').textContent);
    out.undoButton = !!await page.$('#status .toastbtn');
    k = sent.length;
    await page.click('#status .toastbtn', { timeout: 5000 });
    await page.waitForFunction(s => /-20\.0/.test(document.querySelector(s + ' .mxval').textContent), strip, { timeout: 10000 });
    out.undoOps = sent.slice(k);
    out.undone = await value();

    // Delete asks first, the list is empty again
    k = sent.length;
    await page.waitForSelector('#mxSnapDelete:not([disabled])', { timeout: 10000 });
    await page.click('#mxSnapDelete');
    await page.waitForFunction(() => document.querySelector('#mxSnapRecall').disabled, null, { timeout: 10000 });
    out.deleteOps = sent.slice(k);
    out.afterDelete = await options();
    await ctx.close();

    // Phone: the snapshot bar fits the window
    const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    await pctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
    const pp = await pctx.newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    pp.on('dialog', d => d.type() === 'prompt' ? d.accept('Chorus') : d.accept());
    await pp.goto(url);
    await pp.waitForSelector('.clip', { timeout: 30000 });
    await pp.waitForTimeout(800);
    await pp.click('.docktab[data-tab="mixer"]');
    await pp.waitForSelector('#mxSnapSave', { timeout: 10000 });
    await pp.click('#mxSnapSave');
    await pp.waitForFunction(() => [...document.querySelectorAll('#mxSnapSel option')].some(o => o.value === 'Chorus'), null, { timeout: 10000 });
    await pp.waitForTimeout(300);
    out.phone = await pp.evaluate(() => {
      const ids = ['mxSnapSel', 'mxSnapRecall', 'mxSnapSave', 'mxSnapDelete'];
      return { inside: ids.every(id => { const r = document.getElementById(id).getBoundingClientRect(); return r.width > 0 && r.left >= 0 && r.right <= innerWidth; }),
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shot) await pp.screenshot({ path: path.join(shot, 'agent-daw-mixer-snapshots-phone.png') });
    await pctx.close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
