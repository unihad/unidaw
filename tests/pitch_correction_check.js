// Pitch correction in the audio editor (pitch_correction_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "pitch-correction" open, double-clicks the
// clip, presses Pitch, then: a click on note 1 and Snap, a click on note 3 and
// Flatten, a drag of note 2 two semitones up, Reset without a selection.
// Records the ops the page sends per gesture.
//   node tests/pitch_correction_check.js --port <port> --clip <name>
//        [--width 1366 --height 768] [--shot <png>]
// Output: one JSON line {notes, labels, bar, steps: {name: [ops]}, params: {name: {...}}, inside, scroll, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), clip = arg('clip');
const width = +arg('width', 1366), height = +arg('height', 768);
const shot = arg('shot');
const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
              'clipPeaks', 'listGuides', 'guideStatus', 'listUiComments', 'agentStatus', 'listViews', 'getView', 'analyzePitch'];

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], steps: {}, params: {} };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('console', m => { if (m.type() === 'error' && !/favicon/.test(m.text())) out.errors.push('console: ' + m.text()); });
    const sent = [], answers = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body);
    });
    page.on('response', async rs => {
      if (!rs.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rs.request().postData() || '{}'); } catch (e) {}
      if (POLL.includes(body.op)) return;
      try { answers.push(await rs.json()); } catch (e) { answers.push({}); }
    });
    // Note bars drawn from a fresh analyzePitch of this state
    const notesShown = () => page.waitForFunction(() => ae.pitch && ae.pitch.key === aePitchKey(aeFind().tr, aeFind().cl)
                                                       && document.querySelectorAll('#aeView .aenote').length > 0, null, { timeout: 60000 });
    // Under load correctPitch (a Rubber Band render) can take long: wait for its
    // answer, then for the page state of at least that version — otherwise
    // notesShown() matches the bars of the old version and the next gesture
    // works on them.
    const step = async (name, fn) => {
      const k = sent.length;
      await fn();
      for (const t0 = Date.now(); Date.now() - t0 < 180000 && (sent.length === k || answers.length < sent.length); ) await page.waitForTimeout(100);
      const v = Math.max(-1, ...answers.slice(k).map(a => (typeof a.version === 'number' ? a.version : -1)));
      await page.waitForFunction(v => lastState && lastState.version >= v, v, { timeout: 60000 })
        .catch(() => out.errors.push(name + ': state of version ' + v + ' not shown'));
      await page.waitForTimeout(300);
      await notesShown().catch(() => out.errors.push(name + ': note bars not redrawn'));
      out.steps[name] = sent.slice(k).map(s => s.op);
      out.params[name] = sent.slice(k).map(s => { const p = Object.assign({}, s); delete p.op; return p; })[0] || null;
      const bad = answers.slice(k).find(a => a.ok === false);
      if (bad) out.errors.push(name + ': ' + bad.error);
    };
    const note = i => page.locator('#aeView .aenote[data-note="' + i + '"]').first();

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);
    const b0 = await page.locator('#linearTracks .clip[data-name="' + clip + '"]').first().boundingBox();
    await page.mouse.dblclick(b0.x + b0.width * 0.4, b0.y + b0.height / 2);
    await page.waitForFunction(() => shown('audioed') && !!document.querySelector('#aeView .aeclip svg.wave'), null, { timeout: 15000 });

    await page.click('#aePitch');
    await notesShown();
    Object.assign(out, await page.evaluate(() => ({
      notes: ae.pitch.data.notes.length,
      labels: [...document.querySelectorAll('#aeView .aenote')].map(b => b.textContent),
      bar: !document.querySelector('#aePitchBar').classList.contains('off'),
      curve: document.querySelectorAll('#aeView .aepitch svg path').length,
    })));

    await step('snap', async () => { await note(0).click(); await page.click('#aePitchSnap'); });
    await step('flatten', async () => { await note(2).click(); await page.click('#aePitchFlatten'); });
    await step('drag', async () => {
      const b = await note(1).boundingBox(), c = await page.locator('#aeView .aeclip').boundingBox();
      const per = c.height / await page.evaluate(() => {
        const n = ae.pitch.data.notes, all = n.flatMap(x => [x.center, x.target]);
        let lo = Math.floor(Math.min(...all)) - 2, hi = Math.ceil(Math.max(...all)) + 2;
        if (hi - lo < 12) { const m = (hi + lo) / 2; lo = Math.floor(m - 6); hi = lo + 12; }
        return hi - lo;
      });
      const x = b.x + b.width / 2, y = b.y + b.height / 2;
      await page.mouse.move(x, y);
      await page.mouse.down();
      await page.mouse.move(x, y - per, { steps: 4 });
      await page.mouse.move(x, y - per * 2, { steps: 4 });
      await page.mouse.up();
    });
    out.edited = await page.evaluate(() => document.querySelectorAll('#aeView .aenote.edited').length);
    out.info = await page.evaluate(() => document.querySelector('#aePitchInfo').textContent);
    if (shot) await page.screenshot({ path: shot });
    // Reset without a selection: all notes
    await page.evaluate(() => { ae.pitchSel = -1; drawAudioEditor(); });
    await step('reset', () => page.click('#aePitchReset'));
    Object.assign(out, await page.evaluate(() => {
      const r = document.querySelector('#aeView .aeclip').getBoundingClientRect();
      return { inside: r.left >= -1 && r.right <= window.innerWidth + 1,
               scroll: document.documentElement.scrollWidth <= window.innerWidth + 1,
               editedEnd: document.querySelectorAll('#aeView .aenote.edited').length };
    }));
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
