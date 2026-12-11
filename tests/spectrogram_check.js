// Spectrogram in the timeline (spectrogram_flow in run_tests.py). Opens the
// UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "spectrogram" open, switches the track to
// the spectrogram, tries to drag the clip (it stays), zooms in and scrolls,
// and switches back.
//   node tests/spectrogram_check.js --port <port> --track <name> [--shot <png>] [--width <px> --height <px>]
// Output: one JSON line {ops, before, drag, zoomed, scroll, waveBack, errors}
//   before/zoomed: {clipW, canvasW, columns, dx} — dx = canvas left minus clip left
//   drag: {clipMoved, status} — clip offset after a drag of its body and the status line
//   scroll: {moved, clipMoved, canvasMoved}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = arg('track');
const shot = arg('shot');
const width = +arg('width', 1400), height = +arg('height', 900);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], ops: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (['clipSpectrogram', 'moveClip', 'trimClip', 'duplicateClip'].includes(body.op)) out.ops.push({ op: body.op, columns: body.columns });
    });

    const row = '.ltrow[data-name="' + track + '"]';
    const btn = '.specbtn[data-spectro="' + track + '"]';
    const measure = () => page.evaluate(r => {
      const clip = document.querySelector(r + ' .clip');
      const cv = clip && clip.querySelector('canvas.spectro');
      if (!cv) return null;
      const a = clip.getBoundingClientRect(), b = cv.getBoundingClientRect();
      return { clipW: Math.round(a.width), canvasW: Math.round(b.width), columns: cv.width, bins: cv.height,
               dx: Math.round(b.left - a.left), left: b.left, clipLeft: a.left,
               wave: !!clip.querySelector('svg.wave') };
    }, row);

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector(btn, { timeout: 30000 });
    await page.waitForTimeout(800);
    // From a clean view state: waveform first
    out.waveFirst = await page.evaluate(r => !!document.querySelector(r + ' .clip svg.wave'), row);

    await page.click(btn);
    await page.waitForSelector(row + ' .clip canvas.spectro', { timeout: 15000 });
    await page.waitForTimeout(300);
    out.before = await measure();
    out.btnOn = await page.evaluate(b => document.querySelector(b).classList.contains('on'), btn);
    if (shot) await page.screenshot({ path: shot });

    // Drag the clip body and its right edge: in the spectrogram view the clip stays
    const box = await page.locator(row + ' .clip').first().boundingBox();
    for (const [x, dx] of [[box.x + box.width * 0.4, 150], [box.x + box.width - 3, -120]]) {
      await page.mouse.move(x, box.y + box.height * 0.6);
      await page.mouse.down();
      await page.mouse.move(x + dx / 2, box.y + box.height * 0.6, { steps: 4 });
      await page.mouse.move(x + dx, box.y + box.height * 0.6, { steps: 4 });
      await page.mouse.up();
    }
    await page.waitForTimeout(500);
    const after = await measure();
    out.drag = { clipMoved: Math.round(after.clipLeft - out.before.clipLeft), clipW: after.clipW,
                 status: await page.evaluate(() => document.querySelector('#status').textContent) };
    if (shot) await page.screenshot({ path: shot.replace(/\.png$/, '-drag.png') });

    // Zoom in twice: the clip gets wider, the canvas with it, then sharper
    const c0 = out.before.columns;
    await page.click('#zoomInBtn');
    await page.click('#zoomInBtn');
    await page.waitForFunction(([r, c]) => {
      const cv = document.querySelector(r + ' .clip canvas.spectro');
      return cv && cv.width > c;
    }, [row, c0], { timeout: 15000 });
    await page.waitForTimeout(300);
    out.zoomed = await measure();
    if (shot) await page.screenshot({ path: shot.replace(/\.png$/, '-zoomed.png') });

    // Scroll the timeline: canvas and clip move by the same amount
    const s0 = await measure();
    const moved = await page.evaluate(() => {
      const sc = document.querySelector('#linearScroll');
      const before = sc.scrollLeft;
      sc.scrollLeft = before + 200;
      return sc.scrollLeft - before;
    });
    await page.waitForTimeout(300);
    const s1 = await measure();
    out.scroll = { moved, clipMoved: Math.round(s0.clipLeft - s1.clipLeft), canvasMoved: Math.round(s0.left - s1.left) };

    // Back to the waveform
    await page.click(btn);
    await page.waitForSelector(row + ' .clip svg.wave', { timeout: 15000 });
    out.waveBack = await page.evaluate(r => !document.querySelector(r + ' .clip canvas.spectro'), row);
    // Reset zoom for the next test
    await page.click('#zoomOutBtn');
    await page.click('#zoomOutBtn');
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
