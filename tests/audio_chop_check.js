// Chop in the audio editor of the Flow UI (audio_chop_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "audio-chop" open, double-clicks the clip
// in the timeline, drags across a range of the waveform in the editor, puts
// the playhead with a click in the ruler and presses Chop — first with the
// playhead inside the clip (refused: overlap), then at the empty section.
// Records the ops the page sends for each gesture.
//   node tests/audio_chop_check.js --port <port> --track <name> --clip <name>
//        --from <s> --to <s> --at <s> [--width 1366 --height 768] [--shot <png>] [--end-shot <png>]
// Output: one JSON line {opened, sel, chopEnabled, click: {ops, sel}, steps: {name: [ops]}, params: {name: {...}}, answers, status, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = arg('track'), clip = arg('clip');
const from = +arg('from'), to = +arg('to'), at = +arg('at');
const width = +arg('width', 1366), height = +arg('height', 768);
const shot = arg('shot'), endShot = arg('end-shot');
const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
              'clipPeaks', 'listGuides', 'guideStatus', 'listUiComments', 'agentStatus', 'listViews', 'getView'];

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], steps: {}, params: {}, answers: {} };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('console', m => { if (m.type() === 'error' && !/favicon/.test(m.text())) out.errors.push('console: ' + m.text()); });
    const sent = [];
    const answers = [];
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
    const box = sel => page.locator(sel).first().boundingBox();
    const status = () => page.evaluate(() => (document.querySelector('#status .msg') || {}).textContent || '');

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);

    // Double-click in the timeline: the editor opens, Chop is off
    const tl = '#linearTracks .clip[data-name="' + clip + '"]';
    let k = sent.length;
    const b0 = await box(tl);
    await page.mouse.dblclick(b0.x + b0.width * 0.4, b0.y + b0.height / 2);
    await page.waitForFunction(() => shown('audioed') && ae.draws > 0 && !!document.querySelector('#aeView .aeclip svg.wave'), null, { timeout: 15000 });
    await page.waitForTimeout(400);
    out.opened = sent.slice(k).map(s => s.op);
    out.chopOffAtStart = await page.evaluate(() => document.querySelector('#aeChop').disabled);

    // Drag across [from, to] (clip seconds, the clip starts at 0 s): the range
    const mark = async () => {
      const c = await box('#aeView .aeclip'), pps = await page.evaluate(() => ae.pps);
      const y = c.y + c.height * 0.75;
      await page.mouse.move(c.x + pps * from, y);
      await page.mouse.down();
      await page.mouse.move(c.x + pps * (from + to) / 2, y, { steps: 5 });
      await page.mouse.move(c.x + pps * to, y, { steps: 5 });
      await page.mouse.up();
      await page.waitForTimeout(300);
    };
    k = sent.length;
    await mark();
    out.markOps = sent.slice(k).map(s => s.op);
    Object.assign(out, await page.evaluate(() => {
      const s = document.querySelector('#aeSel'), c = document.querySelector('#aeView .aeclip');
      const r = s && s.getBoundingClientRect(), rc = c.getBoundingClientRect();
      // every button of the head inside the window (on the phone they wrap)
      const head = [...document.querySelectorAll('#audioEdStrip .refhead > button:not(.off)')].filter(x => {
        const q = x.getBoundingClientRect();
        return q.width === 0 || q.left < 0 || q.right > window.innerWidth + 1;
      }).map(x => x.id);
      return { headOutside: head, sel: ae.sel && { a: ae.sel.a, b: ae.sel.b }, chopEnabled: !document.querySelector('#aeChop').disabled,
               selShown: !!r && r.width > 10 && getComputedStyle(s).display !== 'none',
               selLeft: r ? Math.round((r.left - rc.left) / ae.pps * 100) / 100 : null,
               selRight: r ? Math.round((r.right - rc.left) / ae.pps * 100) / 100 : null };
    }));
    out.markStatus = await status();
    if (shot) await page.screenshot({ path: shot });

    // A click without a move clears the range and sends nothing
    k = sent.length;
    const c1 = await box('#aeView .aeclip'), pps1 = await page.evaluate(() => ae.pps);
    await page.mouse.click(c1.x + pps1 * (from + to) / 2, c1.y + c1.height * 0.75);
    await page.waitForTimeout(400);
    out.click = { ops: sent.slice(k).map(s => s.op), sel: await page.evaluate(() => ae.sel),
                  chopOff: await page.evaluate(() => document.querySelector('#aeChop').disabled) };

    // The playhead: a click in the ruler at time t (in code if t is off screen)
    const playhead = async (t) => {
      const x = await page.evaluate((t) => laneOffsetPx() + t * pps, t);
      const r = await box('#linearRuler');
      if (r && x > r.x + 2 && x < r.x + r.width - 2) await page.mouse.click(x, r.y + r.height / 2);
      await page.waitForTimeout(300);
      // (on the phone the spot may lie off screen or under another control)
      if (await page.evaluate((t) => cursorPos === null || Math.abs(cursorPos - t) > 0.01, t)) {
        out.rulerInCode = (out.rulerInCode || 0) + 1;
        await page.evaluate((t) => { cursorPos = t; drawCursor(); }, t);
      }
      return page.evaluate(() => cursorPos);
    };

    // One gesture: run it, wait until its ops are answered and the editor drew again
    const step = async (name, fn) => {
      const n = sent.length, d = await page.evaluate(() => ae.draws);
      await fn();
      for (const t0 = Date.now(); Date.now() - t0 < 15000 && (sent.length === n || answers.length < sent.length); ) await page.waitForTimeout(100);
      await page.waitForFunction((d0) => ae.draws > d0, d, { timeout: 15000 }).catch(() => {});
      await page.waitForTimeout(400);
      out.steps[name] = sent.slice(n).map(s => s.op);
      out.params[name] = sent.slice(n).map(s => { const p = Object.assign({}, s); delete p.op; return p; }).find(p => 'sourceStart' in p) || null;
      out.answers[name] = answers.slice(n).find(a => 'sourceStart' in a || a.ok === false) || null;
    };

    // Playhead at the empty section: the chop lands there
    await mark();
    out.cursor = await playhead(at);
    await step('chop', () => page.click('#aeChop'));
    out.status = await status();
    out.selAfter = await page.evaluate(() => ae.sel);
    out.chopOffAfter = await page.evaluate(() => document.querySelector('#aeChop').disabled);
    await page.waitForTimeout(600);
    out.timelineChop = await page.evaluate(() => [...document.querySelectorAll('#linearTracks .clip')].map(c => c.dataset.name)
      .filter(n => /chop/.test(n || '')));
    if (endShot) await page.screenshot({ path: endShot });

    // Again one second later: it overlaps the chop — refused, the status
    // line says what to do, the range stays
    await mark();
    out.cursorOverlap = await playhead(at + 1);
    await step('overlap', () => page.click('#aeChop'));
    out.overlapStatus = await status();
    if (endShot) await page.screenshot({ path: endShot.replace(/\.png$/, '-refused.png') });
    out.selAfterOverlap = await page.evaluate(() => ae.sel && { a: ae.sel.a, b: ae.sel.b });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
