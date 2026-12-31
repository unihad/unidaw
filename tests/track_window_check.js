// Track window in the Flow UI (track_window_flow in run_tests.py). Opens the
// UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "track-window" open. A click on the head
// of Keys opens the window of only that track (chain, instrument, output,
// input, connections) without an op; a second click closes it, a click on
// another head switches; Replace…, + (module), Output and + send call their
// ops; Parameters shows the card in the window; a double-click on a name
// (track, module, group) still renames, typing replaces the old name; Esc and a click outside close it.
//   node tests/track_window_check.js --port <port> [--width w --height h] [--shot <png>]
// Output: one JSON line {...results, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const width = +arg('width', 1366);
const height = +arg('height', 768);
const shot = arg('shot');
const phone = width < 600;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'routing', 'treeState',
                  'listAutomatable', 'guideStatus', 'guideState', 'listPlugins', 'listParameters', 'listSamples', 'pluginInfo', 'getDeviceView',
                  'clipPeaks'];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body.op);
    });
    const ops = async (fn, wait = 600) => { const k = sent.length; await fn(); await page.waitForTimeout(wait); return sent.slice(k); };
    const head = name => '.ltrow[data-name="' + name + '"]:not(.lanerow) .ltlabel';
    const win = () => page.evaluate(() => {
      const w = document.querySelector('#trackWin');
      if (!w) return null;
      const r = w.getBoundingClientRect();
      return { track: w.dataset.track, title: w.querySelector('.poptitle').textContent,
               inside: r.left >= 0 && r.top >= 0 && r.right <= innerWidth + 0.5 && r.bottom <= innerHeight + 0.5,
               slots: [...w.querySelectorAll('.chain .slot .sname')].map(e => e.textContent),
               sends: [...w.querySelectorAll('.chain .csend')].map(e => e.firstChild.textContent),
               out: (w.querySelector('#trackWinOut') || {}).value,
               outOptions: [...w.querySelectorAll('#trackWinOut option')].map(o => o.textContent),
               instr: (w.querySelector('#trackWinInstr') || {}).textContent || null,
               heads: [...w.querySelectorAll('.twhead')].map(e => e.textContent),
               outOf: [...w.querySelectorAll('.twcons .twlist')].map(l => [...l.querySelectorAll('.twrow > span')].map(e => e.textContent)),
               cells: w.querySelectorAll('.rcell').length,
               card: (w.querySelector('.plugcard') || {}).dataset ? (w.querySelector('.plugcard').dataset.card || null) : null,
               headCovered: (() => {   // the window leaves the head of its track free
                 const h = document.querySelector('.ltrow[data-name="' + w.dataset.track + '"]:not(.lanerow) .ltlabel');
                 if (!h) return null;
                 const b = h.getBoundingClientRect(), x = b.left + 20, y = b.top + b.height / 2;
                 return !h.contains(document.elementFromPoint(x, y));
               })() };
    });

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector(head('Keys'), { timeout: 30000 });
    await page.waitForTimeout(800);
    // what a click in the middle of the head hits (the guide and users click there)
    out.centerHit = await page.evaluate(sel => {
      const h = document.querySelector(sel), b = h.getBoundingClientRect();
      const e = document.elementFromPoint(b.left + b.width / 2, b.top + b.height / 2);
      return e ? (e.closest('button, select, input, .ltname') ? 'control' : 'head') : null;
    }, head('Keys'));

    // 1 click on the head of Keys: the window, no op
    out.openOps = await ops(() => page.click(head('Keys')));
    out.keys = await win();
    if (shot) await page.screenshot({ path: shot });

    // 2 the same head again closes it, a click on another head switches
    await page.click(head('Keys'));
    await page.waitForTimeout(300);
    out.closedBySecond = !(await win());
    await page.click(head('Keys'));
    await page.waitForTimeout(300);
    out.switchOps = await ops(() => page.click(head('Guitar')));
    out.guitar = await win();
    if (shot) await page.screenshot({ path: shot.replace(/\.png$/, '-guitar.png') });

    // 3 Esc closes it, a click outside too
    await page.keyboard.press('Escape');
    await page.waitForTimeout(200);
    out.closedByEsc = !(await win());
    await page.click(head('Keys'));
    await page.waitForTimeout(300);
    // a spot outside the window (on the phone it sits below the row)
    const spot = await page.evaluate(() => {
      const r = document.querySelector('#trackWin').getBoundingClientRect();
      return r.bottom < innerHeight - 30 ? [innerWidth / 2, innerHeight - 20] : [innerWidth / 2, Math.max(5, r.top - 12)];
    });
    await page.mouse.click(spot[0], spot[1]);
    await page.waitForTimeout(300);
    out.closedOutside = !(await win());

    if (!phone) {
      await page.evaluate(async () => { pluginCatalog = (await api('listPlugins', {}, false)).plugins || []; });
      await page.click(head('Keys'));
      await page.waitForTimeout(300);

      // 4 Replace 4OSC…: the instrument popover over the window, pickInstrument
      await page.click('#trackWinInstr');
      await page.waitForSelector('#swatchPop .instrlist button', { timeout: 10000 });
      out.instrOps = await ops(() => page.click('#swatchPop .instrlist button >> text="4OSC"'), 1200);
      out.afterInstr = await win();

      // 5 + at the end of the chain: addPlugin into the chain
      const comp = await page.evaluate(() => JSON.stringify((pluginCatalog || []).find(p => p.name === 'Compressor' && p.format === 'builtin')));
      out.addOps = await ops(() => page.selectOption('#trackWin .chainadd', comp), 1500);
      out.afterAdd = await win();

      // 6 Parameters of the instrument: the card in the window
      await page.click('#trackWinInstrParams');
      await page.waitForSelector('#trackWin .plugcard', { timeout: 10000 });
      out.afterParams = await win();
      out.cards = await page.evaluate(() => document.querySelectorAll('.plugcard[data-card]').length);   // not in the Routing panel too

      // 7 Output: the group Band
      const band = await page.evaluate(() => (lastState.routing.groups || []).find(g => g.name === 'Band').id);
      out.groupOps = await ops(() => page.selectOption('#trackWinOut', band), 1500);
      out.afterGroup = await win();
      out.keysInGroup = await page.evaluate(() => !!document.querySelector('.ltrow[data-name="Keys"].ingroup'));

      // 8 + send of Guitar to Space
      await page.click(head('Guitar'));
      await page.waitForTimeout(400);
      const space = await page.evaluate(() => lastState.routing.plugins.find(p => p.label === 'Space').id);
      out.sendOps = await ops(() => page.selectOption('#trackWin[data-track="Guitar"] .sendsel', space), 1500);
      out.afterSend = await win();
    }

    // 9 a double-click on the name still renames
    await page.dblclick('.ltrow[data-name="Bass"]:not(.lanerow) .ltname');
    await page.waitForTimeout(200);
    out.renameEditable = await page.evaluate(() => document.activeElement && document.activeElement.classList.contains('ltname')
                                                   && document.activeElement.isContentEditable);
    out.renameSelected = await page.evaluate(() => getSelection().toString());
    if (shot) await page.screenshot({ path: shot.replace(/\.png$/, '-rename.png') });
    await page.keyboard.type('Low end');
    out.renameText = await page.evaluate(() => document.activeElement.textContent);
    out.renameOps = await ops(() => page.keyboard.press('Enter'), 1200);
    await page.waitForSelector('.ltrow[data-name="Low end"]', { timeout: 10000 });
    out.renamed = true;
    out.afterRename = await win();

    // 10 module and group: the whole old name (two words) is selected too
    const rename = async (sel, text, what) => {
      const r = {};
      await page.dblclick(sel);
      await page.waitForTimeout(200);
      r.selected = await page.evaluate(() => getSelection().toString());
      if (shot) await page.screenshot({ path: shot.replace(/\.png$/, '-rename-' + what + '.png') });
      await page.keyboard.type(text);
      r.text = await page.evaluate(() => document.activeElement.isContentEditable ? document.activeElement.textContent : null);
      r.ops = await ops(() => page.keyboard.press('Enter'), 1200);
      r.shown = await page.evaluate(q => (document.querySelector(q) || {}).textContent, sel);
      return r;
    };
    await page.click(head('Guitar'));
    await page.waitForSelector('#trackWin[data-track="Guitar"] .slot .sname', { timeout: 10000 });
    out.moduleRename = await rename('#trackWin[data-track="Guitar"] .slot .sname', 'Glue', 'module');
    await page.keyboard.press('Escape');
    await page.evaluate(async () => {
      await api('groupMix', { group: lastState.routing.groups.find(g => g.name === 'Band').id, name: 'Lead Vox' });
      await refresh();
    });
    await page.waitForFunction(() => (document.querySelector('.grouprow .ltname') || {}).textContent === 'Lead Vox', null, { timeout: 10000 });
    out.groupRename = await rename('.grouprow .ltname', 'Choir', 'group');
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
