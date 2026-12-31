// The + of a chain offers only what fits (chain_fit_flow in run_tests.py).
// Headless Chromium (playwright, NODE_PATH), test project "track-window" with
// an empty MIDI track "Empty": the classes in the + of an audio track, of a
// MIDI track with and without an instrument, in Simple, in the track window
// and in the matrix; its search leaves out what does not fit; MIDI Modifier
// on Bass and a linked module are one op each.
//   node tests/chain_fit_check.js --port <port> [--width w --height h] [--shot <prefix>]
// Output: one JSON line {simple, window, matrix, search, midi, link, reject, errors}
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
      if (['addPlugin', 'linkPlugin', 'setChain', 'removePlugin', 'connect'].includes(b.op)) sent.push(b.op + ' ' + (b.at || ''));
      if (b.op === 'search') out.searchFilter = b.filter || null;
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.chain[data-name="Bass"]', { state: 'attached', timeout: 30000 });
    await page.evaluate(async () => {
      pluginCatalog = (await api('listPlugins', {}, false)).plugins || [];
      showComponent('routing');
      renderRouting();
    });
    // Classes a list offers, without the links of existing modules
    const classes = sel => page.evaluate(s => {
      const all = new Set();
      for (const o of document.querySelector(s).options) { try { const c = JSON.parse(o.value).class; if (c) all.add(c); } catch (e) {} }
      return [...all].sort();
    }, sel);
    const status = () => page.evaluate(() => document.querySelector('#status').textContent);
    const settle = () => page.waitForTimeout(1500);

    await page.evaluate(() => document.querySelector('.rmodes button[data-mode="simple"]').click());
    const plus = n => `#routing .chain[data-name="${n}"] .chainadd`;
    out.simple = {};
    for (const n of ['Guitar', 'Bass', 'Empty', 'Band']) out.simple[n] = await classes(plus(n));

    // MIDI Modifier behind the chain of Bass: one op, in front of the 4OSC
    const mod = await page.evaluate(() => JSON.stringify(pluginCatalog.find(p => p.name === 'MIDI Modifier')));
    await page.selectOption(plus('Bass'), mod);
    await settle();
    out.midi = { ops: sent.splice(0), status: await status(),
                 slots: await page.$$eval('#routing .chain[data-name="Bass"] .slot .sname', l => l.map(e => e.textContent)) };
    if (shot) {
      await page.evaluate(() => document.querySelector('#routing .chain[data-name="Bass"]').scrollIntoView({ block: 'center' }));
      await page.screenshot({ path: shot + '-simple.png' });
    }

    // A link of Guitar Comp for Bass: one op
    const link = await page.evaluate(() => JSON.stringify({ link: lastState.routing.plugins.find(p => p.label === 'Guitar Comp').id }));
    await page.selectOption(plus('Bass'), link);
    await settle();
    out.link = { ops: sent.splice(0), n: await page.locator('#routing .chain[data-name="Bass"] .slot').count() };

    // What the daemon refuses names the plugin and leaves nothing behind
    out.reject = await page.evaluate(async () => {
      const n = lastState.routing.plugins.length;
      const p = pluginCatalog.find(x => x.name === '4OSC');
      await addPluginTo(p, { track: lastState.trackList.find(t => t.name === 'Guitar').index, at: 'chain' }, '');
      const text = document.querySelector('#status').textContent;
      return { text, before: n, after: (await api('routing', { matrix: false }, false)).plugins.length };
    });
    sent.splice(0);

    // The search of the + of Guitar: "4OSC" has no hit, a compressor has
    const search = async q => {
      await page.fill('#paletteInput', q);
      await page.waitForTimeout(1500);
      return page.$$eval('#paletteList .phit[data-kind="plugin"]', l => l.map(e => e.dataset.title));
    };
    await page.selectOption(plus('Guitar'), 'search');
    await page.waitForSelector('#paletteInput', { state: 'visible' });
    out.search = { osc: await search('4OSC'), comp: await search('Compressor') };
    await page.keyboard.press('Escape');
    await page.waitForTimeout(600);

    await page.evaluate(() => document.querySelector('.rmodes button[data-mode="complex"]').click());
    await page.waitForSelector('.rmatrix .rrow select', { state: 'attached', timeout: 10000 });
    out.matrix = await page.evaluate(() => Object.fromEntries([...document.querySelectorAll('.rmatrix .rrow')].filter(e => e.querySelector('select')).map(e => {
      const cls = new Set();
      for (const o of e.querySelector('select').options) { try { cls.add(JSON.parse(o.value).class); } catch (x) {} }
      return [e.querySelector('select').title.replace(/^.*end of (.*)'s chain$/, '$1'), [...cls].sort()];
    })));
    if (shot) await page.screenshot({ path: shot + '-matrix.png' });
  } catch (e) { out.errors.push(String(e)); }
  await browser.close();
  console.log(JSON.stringify(out));
})();
