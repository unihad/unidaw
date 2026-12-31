// "+ send" of a MIDI track into an effect bus (midi_send_flow in
// run_tests.py). Headless Chromium (playwright, NODE_PATH), test project
// "track-window": in Simple, Mixer and track window of Bass (4OSC) the list has
// the reverb Space, choosing it sends one connect from the end of the chain,
// the row stays editable in Simple; Undo before the next view.
//   node tests/midi_send_check.js --port <port> [--width w --height h] [--shot <prefix>]
// Output: one JSON line {simple, mixer, window: {offers, ops, edge, complex, chips}, frozen, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), width = +arg('width', 1366), height = +arg('height', 768), shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let b = {};
      try { b = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (b.op === 'connect') sent.push({ from: b.from, to: b.to, send: b.send, level: b.level });
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.chain[data-name="Bass"]', { state: 'attached', timeout: 30000 });
    await page.waitForTimeout(500);
    const space = await page.evaluate(() => lastState.routing.plugins.find(p => p.label === 'Space').id);
    const bass = () => page.evaluate(() => {
      const id = 't' + lastState.trackList.find(t => t.name === 'Bass').index;
      const c = lastState.routing.chains.find(x => x.id === id);
      return { complex: c.complex, post: c.postSends.map(x => [x.from, x.to, x.level]), last: c.plugins[c.plugins.length - 1] };
    });

    // A refresh may still be on its way: look until it is so, 5 s at most
    const soon = async fn => { for (let i = 0; i < 50; ++i) { if (await fn()) return true; await page.waitForTimeout(100); } return false; };

    const run = async (name, root, chipSel) => {
      const list = page.locator(root + ' select').filter({ has: page.locator('option', { hasText: '+ send' }) });
      const r = out[name] = {};
      r.offers = await list.evaluate(s => [...s.options].map(o => o.textContent).slice(1));
      const k = sent.length;
      await list.selectOption(space);
      await page.waitForFunction(([s, q]) => [...document.querySelectorAll(s)].some(e => e.textContent.includes('Space')),
        [root + ' ' + chipSel], { timeout: 10000 });
      r.ops = sent.slice(k);
      Object.assign(r, await bass());
      r.again = await list.count() ? await list.evaluate(s => [...s.options].map(o => o.textContent).slice(1)) : [];
      if (shot) {
        await page.locator(root + ' ' + chipSel).first().scrollIntoViewIfNeeded();
        await page.screenshot({ path: `${shot}-${name}.png` });
      }
      await page.evaluate(async () => { await api('undo'); refresh(); });
      r.undone = await soon(async () => (await bass()).post.length === 0);
    };

    await page.evaluate(() => showComponent('routing'));
    await run('simple', '#routing .chain[data-name="Bass"]', '.csend');
    await page.evaluate(() => showComponent('mixer'));
    await run('mixer', '.mxstrip[data-name="Bass"]', '.mxto');
    await page.click('.ltrow[data-name="Bass"]:not(.lanerow) .ltlabel');
    await page.waitForSelector('#trackWin[data-track="Bass"]');
    await run('window', '#trackWin[data-track="Bass"]', '.csend');
    await page.keyboard.press('Escape');

    // Frozen: no "+ send" that could only fail
    await page.evaluate(async () => { showComponent('routing'); await api('freezeTrack', { track: 'Bass' }); refresh(); });
    const count = () => page.locator('#routing .chain[data-name="Bass"] .sendsel').count();
    out.frozen = await soon(async () => await count() === 0);
    await page.evaluate(async () => { await api('freezeTrack', { track: 'Bass', on: false }); refresh(); });
    out.thawed = await soon(async () => await count() === 1);
  } catch (e) {
    out.errors.push(String(e).split('\n').slice(0, 3).join(' '));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
