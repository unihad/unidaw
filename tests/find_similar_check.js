// Find similar in the Flow UI (find_similar_flow in run_tests.py). Opens the
// UI of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// with the test project "find-similar" open. The way
// from the clip to the inserted hit: mark a part in the Audio editor, Find
// similar, Analyze, Stop, Analyze again, ▶, +; then the whole clip (clip popover), a track (track
// window). --part analyze: starts without analyzed samples; --part locked: ends
// with a reference from a folder locked for its licence.
//   node tests/find_similar_check.js --port <port> --kits <dir> --part analyze|locked [--width 1366 --height 768] [--shot <png prefix>]
// Output: one JSON line {...results, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), kits = arg('kits'), shot = arg('shot'), part = arg('part');
const width = +arg('width', 1366), height = +arg('height', 768);
const WATCH = ['findSamples', 'addClip', 'setClip', 'undo', 'createTrack'];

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
    // The window as the user sees it
    const win = () => page.evaluate(() => {
      const p = document.querySelector('#similarPop');
      if (!p) return null;
      const r = p.getBoundingClientRect();
      const small = [...p.querySelectorAll('#similarList button')].filter(b => { const q = b.getBoundingClientRect(); return q.width < 24 || q.height < 24; }).length;
      const lb = p.querySelector('#similarList').getBoundingClientRect();
      return { listHeight: Math.round(lb.height), what: p.querySelector('#similarWhat').textContent, rows: [...p.querySelectorAll('.samplerow')].map(x => x.dataset.name),
               msg: [...p.querySelectorAll('.simmsg')].map(x => x.textContent).join(' | '), err: !!p.querySelector('.simmsg.err'),
               foot: p.querySelector('#similarFoot').textContent, small,
               inside: r.left >= 0 && r.top >= 0 && r.right <= innerWidth && r.bottom <= innerHeight };
    });
    const settled = () => page.waitForFunction(() => { const l = document.querySelector('#similarList'); return l && l.children.length && !/^searching/.test(l.textContent); }, null, { timeout: 60000 });
    // The analysis runs with the lowest priority: on a loaded machine it takes
    // minutes, most of it before the counter moves (loading the model). So one
    // long limit; the error names the counter
    const analyzed = async () => {
      const t0 = Date.now();
      try {
        await page.waitForFunction(() => document.querySelectorAll('#similarList .samplerow').length > 0, null, { timeout: 600000 });
      } catch (e) {
        throw new Error('no hits after the analysis: ' + JSON.stringify(await win()));
      }
      return Math.round((Date.now() - t0) / 1000);
    };
    const last = () => { const p = Object.assign({}, sent[sent.length - 1]); return p; };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .clip[data-name="Beat loop"]'), null, { timeout: 30000 });
    await page.waitForTimeout(500);

    // Mark the first snare (0.5-1 s) in the Audio editor
    const b0 = await page.locator('#linearTracks .clip[data-name="Beat loop"]').first().boundingBox();
    await page.mouse.dblclick(b0.x + b0.width * 0.4, b0.y + b0.height / 2);
    await page.waitForFunction(() => shown('audioed') && !!document.querySelector('#aeView .aeclip svg.wave'), null, { timeout: 15000 });
    await page.waitForTimeout(300);
    const c = await page.locator('#aeView .aeclip').boundingBox(), px = await page.evaluate(() => ae.pps);
    await page.mouse.move(c.x + px * 0.52, c.y + c.height * 0.75);
    await page.mouse.down();
    await page.mouse.move(c.x + px * 0.98, c.y + c.height * 0.75, { steps: 6 });
    await page.mouse.up();
    await page.evaluate(() => { cursorPos = 4; drawCursor(); });

    // No analysis yet: the window says so and leads to Analyze
    await page.click('#aeSimilar');
    await settled();
    out.like = last().like;
    if (part === 'analyze') {
      await page.waitForFunction(() => /Analyze/.test(document.querySelector('#similarFoot').textContent), null, { timeout: 15000 });
      out.empty = await win();
      await snap('analyze');
      // The list says that it runs, not "Press Analyze" any more; Stop brings
      // the first text back (it answers when the model is loaded: long limit)
      const click = (text) => page.locator('#similarFoot button', { hasText: text }).click();
      const says = (list, foot, timeout) => page.waitForFunction(([l, f]) => document.querySelector('#similarList').textContent.includes(l)
        && [...document.querySelectorAll('#similarFoot button')].some(b => b.textContent === f), [list, foot], { timeout })
        .catch(async () => { throw new Error('the list does not say "' + list + '" with ' + foot + ': ' + JSON.stringify(await win())); });
      await click('Analyze');
      await says('being analyzed', 'Stop', 60000);
      out.running = await win();
      await snap('running');
      await click('Stop');
      await says('no sound analysis yet', 'Analyze', 600000);
      out.stopped = await win();
      await click('Analyze');
      await says('being analyzed', 'Stop', 60000);
      out.analysisSeconds = await analyzed();
    }
    await page.waitForFunction(() => document.querySelectorAll('#similarList .samplerow').length > 0, null, { timeout: 60000 });
    out.hits = await win();
    await snap('hits');

    // ▶ plays the file and changes nothing; + puts it at the playhead
    const n = sent.length;
    await page.locator('#similarList .samplerow').first().locator('button', { hasText: '▶' }).click();
    await page.waitForTimeout(300);
    out.play = { file: audio[audio.length - 1] || '', ops: sent.slice(n).map(s => s.op) };
    await page.locator('#similarList .samplerow').first().locator('button', { hasText: '+' }).click();
    await page.waitForFunction((nm) => !!document.querySelector('#linearTracks .clip[data-name="' + nm + '"]'), out.hits.rows[0], { timeout: 15000 });
    out.add = { ops: sent.slice(n).map(s => s.op), params: last(), status: await page.evaluate(() => (document.querySelector('#status .msg') || {}).textContent || ''), open: !!(await win()) };
    await snap('added');

    // The filter narrows the hits
    await page.selectOption('#similarPop select[data-filter="category"]', 'kick');
    await page.waitForTimeout(150);
    await settled();
    out.filter = await win();
    await page.selectOption('#similarPop select[data-filter="category"]', '');
    await settled();
    await page.keyboard.press('Escape');
    out.closedByEsc = (await win()) === null;

    // The whole clip, from the clip popover
    await page.evaluate(() => { const t = lastState.trackList.find(x => x.name === 'Beat'); openClipPop(document.querySelector('#linearTracks .clip[data-name="Beat loop"]'), t.clips[0], t); });
    await page.click('#clipSimilar');
    await settled();
    out.clip = { like: last().like, ...(await win()) };
    await page.keyboard.press('Escape');

    // A track, from its track window
    await page.evaluate(() => { const t = lastState.trackList.find(x => x.name === 'Hats'); toggleTrackWin(t, document.querySelector('.ltrow[data-name="Hats"] .ltlabel')); });
    await page.click('#trackWinSimilar');
    await settled();
    out.track = { like: last().like, ...(await win()) };
    await snap('track');

    // Material of a locked folder is no reference: the reason shows
    if (part === 'locked') {
      await page.evaluate((d) => api('sampleLibraries', { noAnalysis: d }, false), kits);
      await page.evaluate(() => similarRun());
      await settled();
      await page.waitForFunction(() => /no analysis: /.test(document.querySelector('#similarFoot').textContent), null, { timeout: 15000 });
      out.locked = await win();
      await snap('locked');
    }
  } catch (e) {
    out.errors.push(String(e).split('\n').slice(0, 3).join(' '));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
