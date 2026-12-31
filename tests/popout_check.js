// Pop-out windows of the layout (popout_flow in run_tests.py). Opens the UI
// of a running unidaw instance in headless Chromium (playwright, NODE_PATH);
// the test project "popout-window" is open. At 1366×768: ↗ in the head of the
// Routing/Mixer area opens /ui?window=w2 with Routing and Mixer (the working
// copy holds window w2 with bounds), main keeps the rest; a fader change
// through the API shows in the pop-out (it polls on its own); the selected
// track, the zoom and a tab click in the pop-out go between the windows; the
// view saved with Save as… keeps window w2; a switch to Arrange closes it,
// the switch back shows the bar "Open", Open opens it again; a reload of main
// leaves it open and shows no bar; ⇱ in the pop-out brings the components back
// and closes it; closing the window brings them back too; Undo in the status
// line takes a ↗ back.
//   node tests/popout_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;
const W = 1366, H = 768;
const MIXA = '.larea[data-tabs~="mixer"]';

const areas = page => page.evaluate(() => [...document.querySelectorAll('#layRoot .larea')].map(a => a.dataset.tabs));
const wins = page => page.evaluate(() => (JSON.parse(localStorage.getItem('unidaw.view')).windows || []).map(w => ({
  id: w.id, tabs: w.id === 'main' ? undefined : (w.layout.tabs || []).join(' '), active: w.id === 'main' ? undefined : w.layout.active,
  bounds: w.id === 'main' ? undefined : !!w.bounds })));
