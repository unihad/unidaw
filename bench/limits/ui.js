// One reading of the Flow UI in headless Chromium: node ui.js <url> <json>
// json: {tabs: [components to open], notes: {track, clip}}. Prints JSON: frames per
// second, longest gap between frames, long tasks (> 50 ms) and the time from
// an input to the next painted frame. Headless Chromium draws without a
// graphics card: frame rates are a lower bound, long tasks are not affected.
const { chromium } = require('playwright');
(async () => {
  const [url, spec] = [process.argv[2], JSON.parse(process.argv[3] || '{}')];
  const b = await chromium.launch();
  const p = await b.newPage({ viewport: { width: 1920, height: 1080 } });
  p.setDefaultTimeout(60000);
  const out = {}, errors = [], failed = {};
  p.on('requestfailed', r => { const k = r.failure().errorText; failed[k] = (failed[k] || 0) + 1; });
  p.on('pageerror', e => errors.push(String(e).slice(0, 160)));
  await p.addInitScript(() => {
    window.__long = [];
    new PerformanceObserver(l => l.getEntries().forEach(e => window.__long.push([e.startTime, e.duration]))).observe({ entryTypes: ['longtask'] });
    window.__watch = ms => new Promise(done => {
      const t0 = performance.now(); let last = t0, n = 0, gap = 0;
      const f = t => { n++; gap = Math.max(gap, t - last); last = t; if (t - t0 < ms) requestAnimationFrame(f); else {
        const long = window.__long.filter(x => x[0] + x[1] > t0);
        done({ fps: Math.round(n * 1000 / (t - t0)), gapMs: Math.round(gap), longMs: Math.round(long.reduce((a, x) => a + x[1], 0)), longMax: Math.round(Math.max(0, ...long.map(x => x[1]))) }); } };
      requestAnimationFrame(f);
    });
    window.__painted = act => new Promise(done => { const t = performance.now(); act(); requestAnimationFrame(() => setTimeout(() => done(Math.round(performance.now() - t)), 0)); });
  });
  const step = async (name, f) => { try { out[name] = await f(); } catch (e) { out[name] = null; errors.push(name + ': ' + String(e).split('\n')[0].slice(0, 160)); } };
  const during = async (ms, act) => { const w = p.evaluate(m => window.__watch(m), ms); await act(); return w; };

  const t0 = Date.now();
  await p.goto(url);
  await step('loadMs', async () => { await p.waitForFunction(() => typeof lastState !== 'undefined' && lastState && lastState.ok && document.querySelector('#linearPane').offsetHeight > 0); await p.evaluate(() => new Promise(r => requestAnimationFrame(() => setTimeout(r, 0)))); return Date.now() - t0; });
  await p.waitForTimeout(500);
  await step('elements', () => p.evaluate(() => document.querySelectorAll('*').length));
  await step('renderTimelineMs', () => p.evaluate(() => { const t = performance.now(); renderLinear(lastState); document.body.offsetHeight; return Math.round(performance.now() - t); }));
  for (const c of spec.tabs || [])
    await step('open_' + c + 'Ms', () => p.evaluate(id => window.__painted(() => showComponent(id)), c));
  await step('idle', () => p.evaluate(() => window.__watch(1500)));
  // A panel in the area of the timeline covers it: back to the timeline
  if (!await p.locator('#linearScroll').boundingBox()) { await p.evaluate(() => showComponent('timeline')); await p.waitForTimeout(300); }
  const box = await p.locator('#linearScroll').boundingBox();
  await p.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await step('scroll', () => during(1500, async () => { for (let k = 0; k < 20; k++) { await p.mouse.wheel(k % 10 < 5 ? 200 : -200, 60); await p.waitForTimeout(50); } }));
  await step('zoom', () => during(2000, async () => { await p.keyboard.down('Control'); for (let k = 0; k < 10; k++) { await p.mouse.wheel(0, k < 5 ? -100 : 100); await p.waitForTimeout(60); } await p.keyboard.up('Control'); }));
  await step('zoomStepMs', () => p.evaluate(() => window.__painted(() => zoomBy(1.15))));
  // The timeline is drawn sharp a moment after the last zoom step (ZOOM_SHARP_MS): not part of what comes next
  await step('zoomSharpMs', async () => { const t = Date.now(); await p.waitForFunction(() => !zooming); await p.evaluate(() => new Promise(r => requestAnimationFrame(() => setTimeout(r, 0)))); return Date.now() - t; });
  if (spec.notes)
    await step('openNotesMs', async () => { const t = Date.now(); await p.evaluate(() => showComponent('notes')); await p.locator('.clip[data-name="' + spec.notes.clip + '"]').first().dblclick({ timeout: 20000 }); await p.evaluate(() => new Promise(r => requestAnimationFrame(() => setTimeout(r, 0)))); return Date.now() - t; });
  await step('play', async () => { await p.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op: 'play', on: true, from: 0 }) }).then(r => r.json())); await p.waitForTimeout(1500); return p.evaluate(() => window.__watch(3000)); });
  await step('faderMs', () => p.evaluate(async () => { const t = performance.now(); await api('trackMix', { track: 0, volumeDb: -4 }); return Math.round(performance.now() - t); }));
  await step('heapMb', () => p.evaluate(() => Math.round(performance.memory.usedJSHeapSize / 1e6)));
  out.failedRequests = failed;
  out.errors = [...new Set(errors)];
  console.log(JSON.stringify(out));
  await b.close();
})().catch(e => { console.log(JSON.stringify({ error: String(e).slice(0, 300) })); process.exit(1); });
