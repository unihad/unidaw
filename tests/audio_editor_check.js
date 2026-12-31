// Audio editor in the Flow UI (audio_editor_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "audio-editor" open, double-clicks the clip
// in the timeline and edits it in the editor by drag: fade in, gain, right
// edge, Reverse twice, a warp marker by double-click, Normalize. Records the
// ops the page sends for each gesture.
//   node tests/audio_editor_check.js --port <port> --track <name> --clip <name>
//        [--width 1366 --height 768] [--shot <png>] [--end-shot <png>] [--phone-shot <png>]
// Output: one JSON line {opened, shown, draws, buckets, info, editing, steps: {name: [ops]}, params: {name: {...}}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = arg('track'), clip = arg('clip');
const width = +arg('width', 1366), height = +arg('height', 768);
const shot = arg('shot'), endShot = arg('end-shot'), phoneShot = arg('phone-shot');
const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
              'clipPeaks', 'listGuides', 'guideStatus', 'listUiComments', 'agentStatus', 'listViews', 'getView'];

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], steps: {}, params: {} };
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
    // One gesture: run it, wait until its ops are answered and the editor drew again
    const step = async (name, fn) => {
      const k = sent.length, d = await page.evaluate(() => ae.draws);
      await fn();
      for (const t0 = Date.now(); Date.now() - t0 < 15000 && (sent.length === k || answers.length < sent.length); ) await page.waitForTimeout(100);
      await page.waitForFunction((d0) => ae.draws > d0 && !!document.querySelector('#aeView .aeclip svg.wave'), d, { timeout: 15000 }).catch(() => {});
      await page.waitForTimeout(300);
      out.steps[name] = sent.slice(k).map(s => s.op);
      out.params[name] = sent.slice(k).map(s => { const p = Object.assign({}, s); delete p.op; return p; })[0] || null;
      const bad = answers.slice(k).find(a => a.ok === false);
      if (bad) out.errors.push(name + ': ' + bad.error);
    };
    const box = sel => page.locator(sel).first().boundingBox();

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);

    // Double-click in the timeline: the editor opens, no warp marker
    const tl = '#linearTracks .clip[data-name="' + clip + '"]';
    let k = sent.length;
    const b0 = await box(tl);
    await page.mouse.dblclick(b0.x + b0.width * 0.4, b0.y + b0.height / 2);
    await page.waitForFunction(() => shown('audioed') && ae.draws > 0 && !!document.querySelector('#aeView .aeclip svg.wave'), null, { timeout: 15000 });
    await page.waitForTimeout(400);
    out.opened = sent.slice(k).map(s => s.op);
    Object.assign(out, await page.evaluate((c) => {
      const el = document.querySelector('#aeView .aeclip');
      const area = document.querySelector('#audioEdStrip').closest('.larea');
      return {
        shown: shown('audioed'), draws: ae.draws, buckets: +(el && el.dataset.buckets),
        info: document.querySelector('#aeInfo').textContent,
        clipWidth: el ? Math.round(el.getBoundingClientRect().width) : 0,
        viewWidth: Math.round(document.querySelector('#aeView').getBoundingClientRect().width),
        areaTabs: area && area._node ? area._node.tabs : null,
        editing: !!document.querySelector('#linearTracks .clip.editing[data-name="' + c + '"]'),
        empty: !document.querySelector('#aeEmpty').classList.contains('off'),
        ruler: document.querySelectorAll('#aeRuler span').length,
      };
    }, clip));
    if (shot) await page.screenshot({ path: shot });

    // Fade in: square at the top left, 0.5 s to the right
    await step('fadeIn', async () => {
      const g = await box('#aeFadeIn'), pps = await page.evaluate(() => ae.pps);
      await page.mouse.move(g.x + g.width / 2, g.y + g.height / 2);
      await page.mouse.down();
      await page.mouse.move(g.x + g.width / 2 + pps * 0.25, g.y + g.height / 2, { steps: 4 });
      await page.mouse.move(g.x + g.width / 2 + pps * 0.5, g.y + g.height / 2, { steps: 4 });
      await page.mouse.up();
    });

    // Gain: the line 12 dB down (72 dB over the clip height)
    await step('gain', async () => {
      const g = await box('#aeGain'), c = await box('#aeView .aeclip');
      const y = g.y + g.height / 2;
      await page.mouse.move(g.x + g.width / 2, y);
      await page.mouse.down();
      await page.mouse.move(g.x + g.width / 2, y + c.height * 6 / 72, { steps: 4 });
      await page.mouse.move(g.x + g.width / 2, y + c.height * 12 / 72, { steps: 4 });
      await page.mouse.up();
    });

    // Right edge one bar (2 s at 120 BPM) to the left
    await step('trim', async () => {
      const c = await box('#aeView .aeclip'), pps = await page.evaluate(() => ae.pps);
      const x = c.x + c.width - 3, y = c.y + c.height * 0.8;
      await page.mouse.move(x, y);
      await page.mouse.down();
      await page.mouse.move(x - pps, y, { steps: 4 });
      await page.mouse.move(x - pps * 2, y, { steps: 4 });
      await page.mouse.up();
    });

    // Reverse and back
    await step('reverse', () => page.click('#aeReverse'));
    out.reversedInfo = await page.evaluate(() => document.querySelector('#aeInfo').textContent);
    await step('forward', () => page.click('#aeReverse'));

    // Double-click at 1.6 s into the clip: a warp marker
    await step('warp', async () => {
      const c = await box('#aeView .aeclip'), pps = await page.evaluate(() => ae.pps);
      await page.mouse.dblclick(c.x + pps * 1.6, c.y + c.height * 0.75);
    });
    out.warpTicks = await page.evaluate(() => document.querySelectorAll('#aeView .aeclip .cwarp').length);

    await step('normalize', () => page.click('#aeNormalize'));
    out.infoEnd = await page.evaluate(() => document.querySelector('#aeInfo').textContent);
    out.status = await page.evaluate(() => (document.querySelector('#status .msg') || {}).textContent || '');
    if (endShot) await page.screenshot({ path: endShot });

    // Phone size: the editor still draws the clip inside the window
    if (phoneShot) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(800);
      out.phone = await page.evaluate(() => {
        const el = document.querySelector('#aeView .aeclip'), r = el && el.getBoundingClientRect();
        return { shown: shown('audioed'), inside: !!r && r.width > 100 && r.left >= 0 && r.right <= window.innerWidth + 1,
                 scroll: document.documentElement.scrollWidth <= window.innerWidth + 1 };
      });
      await page.screenshot({ path: phoneShot });
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
