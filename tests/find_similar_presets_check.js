// Find similar presets in the Flow UI (find_similar_presets_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless Chromium
// (playwright, NODE_PATH) with the test project "find-similar-presets" open. The
// way from the clip to the loaded preset: Audio editor, Find similar, Presets,
// ▶, class filter, + on the track Synth, Undo, + on a new MIDI track, back to
// Samples; then the track window of Synth.
//   node tests/find_similar_presets_check.js --port <port> [--width 1366 --height 768] [--shot <png prefix>]
// Output: one JSON line {...results, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), shot = arg('shot');
const width = +arg('width', 1366), height = +arg('height', 768);
const WATCH = ['findSamples', 'findPresets', 'previewPlugin', 'pickInstrument', 'createTrack', 'loadPreset', 'addPlugin', 'undo'];

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [], audio = [];
    page.on('request', rq => {
      if (rq.url().includes('/audio?')) audio.push(decodeURIComponent(rq.url().split('path=')[1]));
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (WATCH.includes(body.op)) sent.push(body);
    });
    const snap = async (name) => { if (shot) await page.screenshot({ path: shot + '-' + name + '.png' }); };
    const status = () => page.evaluate(() => (document.querySelector('#status .msg') || {}).textContent || '');
    const win = () => page.evaluate(() => {
      const p = document.querySelector('#similarPop');
      if (!p) return null;
      const r = p.getBoundingClientRect();
      const small = [...p.querySelectorAll('.simkind button, #similarList button')].filter(b => { const q = b.getBoundingClientRect(); return q.width < 24 || q.height < 24; }).length;
      return { listHeight: Math.round(p.querySelector('#similarList').getBoundingClientRect().height), what: p.querySelector('#similarWhat').textContent,
               rows: [...p.querySelectorAll('.samplerow')].map(x => x.dataset.name), kinds: [...p.querySelectorAll('.samplerow .sfolder')].map(x => x.textContent),
               foot: p.querySelector('#similarFoot').textContent, small,
               inside: r.left >= 0 && r.top >= 0 && r.right <= innerWidth && r.bottom <= innerHeight };
    });
    const settled = () => page.waitForFunction(() => { const l = document.querySelector('#similarList'); return l && l.children.length && !/^searching/.test(l.textContent); }, null, { timeout: 60000 });
    const last = (op) => Object.assign({}, sent.filter(s => s.op === op).pop());
    const instrument = () => page.evaluate(() => {
      const t = lastState.trackList.find(x => x.name === 'Synth');
      const p = lastState.routing.plugins.find(q => q.class === 'instrument' && t.routes.some(r => r.id === q.id));
      return p ? p.name : '';
    });
    const first = (text) => page.locator('#similarList .samplerow').first().locator('button', { hasText: text });

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .clip[data-name="Bass line"]'), null, { timeout: 30000 });
    await page.waitForTimeout(500);

    const b0 = await page.locator('#linearTracks .clip[data-name="Bass line"]').first().boundingBox();
    await page.mouse.dblclick(b0.x + b0.width * 0.4, b0.y + b0.height / 2);
    await page.waitForFunction(() => shown('audioed') && !!document.querySelector('#aeView .aeclip svg.wave'), null, { timeout: 15000 });
    await page.waitForTimeout(300);
    await page.click('#aeSimilar');
    await settled();
    await page.click('#similarPresets');
    await settled();
    out.like = last('findPresets').like;
    out.installed = last('findPresets').installed;
    out.hits = await win();
    await snap('hits');

    // ▶ renders the preset and plays it; the song stays
    let n = sent.length;
    await first('▶').click();
    await page.waitForFunction(() => /^preview of/.test((document.querySelector('#status .msg') || {}).textContent || ''), null, { timeout: 60000 });
    await page.waitForTimeout(200);
    out.play = { ops: sent.slice(n).map(s => s.op), params: last('previewPlugin'), file: audio[audio.length - 1] || '', status: await status() };

    await page.selectOption('#similarClass', 'bass');
    await page.waitForTimeout(150);
    await settled();
    const f = await win();
    out.filter = { cls: last('findPresets').class, rows: f.rows, other: f.kinds.filter(k => !/ · bass · /.test(k)).length };

    // + in place of the instrument of Synth, Undo in the status line
    await page.selectOption('#similarTo', 'Synth');
    n = sent.length;
    await first('+').click();
    await page.waitForFunction(() => /^loaded/.test((document.querySelector('#status .msg') || {}).textContent || ''), null, { timeout: 60000 });
    const st = await status();
    await page.waitForFunction(() => { const t = lastState.trackList.find(x => x.name === 'Synth'); return !lastState.routing.plugins.some(q => q.name === '4OSC' && t.routes.some(r => r.id === q.id)); }, null, { timeout: 30000 });
    out.add = { ops: sent.slice(n).map(s => s.op), params: last('pickInstrument'), status: st, open: !!(await win()), instrument: await instrument() };
    await snap('loaded');
    await page.locator('#status button', { hasText: 'Undo' }).first().click();
    await page.waitForFunction(() => { const t = lastState.trackList.find(x => x.name === 'Synth'); return lastState.routing.plugins.some(q => q.name === '4OSC' && t.routes.some(r => r.id === q.id)); }, null, { timeout: 30000 });
    out.undone = await instrument();

    // + on a new MIDI track, named after the preset
    await page.selectOption('#similarTo', '');
    n = sent.length;
    await first('+').click();
    await page.waitForFunction(() => /new MIDI track/.test((document.querySelector('#status .msg') || {}).textContent || ''), null, { timeout: 60000 });
    const made = last('createTrack').name;
    await page.waitForFunction((nm) => lastState.trackList.some(t => t.name === nm), made, { timeout: 30000 });
    out.newTrack = { ops: sent.slice(n).map(s => s.op), name: made, shown: true };

    await page.click('#similarSamples');
    await settled();
    out.samples = { op: sent[sent.length - 1].op, what: (await win()).what };
    await page.keyboard.press('Escape');

    // A track, from its track window
    await page.evaluate(() => { const t = lastState.trackList.find(x => x.name === 'Synth'); toggleTrackWin(t, document.querySelector('.ltrow[data-name="Synth"] .ltlabel')); });
    await page.click('#trackWinSimilarPresets');
    await settled();
    out.track = { like: last('findPresets').like, ...(await win()) };
    await snap('track');
  } catch (e) {
    out.errors.push(String(e).split('\n').slice(0, 3).join(' '));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