const bar = page => page.evaluate(() => ({ shown: !document.querySelector('#popBar').hidden, text: document.querySelector('#popBarMsg').textContent }));
const status = page => page.evaluate(() => document.querySelector('#status').textContent);
const bassDb = page => page.evaluate(() => {
  const st = [...document.querySelectorAll('#routing .mxstrip')].find(s => (s.querySelector('.mxname') || {}).textContent === 'Bass');
  return st ? st.querySelector('.mxval').textContent : null;
});
const shot = async (page, name) => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
const until = async (fn, ms = 8000) => {
  const t0 = Date.now();
  for (;;) {
    const v = await fn();
    if (v || Date.now() - t0 > ms) return v;
    await new Promise(r => setTimeout(r, 100));
  }
};

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const ctx = await browser.newContext({ viewport: { width: W, height: H } });
  const watch = p => p.on('pageerror', e => out.errors.push(p.url().replace(/^.*\/ui/, '/ui') + ': ' + String(e)));
  ctx.on('page', watch);
  const main = await ctx.newPage();
  const ready = async (p, sel) => { await p.waitForSelector(sel, { timeout: 30000 }); await p.waitForTimeout(600); };
  // ↗ (or Open) in main → the new pop-out page
  const opens = async (fn) => {
    const [p] = await Promise.all([ctx.waitForEvent('page', { timeout: 15000 }), fn()]);
    await ready(p, '#layRoot ' + MIXA + ' #routing');
    return p;
  };
  const closes = p => new Promise(r => { if (p.isClosed()) r(true); else { p.once('close', () => r(true)); setTimeout(() => r(p.isClosed()), 8000); } });
  try {
    await main.goto(url);
    await ready(main, '#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]');
    const api = async (op, params = {}) => main.evaluate(async ([op, params]) => (await api(op, params, false)), [op, params]);

    // 1 ↗ on the Mixer: new window w2 with Routing and Mixer
    await main.click('.docktab[data-tab="mixer"]');
    out.headBtns = await main.evaluate(s => [...document.querySelectorAll('#layRoot ' + s + ' > .lhead > button:not(.docktab)')].map(b => b.className.split(' ').pop()), MIXA);
    let pop = await opens(() => main.click('#layRoot ' + MIXA + ' .lpopbtn'));
    await pop.waitForSelector('#routing .mxstrip', { timeout: 15000 });
    out.popUrl = pop.url().replace(/^.*\/ui/, '/ui');
    out.afterPop = { main: await areas(main), pop: await areas(pop), wins: await wins(main),
      popClass: await pop.evaluate(() => document.body.classList.contains('popout')),
      viewBtnHidden: await pop.evaluate(() => !document.querySelector('#layoutBtn').offsetParent),
      title: await pop.title(), status: await status(main),
      popView: await pop.evaluate(() => routingView()), strips: await pop.evaluate(() => document.querySelectorAll('#routing .mxstrip').length),
      mainShown: await main.evaluate(() => shown('mixer') || shown('routing')) };
    await shot(main, 'popout-main-desktop.png');
    await shot(pop, 'popout-window-desktop.png');

    // 2 live: a fader change from outside shows in the pop-out
    out.bassBefore = await bassDb(pop);
    await api('trackMix', { track: 'Bass', volumeDb: -10 });
    out.bassAfter = await until(async () => { const v = await bassDb(pop); return v && v.startsWith('-10') ? v : null; });

    // 3 selection and zoom go between the windows
    await main.click('.ltrow[data-name="Bass"] .ltlabel');
    await main.waitForTimeout(300);
    const selM = await main.evaluate(() => selectedMidiTrack);
    out.selTrack = { main: selM, pop: await until(() => pop.evaluate(m => selectedMidiTrack === m ? selectedMidiTrack : null, selM)) };
    await main.evaluate(() => zoomBy(2));
    const ppsM = await main.evaluate(() => pps);
    out.zoom = { main: ppsM, pop: await until(() => pop.evaluate(m => pps === m ? pps : null, ppsM)) };

    // 4 a tab click in the pop-out reaches the working copy of main
    await pop.click('.docktab[data-tab="routing"]');
    out.popTab = await until(async () => { const w = (await wins(main)).find(x => x.id === 'w2'); return w && w.active === 'routing' ? w.active : null; });
    out.dirtyAfterTab = await main.evaluate(() => !document.querySelector('#viewDirty').hidden);

    // 4b the View menu of main names both; a window that holds only Routing (view file) gets Mixer from there
    const away = async () => {
      await main.click('#layoutBtn');
      await main.waitForSelector('#layoutMenu.open [data-away="mixer"]');
      return main.evaluate(() => Object.fromEntries([...document.querySelectorAll('#layoutMenu [data-away]')].map(b => [b.dataset.away, b.textContent])));
    };
    await pop.evaluate(() => { const a = areaOf('mixer'); a.tabs = ['routing']; a.active = 'routing'; layoutChanged(); });
    await until(async () => { const w = (await wins(main)).find(x => x.id === 'w2'); return w && w.tabs === 'routing'; });
    out.awayPop = await away();
    out.awayPopClosed = await areas(pop);
    await main.click('#layoutMenu [data-away="mixer"]');
    out.awayPopBack = await until(() => pop.evaluate(() => shown('mixer') && areaOf('mixer').tabs.join(' ')));
    await pop.click('.docktab[data-tab="routing"]');
    await until(async () => { const w = (await wins(main)).find(x => x.id === 'w2'); return w && w.active === 'routing' && w.tabs === 'routing mixer'; });

    // 5 Save as… keeps window w2 in the view file
    main.once('dialog', d => d.accept('Two screens'));
    await main.evaluate(() => viewSaveAs());
    await main.waitForTimeout(500);
    const g = await api('getView', { name: 'two-screens' });
    const gw = (g.view && g.view.windows) || [];
    out.saved = { ok: g.ok, ids: gw.map(w => w.id), w2: gw[1] && gw[1].layout, bounds: !!(gw[1] && gw[1].bounds && gw[1].bounds.w > 0),
      dirty: await main.evaluate(() => !document.querySelector('#viewDirty').hidden), name: await main.evaluate(() => viewName) };

    // 6 switch to Arrange: w2 closes, Routing and Mixer in main
    const closed1 = closes(pop);
    await main.evaluate(() => switchView('arrange'));
    out.arrange = { closed: await closed1, main: await areas(main), bar: await bar(main) };

    // 7 back to the saved view: bar "Open", Open opens w2 again
    await main.evaluate(() => switchView('two-screens'));
    await main.waitForTimeout(900);
    out.back = { main: await areas(main), bar: await bar(main) };
    await shot(main, 'popout-bar-desktop.png');
    pop = await opens(async () => { out.awayMissing = await away(); await main.click('#layoutMenu [data-away="mixer"]'); });
    out.reopened = { url: pop.url().replace(/^.*\/ui/, '/ui'), pop: await areas(pop), bar: await bar(main),
      active: await pop.evaluate(() => routingView()) };

    // 8 reload of main: the pop-out stays open, no bar
    await main.reload();
    await ready(main, '#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]');
    await main.waitForTimeout(800);
    out.reload = { popOpen: !pop.isClosed(), main: await areas(main), bar: await bar(main), view: await main.evaluate(() => viewName) };

    // 9 ⇱ in the pop-out: back into main, the window closes
    const closed2 = closes(pop);
    await pop.click(MIXA + ' .lpopbtn');
    out.dockBack = { closed: await closed2, main: await until(async () => { const a = await areas(main); return a.some(x => x.includes('mixer')) ? a : null; }),
      wins: await wins(main), status: await status(main) };

    // 10 closing the window brings its components back
    pop = await opens(() => main.click('#layRoot ' + MIXA + ' .lpopbtn'));
    await pop.close({ runBeforeUnload: true });
    out.closeWin = { main: await until(async () => { const a = await areas(main); return a.some(x => x.includes('mixer')) ? a : null; }),
      wins: await wins(main), bar: await bar(main) };

    // 11 Undo in the status line takes ↗ back
    pop = await opens(() => main.click('#layRoot ' + MIXA + ' .lpopbtn'));
    const closed3 = closes(pop);
    await main.click('#status button');
    out.undo = { closed: await closed3, main: await until(async () => { const a = await areas(main); return a.some(x => x.includes('mixer')) ? a : null; }),
      wins: await wins(main) };

    // 12 the last component stays in main
    out.lastStays = await main.evaluate(() => {
      layout = layoutNormalize({ tabs: ['timeline'] });
      layoutChanged();
      popOutComponent('timeline');
      return { wins: popWins.length, status: document.querySelector('#status').textContent };
    });
    await main.evaluate(() => resetLayout());

    // phone: the ↗ button in the head of the main column
    const phone = await ctx.browser().newContext({ viewport: { width: 390, height: 844 } });
    const ph = await phone.newPage();
    watch(ph);
    await ph.goto(url);
    await ready(ph, '#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]');
    out.phoneBtn = await ph.evaluate(() => { const b = document.querySelector('#layRoot .larea[data-tabs~="timeline"] .lpopbtn'); return !!b && b.offsetParent !== null; });
    await shot(ph, 'popout-main-phone.png');
    await phone.close();
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
