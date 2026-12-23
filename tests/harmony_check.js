// Harmony view in the Flow UI (harmony_view_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "harmony-view" open, adds the component
// Harmony, presses Analyze, reads the drawn canvas and clicks at 24 s of the
// song.
//   node tests/harmony_check.js --port <port> [--width 1366 --height 768] [--shot <png>]
//   --analyze-only: only Analyze (no pixels, no click)
// Output: one JSON line {ops, params, shown, info, draws, lit, colours, cursor, refBtn, errors}
// (params: the parameters of the first analyzeHarmony without columns)
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const width = +arg('width', 1366), height = +arg('height', 768);
const shot = arg('shot');
const analyzeOnly = args.includes('--analyze-only');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('console', m => { if (m.type() === 'error' && !/favicon/.test(m.text())) out.errors.push('console: ' + m.text()); });
    const sent = [], params = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try {
        const { op, ...p } = JSON.parse(rq.postData() || '{}');
        sent.push(op);
        if (op === 'analyzeHarmony') { delete p.columns; params.push(p); }
      } catch (e) {}
    });

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);
    out.refBtn = await page.evaluate(() => !!document.querySelector('#refStrip #refHarmBtn'));

    // View menu → + Harmony, then Analyze
    await page.click('#layoutBtn');
    await page.click('[data-add="harmony"]');
    await page.waitForSelector('#harmRun', { state: 'visible', timeout: 5000 });
    const k = sent.length;
    await page.click('#harmRun');
    await page.waitForFunction(() => harm.draws > 0, null, { timeout: 60000 });
    await page.waitForTimeout(300);
    out.ops = sent.slice(k).filter(op => op === 'analyzeHarmony');
    out.params = params[0];
    out.shown = await page.evaluate(() => shown('harmony'));
    out.info = await page.evaluate(() => document.querySelector('#harmInfo').textContent);
    out.draws = await page.evaluate(() => harm.draws);
    out.sections = await page.evaluate(() => harm.data.sections.map(s => s.start));
    if (analyzeOnly) throw 'analyze-only';

    // Pixels of the canvas: share that differs from the background, colours
    Object.assign(out, await page.evaluate(() => {
      const c = document.querySelector('#harmCanvas'), g = c.getContext('2d');
      const px = g.getImageData(0, 0, c.width, c.height).data;
      let lit = 0;
      const colours = new Set();
      for (let i = 0; i < px.length; i += 4) {
        if (px[i + 3] > 0) lit++;
        colours.add((px[i] >> 4) << 8 | (px[i + 1] >> 4) << 4 | px[i + 2] >> 4);
      }
      return { lit: lit / (c.width * c.height), colours: colours.size };
    }));
    if (shot) await page.screenshot({ path: shot });

    // Click at 24 s of the song: the play cursor goes there
    const pt = await page.evaluate(() => {
      const r = document.querySelector('#harmCanvas').getBoundingClientRect(), l = harm.layout;
      return { x: r.left + l.L + (24 - l.t0) / l.len * (l.w - l.L), y: r.top + r.height / 2 };
    });
    await page.mouse.click(pt.x, pt.y);
    await page.waitForTimeout(200);
    out.cursor = await page.evaluate(() => cursorPos);
  } catch (e) {
    if (e !== 'analyze-only') out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
