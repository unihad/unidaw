// Slice in the sampler card (sample_slice_flow in run_tests.py). Opens the UI
// of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// with the test project sampler-slice open: clicks Slicer in the chain of
// Slices, slices the clip Drum loop by onsets and by beats and Melody by
// pitch, previews one slice, takes the last step back with Undo.
//   node tests/sample_slice_check.js --port <port> [--phone] [--shots <dir>]
// Output: one JSON line {onsets, beats, pitch, rows, undone, preview, box, shots, errors}
//   … --guide: only the first step of the running guide — the lit Slice
// button stays in view when the card above it grows late, the user's own
// scrolling stays. Output: {late, grown, scrolled, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots', '');
const phone = args.includes('--phone');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], shots: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try { sent.push(JSON.parse(rq.postData() || '{}')); } catch (e) {}
    });
    // What the preview plays: offset and length handed to the audio graph
    await page.addInitScript(() => {
      window.__played = [];
      const start = AudioBufferSourceNode.prototype.start;
      AudioBufferSourceNode.prototype.start = function (...a) { window.__played.push(a); return start.apply(this, a); };
    });
    // in one go: a redraw of the card may replace the button in between
    const show = () => page.evaluate(() => document.querySelector('#sliceGo').scrollIntoView({ block: 'center' }));
    const rows = () => page.evaluate(() => [...document.querySelectorAll('.samplerow[data-name]')].map(r => r.dataset.name));
    const slice = async (count, first) => {
      const k = sent.length;
      await page.locator('#sliceGo').click();
      await page.waitForFunction(([n, f]) => {
        const r = [...document.querySelectorAll('.samplerow[data-name]')];
        return r.length === n && r[0].dataset.name === f && !document.querySelector('#sliceGo').disabled;
      }, [count, first], { timeout: 20000 });
      return sent.slice(k).filter(s => s.op === 'sliceSample');
    };
    const shot = async (what) => {
      if (!shots) return;
      const f = `${shots}/agent-daw-sampler-slice-${what}-${phone ? 'phone' : 'desktop'}.png`;
      await show();
      await page.screenshot({ path: f });
      out.shots.push(f);
    };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);
    if (args.includes('--guide')) {
      // the preset list of the card comes 3 s after the card and wraps its row
      await page.route('**/command', async route => {
        if (/"op":"findPresets"/.test(route.request().postData() || '')) await new Promise(f => setTimeout(f, 3000));
        await route.continue().catch(() => {});
      });
      const inView = () => page.evaluate(() => guideHiEl === document.querySelector('#sliceGo') && guideInView(guideHiEl));
      const later = (ms) => page.waitForTimeout(ms);
      await page.click('.guideHi');
      await page.waitForFunction(() => guideHiEl && guideHiEl.id === 'sliceGo', null, { timeout: 10000 });
      await page.waitForFunction(() => document.querySelector('.presetbar .plist option'), null, { timeout: 15000 });
      out.late = await inView();
      await later(2200);
      // anything else that grows above it: back in view with the next poll
      await page.evaluate(() => document.querySelector('.slicerow').before(
        Object.assign(document.createElement('div'), { style: 'height:300px' })));
      out.grown = await page.waitForFunction(() => guideInView(document.querySelector('#sliceGo')), null, { timeout: 10000 }).then(() => true, () => false);
      await page.evaluate(() => { document.querySelector('#sliceGo').closest('.cardbody').scrollTop = 0; });
      await later(2500);
      out.scrolled = !(await inView());
      console.log(JSON.stringify(out));
      return;
    }
    const slot = '.chain[data-name="Slices"] .slot[data-name="Slicer"] .sname';
    if (!(await page.locator(slot).first().isVisible().catch(() => false)))
      await page.locator('.docktab[data-tab="routing"]').first().click();
    await page.locator(slot).first().click();
    await page.waitForSelector('#sliceGo', { timeout: 10000 });
    if (phone) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(800);
    }
    await show();

    await page.selectOption('#sliceSource', { label: 'clip Drum loop (Loops)' });
    out.onsets = await slice(9, 'Drum loop 1');
    await shot('onsets');
    out.box = await page.evaluate(() => {
      const b = document.querySelector('#sliceGo').getBoundingClientRect();
      return { x: b.x, y: b.y, right: b.right, height: b.height };
    });

    await page.locator('.samplerow[data-name="Drum loop 3"] button[title="Preview"]').click();
    await page.waitForFunction(() => window.__played.length > 0, null, { timeout: 10000 });
    out.preview = await page.evaluate(() => window.__played);

    await page.selectOption('#sliceBy', 'beats');
    await page.waitForSelector('#sliceBeats');
    out.beats = await slice(8, 'Drum loop 1');

    await page.selectOption('#sliceBy', 'pitch');
    await page.selectOption('#sliceSource', { label: 'clip Melody (Loops)' });
    out.pitch = await slice(8, 'Melody 1 A3');
    out.rows = await rows();
    await shot('pitch');

    await page.locator('#status button', { hasText: 'Undo' }).click();
    await page.waitForFunction(() => (document.querySelector('.samplerow[data-name]') || { dataset: {} }).dataset.name === 'Drum loop 1', null, { timeout: 10000 });
    out.undone = await rows();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
