// Reference songs in the Flow UI (reference_songs_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "reference-songs" open: the list of the
// Reference panel, ▶, Rename… (prompt "Soft verse") on Quiet, Remove, Undo
// in the status line, a reload; then the move of this browser's
// localStorage references into an empty project; then the phone size.
//   node tests/reference_songs_check.js --port <port> --project <dir> [--shot <dir>]
// Output: one JSON line {options, shown, listen, renameOps, renamed,
// removeOps, removed, undoButton, undoOps, undone, reloaded, migrateOps,
// migrated, phone, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const proj = arg('project');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const url = `http://127.0.0.1:${port}/ui`;
  const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                'listAutomatable', 'guideStatus', 'guideState', 'clipPeaks', 'listReferences', 'listUiComments', 'listMixSnapshots',
                'agentStatus', 'listViews', 'getView'];

  const watch = (page, sent, tag) => {
    page.on('pageerror', e => out.errors.push(tag + String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body.op);
    });
  };
  // The Reference panel: open it from the View menu when the view hides it
  const openPanel = async (page) => {
    if (await page.isVisible('#refPick')) return;
    await page.click('#layoutBtn');
    await page.click('[data-add="reference"]');
    await page.waitForSelector('#refPick', { state: 'visible', timeout: 10000 });
  };
  const options = (page) => page.evaluate(() => [...document.querySelectorAll('#refPick optgroup option')].map(o => o.textContent));
  const waitOptions = (page, list) => page.waitForFunction(l => JSON.stringify([...document.querySelectorAll('#refPick optgroup option')].map(o => o.textContent)) === l,
                                                            JSON.stringify(list), { timeout: 10000 });

  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
    const page = await ctx.newPage();
    const sent = [];
    watch(page, sent, '');
    page.on('dialog', d => d.type() === 'prompt' ? d.accept('Soft verse') : d.accept());

    await page.goto(url);
    await page.waitForSelector('.clip', { timeout: 30000 });
    await openPanel(page);
    await waitOptions(page, ['Bright', 'Quiet']);
    out.options = await options(page);
    out.shown = await page.evaluate(() => { const s = document.querySelector('#refPick'); return s.options[s.selectedIndex].textContent; });

    // ▶ plays the source (or says why the browser cannot)
    await page.click('#refListen');
    await page.waitForTimeout(1500);
    out.listen = await page.evaluate(() => document.querySelector('#refListen').textContent === '■' ? '■'
                                         : document.querySelector('#status').classList.contains('err') ? 'error' : document.querySelector('#refListen').textContent);
    if (out.listen === '■') await page.click('#refListen');

    // Quiet: Rename… asks for the name
    await page.selectOption('#refPick', path.join(proj, 'reference-quiet.wav'));
    let k = sent.length;
    await page.click('#refRename');
    await waitOptions(page, ['Bright', 'Soft verse']);
    out.renameOps = sent.slice(k);
    out.renamed = await options(page);
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-reference-songs-desktop.png') });

    // Remove, then Undo in the status line
    k = sent.length;
    await page.click('#refRemove');
    await waitOptions(page, ['Bright']);
    out.removeOps = sent.slice(k);
    out.removed = await options(page);
    out.undoButton = !!await page.$('#status .toastbtn');
    k = sent.length;
    await page.click('#status .toastbtn', { timeout: 5000 });
    await waitOptions(page, ['Bright', 'Soft verse']);
    out.undoOps = sent.slice(k);
    out.undone = await options(page);

    // A reload (localStorage cleared): the list comes from the project
    await page.reload();
    await page.waitForSelector('.clip', { timeout: 30000 });
    await openPanel(page);
    await waitOptions(page, ['Bright', 'Soft verse']);
    out.reloaded = await options(page);

    // An empty project and a browser that kept a reference in localStorage
    // (before references lived in the project): it moves in once
    await page.evaluate(async () => { for (const r of refList.slice()) await api('removeReference', { reference: r.id }, false); });
    await ctx.close();
    const mctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await mctx.addInitScript(([dir, file]) => {
      if (sessionStorage.getItem('seeded')) return;
      sessionStorage.setItem('seeded', '1');
      localStorage.clear();
      localStorage.setItem('dawd.ref.' + dir, file);
      localStorage.setItem('dawd.refFiles.' + dir, JSON.stringify([file]));
      localStorage.setItem('dawd.refRange.' + dir, JSON.stringify({ file, source: 'mix', bpm: 120, firstDownbeat: 0 }));
    }, [proj, path.join(proj, 'reference-bright.wav')]);
    const mp = await mctx.newPage();
    const msent = [];
    watch(mp, msent, 'migrate: ');
    await mp.goto(url);
    await mp.waitForSelector('.clip', { timeout: 30000 });
    await openPanel(mp);
    await waitOptions(mp, ['reference-bright']);
    await mp.waitForTimeout(500);
    out.migrateOps = msent.filter(o => o.endsWith('Reference'));
    out.migrated = await options(mp);
    await mctx.close();

    // Phone: the row of the list fits the window
    const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    const pp = await pctx.newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await pp.goto(url);
    await pp.waitForSelector('#layoutBtn', { timeout: 30000 });
    await pp.waitForTimeout(800);
    // the phone shows the right column as a drawer
    await pp.evaluate(() => showComponent('reference'));
    await pp.waitForSelector('#refPick', { state: 'visible', timeout: 10000 });
    await waitOptions(pp, ['reference-bright']);
    await pp.evaluate(() => document.querySelector('#refPick').scrollIntoView({ block: 'center' }));
    await pp.waitForTimeout(300);
    out.phone = await pp.evaluate(() => {
      const ids = ['refPick', 'refListen', 'refRename', 'refRemove', 'refLoad'];
      return { inside: ids.every(id => { const r = document.getElementById(id).getBoundingClientRect(); return r.width > 0 && r.left >= 0 && r.right <= innerWidth; }),
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shot) await pp.screenshot({ path: path.join(shot, 'agent-daw-reference-songs-phone.png') });
    await pctx.close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
