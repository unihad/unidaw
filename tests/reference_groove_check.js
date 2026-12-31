// Groove of a reference in the Flow UI (reference_groove_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "reference-groove" open: Groove in the
// Reference panel gives a card with the swing and a cell per grid step, Apply
// puts it on all clips of Bass (one batch) or one clip (quantizeClip), Undo in
// the status line and Ctrl+Z take it back in one step, half strength, grid and hits read again;
// then the phone size.
//   node tests/reference_groove_check.js --port <port> [--shot <dir>]
// Output: one JSON line {card, tidy, targets, all, undone, keys, half, bad, picked, eighths, kick, sent, roll, phone, errors}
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
  const CARD = '#aList .res[data-op="extractGroove"]';
  const card = (page) => page.evaluate(sel => {
    const c = document.querySelector(sel), cells = [...c.querySelectorAll('.grooveslots > span')];
    return { swing: c.querySelector('.grooveswing').textContent, cells: cells.length, dots: c.querySelectorAll('.grooveslots i').length,
             tips: cells.slice(0, 2).map(x => x.title), grid: c.querySelector('.groovegrid').value, hits: c.querySelector('.groovehits').value };
  }, CARD);
  // The controls of the two rows inside the card, side by side without overlap
  const tidy = (page) => page.evaluate(sel => {
    const c = document.querySelector(sel).getBoundingClientRect();
    return [...document.querySelectorAll(sel + ' .grooveapply')].every(row => {
      const r = [...row.children].map(x => x.getBoundingClientRect());
      return r.every((b, i) => b.width > 5 && b.left >= c.left && b.right <= c.right && (!i || b.left >= r[i - 1].right - 0.5))
        && row.querySelector('select').getBoundingClientRect().width >= 60;
    });
  }, CARD);
  const status = (page) => page.evaluate(() => document.querySelector('#status .msg').textContent);
  const beats = (page, track, name) => page.evaluate(async ([track, name]) =>
    (await api('clipPeaks', { track, name }, false)).notes.slice(0, 6).map(n => Math.round(n.beat * 1000) / 1000), [track, name]);
  const said = (page, text) => page.waitForFunction(t => document.querySelector('#status .msg').textContent.includes(t), text, { timeout: 30000 });
  const picture = async (page, name) => {
    if (!shot) return;
    await page.evaluate(sel => document.querySelector(sel + ' .groovego').scrollIntoView({ block: 'nearest' }), CARD);
    await page.screenshot({ path: path.join(shot, `agent-daw-reference-groove-${name}.png`) });
  };

  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    const page = await ctx.newPage();
    const sent = [];
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try {
        const b = JSON.parse(rq.postData() || '{}');
        if (b.op === 'extractGroove') sent.push([b.op, b.grid, b.instrument || '']);
        if (b.op === 'quantizeClip') sent.push([b.op, b.track, b.name, b.strength]);
        if (b.op === 'batch') sent.push([b.op, ...b.commands.map(c => c.op + ' ' + c.name)]);
        if (b.op === 'undo') sent.push([b.op, b.steps || 1]);
      } catch (e) {}
    });

    await page.goto(url);
    await page.waitForSelector('.clip', { timeout: 30000 });
    await page.waitForFunction(() => !document.getElementById('refGrooveBtn').disabled, null, { timeout: 10000 });
    await page.click('#refGrooveBtn');
    await page.waitForSelector(CARD, { timeout: 120000 });
    out.card = await card(page);
    out.tidy = await tidy(page);
    out.targets = await page.evaluate(sel => [...document.querySelector(sel + ' .groovetarget').options].map(o => o.textContent), CARD);
    await picture(page, 'desktop');

    if (shot) {   // tall enough for the whole card
      await page.setViewportSize({ width: 1366, height: 1200 });
      await picture(page, 'whole-card');
      await page.setViewportSize({ width: 1366, height: 768 });
    }

    // All clips of Bass, Undo in one click
    await page.selectOption(CARD + ' .groovetarget', { label: 'Bass · all 2 clips' });
    await page.click(CARD + ' .groovego');
    await said(page, 'groove on "Bass"');
    out.all = { say: await status(page), a: await beats(page, 'Bass', 'Line A'), b: await beats(page, 'Bass', 'Line B') };
    await picture(page, 'applied');
    await page.click('#status .toastbtn');
    await page.waitForFunction(async () => Math.abs((await api('clipPeaks', { track: 'Bass', name: 'Line A' }, false)).notes[1].beat - 0.25) < 0.001, null, { timeout: 15000, polling: 300 });
    out.undone = { a: await beats(page, 'Bass', 'Line A'), b: await beats(page, 'Bass', 'Line B') };

    // The whole Apply is one undo step: Ctrl+Z and Ctrl+Shift+Z, a second Apply is its own step
    const both = async () => ({ a: await beats(page, 'Bass', 'Line A'), b: await beats(page, 'Bass', 'Line B') });
    const press = async (key, op) => {
      const reply = page.waitForResponse(r => r.url().endsWith('/command') && JSON.parse(r.request().postData() || '{}').op === op, { timeout: 15000 });
      await page.keyboard.press(key);
      await (await reply).finished();
      return both();
    };
    const applyAll = async () => {
      const reply = page.waitForResponse(r => r.url().endsWith('/command') && JSON.parse(r.request().postData() || '{}').op === 'batch', { timeout: 15000 });
      await page.click(CARD + ' .groovego');
      await (await reply).finished();
      await page.waitForFunction(sel => !document.querySelector(sel + ' .groovego').disabled, CARD, { timeout: 15000 });
      await page.evaluate(() => document.activeElement && document.activeElement.blur());
    };
    out.keys = { redoButton: await press('Control+Shift+z', 'redo'), undo: await press('Control+z', 'undo') };
    await applyAll();
    await page.fill(CARD + ' .groovestrength', '50');
    await applyAll();
    out.keys.undoSecond = await press('Control+z', 'undo');
    out.keys.undoFirst = await press('Control+z', 'undo');
    out.keys.redoFirst = await press('Control+Shift+z', 'redo');
    out.keys.undoAgain = await press('Control+z', 'undo');
    await page.fill(CARD + ' .groovestrength', '100');

    // One clip that is open in the piano roll, half the way; a wrong strength sends nothing
    await page.evaluate(async () => {
      const tr = lastState.trackList.find(t => (t.clips || []).some(c => c.name === 'Line A'));
      await openClipEdit(tr, tr.clips.find(c => c.name === 'Line A'));
    });
    await page.selectOption(CARD + ' .groovetarget', { label: 'Bass · Line A' });
    await page.fill(CARD + ' .groovestrength', '150');
    await page.click(CARD + ' .groovego');
    await said(page, 'strength');
    out.bad = await status(page);
    await page.fill(CARD + ' .groovestrength', '50');
    await page.click(CARD + ' .groovego');
    await said(page, 'groove on "Line A"');
    out.half = { say: await status(page), a: await beats(page, 'Bass', 'Line A'), b: await beats(page, 'Bass', 'Line B') };
    await page.waitForFunction(() => prNotes.some(n => Math.abs(n.start - (0.25 + 0.0375) * 0.6) < 0.01), null, { timeout: 10000 }).catch(() => {});
    out.roll = await page.evaluate(() => prNotes.map(n => n.start).sort((a, b) => a - b).slice(0, 2));

    // Grid and hits read again in the same card
    await page.selectOption(CARD + ' .groovegrid', '1/8');
    await page.waitForFunction(sel => document.querySelectorAll(sel + ' .grooveslots > span').length === 8, CARD, { timeout: 60000 });
    out.eighths = await card(page);
    await page.selectOption(CARD + ' .groovehits', 'kick');
    await page.waitForFunction(sel => document.querySelectorAll(sel + ' .grooveslots i').length < 8, CARD, { timeout: 60000 });
    out.kick = await card(page);
    out.cards = await page.evaluate(sel => document.querySelectorAll(sel).length, CARD);

    // A selected clip is the first choice of a new card
    await page.evaluate(() => { const i = lastState.trackList.find(t => (t.clips || []).some(c => c.name === 'Line B')).index; selectedClip = { track: i, name: 'Line B' }; });
    await page.click('#refGrooveBtn');
    await page.waitForFunction(sel => document.querySelectorAll(sel).length === 2, CARD, { timeout: 60000 });
    out.picked = await page.evaluate(sel => document.querySelector(sel + ' .groovetarget').selectedOptions[0].textContent, CARD);
    out.sent = sent;
    await ctx.close();

    const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    const pp = await pctx.newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await pp.goto(url);
    await pp.waitForSelector('#layoutBtn', { timeout: 30000 });
    await pp.waitForFunction(() => !document.getElementById('refGrooveBtn').disabled, null, { timeout: 15000 });
    await pp.evaluate(() => { showComponent('analysis'); return doExtractGroove(); });
    await pp.waitForSelector(CARD + ' .groovego', { state: 'visible', timeout: 120000 });
    await picture(pp, 'phone');
    out.phone = await pp.evaluate(sel => ({
      inside: ['.grooveslots', '.groovetarget', '.groovestrength', '.groovego'].every(k => {
        const r = document.querySelector(sel + ' ' + k).getBoundingClientRect();
        return r.width > 0 && r.left >= 0 && r.right <= innerWidth;
      }), scrollX: document.documentElement.scrollWidth > innerWidth }), CARD);
    out.phone.tidy = await tidy(pp);
    await pctx.close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
