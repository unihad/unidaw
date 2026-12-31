// Flow UI with late replies (late_replies_flow in run_tests.py): what a loaded
// machine does by chance, on purpose — headless Chromium (playwright,
// NODE_PATH) holds the replies of single ops back. Test project
// mackie-control open, its guide on step 2 (Mackie in, far down in Settings).
//   settings (1366 x 768 and phone size): the sections of the dialog answer
//     late — it opens in one piece, the lit field stays where it is and in view
//   view: the built-in view arrives after the user opened Song goal — the
//     panel stays, a point typed there still goes out with Enter
//   fresh: nothing touched — the built-in view is taken over when it arrives
//   playhead: position answers up to 230 ms late while playing (the script
//     answers play/position itself, so it needs no audio device) — the playhead
//     runs evenly; a loop jump and a seek from outside show with the next
//     answer, the own seek at once, also when an answer from before it is late
//   node tests/late_replies_check.js --port <port>
// Output: one JSON line {desktop, phone, view, fresh, playhead, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const port = args[args.indexOf('--port') + 1];
// longer than the 2 s in which a guide step scrolls its target into view again
const LATE = 2600;
const ROWS = { oscRows: 'oscSettings', midiSyncRows: 'midiSync', midiChaseRows: 'midiChase', linkRows: 'abletonLink', push2Rows: 'push2', mackieRows: 'mackie', todoRows: 'uiTodoSettings' };

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const open = async (tag, viewport, hold) => {
    const ctx = await browser.newContext(viewport);
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(tag + ': ' + String(e)));
    await page.route('**/command', async r => {
      const op = (JSON.parse(r.request().postData() || '{}')).op;
      const wait = hold(op);
      if (!wait) return r.continue();
      const reply = await r.fetch();
      await wait;
      return r.fulfill({ response: reply }).catch(() => {});   // (page closed meanwhile)
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.clip', { state: 'attached', timeout: 30000 });
    return page;
  };
  const late = () => new Promise(res => setTimeout(res, LATE));

  const settings = async (tag, viewport) => {
    // Mackie answers first, everything above it late
    const page = await open(tag, viewport, op => op !== 'mackie' && Object.values(ROWS).includes(op) ? late() : null);
    const res = {};
    await page.waitForFunction(() => guide && guide.step === 1, null, { timeout: 15000 });
    await page.evaluate(() => { doAudioSettings(); });
    await page.waitForSelector('#swatchPop', { state: 'attached', timeout: 15000 });
    res.empty = await page.evaluate(ids => ids.filter(id => !document.getElementById(id).childElementCount), Object.keys(ROWS));
    const at = () => page.evaluate(() => { const h = document.querySelector('.guideHi'); return { lit: h && h.name, top: h && Math.round(h.getBoundingClientRect().top), inView: !!h && guideInView(h) }; });
    await page.waitForFunction(() => { const h = document.querySelector('.guideHi'); return h && h.name === 'mackieInput' && guideInView(h); }, null, { timeout: 5000 });
    res.first = await at();
    await page.waitForTimeout(LATE + 600);
    res.last = await at();
    // the picture of the Push 2 display comes in after the dialog is open
    res.picture = await page.waitForFunction(() => $('#push2Display').naturalWidth === 960, null, { timeout: 10000 }).then(() => true, () => false);
    out[tag] = res;
  };

  const view = async (touch) => {
    let letGo;
    const gate = new Promise(res => { letGo = res; });
    const page = await open(touch ? 'view' : 'fresh', { viewport: { width: 1366, height: 768 } }, op => op === 'getView' ? gate : null);
    const res = {};
    if (touch) {
      await page.click('#layoutBtn');
      await page.click('[data-add="goal"]');
      await page.waitForSelector('#goalNew', { state: 'visible', timeout: 10000 });
      await page.fill('#goalNew', 'Late view');
    }
    letGo();
    await page.waitForFunction(() => viewSaved, null, { timeout: 15000 });
    await page.waitForTimeout(200);
    if (touch) {
      res.goalShown = await page.isVisible('#goalNew');
      if (res.goalShown) {
        await page.press('#goalNew', 'Enter');
        res.added = await page.waitForFunction(() => goal.points.some(p => p.text === 'Late view'), null, { timeout: 10000 }).then(() => true, () => false);
      }
    } else res.asSaved = await page.evaluate(() => JSON.stringify(viewMainOf(viewJson())) === JSON.stringify(viewSavedMain()));
    out[touch ? 'view' : 'fresh'] = res;
  };

  const playhead = async () => {
    const page = await open('playhead', { viewport: { width: 1366, height: 768 } }, () => null);
    // Transport of the script: position = from + time since at
    let from = 0, at = 0, playing = false, polls = 0, wait = null;
    const LATE_MS = [0, 220, 40, 0, 160, 230, 0, 90];
    const pos = () => playing ? from + (Date.now() - at) / 1000 : from;
    const seek = t => { from = t; at = Date.now(); };
    await page.route('**/command', async r => {
      const cmd = JSON.parse(r.request().postData() || '{}');
      if (cmd.op === 'play') {
        if (cmd.from !== undefined) seek(cmd.from); else seek(pos());
        playing = cmd.on;
        return r.fulfill({ json: { ok: true, playing } });
      }
      if (cmd.op !== 'position') return r.fallback();
      // the engine refreshes the position it answers with every 20 ms
      const json = { ok: true, position: Math.max(from, pos() - (polls % 3) * 0.01), playing };
      const ms = wait === null ? LATE_MS[polls % LATE_MS.length] : wait;
      polls++;
      await new Promise(res => setTimeout(res, ms));
      return r.fulfill({ json }).catch(() => {});
    });
    // What the page draws, per frame, against the wall clock
    const watch = () => page.evaluate(() => {
      window.__ph = [];
      const each = () => { window.__ph.push([Date.now(), playPos + (Date.now() - playAt) / 1000]); window.__raf = requestAnimationFrame(each); };
      cancelAnimationFrame(window.__raf);
      each();
    });
    const seen = () => page.evaluate(() => window.__ph);
    const res = {};
    await page.evaluate(() => { cursorPos = 1; drawCursor(); return doPlay(); });
    await page.waitForTimeout(600);
    await watch();
    await page.waitForTimeout(4000);
    const even = await seen();
    res.frames = even.length;
    res.backMs = Math.round(even.reduce((m, s, i) => i ? Math.max(m, even[i - 1][1] - s[1]) : 0, 0) * 1000);
    const offs = even.map(s => s[1] - (from + (s[0] - at) / 1000));
    res.offMs = Math.round(offs.reduce((m, o) => Math.max(m, Math.abs(o)), 0) * 1000);
    // Jumps from outside (loop back, agent forward): right with the first answer after them
    for (const [name, to] of [['loop', 0.5], ['forward', 9]]) {
      const n = polls;
      seek(to);
      while (polls < n + 3) await page.waitForTimeout(20);   // the answer in flight and the first one after the jump
      const off = await page.evaluate(() => [Date.now(), playPos + (Date.now() - playAt) / 1000]);
      res[name] = Math.abs(off[1] - (from + (off[0] - at) / 1000)) < 0.3;
      await page.waitForTimeout(1000);
    }
    // Own seek back while an answer from before it is under way
    wait = 400;
    const n = polls;
    while (polls < n + 2) await page.waitForTimeout(5);
    await page.evaluate(() => { cursorPos = 2; drawCursor(); return seekPlay(); });
    await watch();
    await page.waitForTimeout(1000);
    const own = (await seen()).map(s => Math.abs(s[1] - (from + (s[0] - at) / 1000)));
    res.seekOffMs = Math.round(Math.max(...own) * 1000);
    await page.evaluate(() => doPlay());
    res.stopped = await page.evaluate(() => !playOn);
    out.playhead = res;
  };

  const run = (tag, p) => p.catch(e => out.errors.push(tag + ': ' + String(e).split('\n')[0]));
  try {
    await Promise.all([
      run('desktop', settings('desktop', { viewport: { width: 1366, height: 768 } })),
      run('phone', settings('phone', { viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true })),
      run('view', view(true)), run('fresh', view(false))]);
    await run('playhead', playhead());
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
