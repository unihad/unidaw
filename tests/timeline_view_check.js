// Only the clips in view are in the page (timeline_view_flow in run_tests.py):
// headless Chromium (playwright, NODE_PATH), 1366 x 768 and phone size, a song
// with two tracks of 60 clips each over 240 s.
//   node tests/timeline_view_check.js --port <port>
// Output: one JSON line {desktop: {...}, phone: {...}, errors}
const { chromium } = require('playwright');
const args = process.argv.slice(2);
const port = args[args.indexOf('--port') + 1];

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const run = async (name, viewport) => {
    const o = out[name] = {};
    const ctx = await browser.newContext({ viewport });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(name + ': ' + e));
    const ops = [];
    page.on('request', r => { try { const b = JSON.parse(r.postData() || '{}'); if (b.op) ops.push(b); } catch (e) {} });
    const asked = () => ops.filter(b => b.op === 'clipPeaks').length;
    const names = () => page.evaluate(() => [...document.querySelectorAll('#linearTracks .clip')].map(c => c.dataset.name));
    const scrollTo = async x => { await page.evaluate(v => { document.querySelector('#linearScroll').scrollLeft = v; }, x); await page.waitForTimeout(250); };
    const painted = () => page.waitForFunction(() => [...document.querySelectorAll('#linearTracks .clip')].every(c => c.querySelector('svg.wave')), null, { timeout: 20000 }).then(() => true, () => false);
    // the element is inside the visible part of the timeline, right of the headers
    const inView = sel => page.evaluate(q => {
      const el = document.querySelector(q);
      if (!el) return null;
      const r = el.getBoundingClientRect(), b = document.querySelector('#linearScroll').getBoundingClientRect(), h = document.querySelector('#linearScroll .ltlabel').getBoundingClientRect();
      return r.right > h.right && r.left < b.right && r.bottom > b.top && r.top < b.bottom;
    }, sel);

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.clip[data-name="a0"]', { timeout: 30000 });
    await page.waitForTimeout(500);
    o.start = await names();
    o.painted = await painted();
    await page.waitForTimeout(300);

    // A fader move and a full redraw ask for no content
    let n = asked();
    const nodes = await page.evaluate(() => { const c = document.querySelector('.clip[data-name="a0"]'); c._old = true; return !!c; });
    await page.evaluate(async () => { await api('trackMix', { track: 0, volumeDb: -7 }); await refresh(); });
    await page.waitForFunction(() => !document.querySelector('.clip[data-name="a0"]')._old, null, { timeout: 10000 });
    await page.waitForTimeout(400);
    o.fader = { nodes, asked: asked() - n, painted: await painted() };
    // New notes in one clip: exactly this one is asked for
    n = asked();
    await page.evaluate(async pitch => { await api('setMidiNotes', { track: 0, name: 'a1', notes: [{ pitch, beat: 0, beats: 0.5 }, { pitch: 90, beat: 1, beats: 0.5 }] }); await refresh(); }, name === 'phone' ? 50 : 40);
    await page.waitForTimeout(700);
    o.notes = { asked: ops.slice().filter(b => b.op === 'clipPeaks').slice(n).map(b => b.name) };

    // To the end and back: other clips, the order of the track, one tab stop
    await scrollTo(1e6);
    o.end = await names();
    o.endPainted = await painted();
    o.tabStops = await page.evaluate(() => document.querySelectorAll('#linearInner :is(.clip, .section)[tabindex="0"]').length);
    await scrollTo(0);
    o.back = await names();

    // Keyboard: along the row far past the first view, down to the other track
    await page.evaluate(() => { selectedClip = null; kbdAt = null; renderLinear(lastState); });
    await page.evaluate(() => kbdFocus({ kind: 'clip', track: lastState.trackList.find(t => t.clips.some(c => c.name === 'a0')).index, name: 'a0' }));
    const focused = () => page.evaluate(() => document.activeElement.dataset.name);
    o.keys = [];
    for (let k = 1; k <= 14; k++) {
      await page.keyboard.press('ArrowRight');
      o.keys.push({ name: await focused(), view: await inView('.clip.sel') });
    }
    await page.keyboard.press('ArrowDown');
    o.down = { name: await focused(), view: await inView('.clip.sel') };
    // The focus stays when its clip is scrolled out of view, the arrows go on from it
    await scrollTo(1e6);
    o.away = await focused();
    await page.keyboard.press('ArrowRight');
    await page.waitForTimeout(200);
    o.awayNext = { name: await focused(), view: await inView('.clip.sel') };
    await page.keyboard.press('Escape');
    await page.waitForTimeout(100);

    // A guided step that points at a clip out of view brings it in
    await scrollTo(0);
    o.guideBefore = (await names()).includes('b50');
    await page.evaluate(() => api('guideStart', { title: 'Far clip', steps: [{ target: '.clip[data-name="b50"]', text: 'This clip.' }] }));
    await page.waitForSelector('.clip.guideHi', { timeout: 10000 }).catch(() => {});
    await page.waitForTimeout(400);
    o.guide = await page.evaluate(() => ({ lit: (document.querySelector('.guideHi') || { dataset: {} }).dataset.name, missing: document.querySelector('#guideMissing').style.display !== 'none' }));
    o.guide.view = await inView('.clip[data-name="b50"]');
    await page.evaluate(() => api('guideStop'));
    await page.waitForTimeout(400);

    if (name === 'desktop') {
      // Drag a clip that was out of view: to the free end of the song
      await scrollTo(1e6);
      const box = await page.locator('.clip[data-name="a59"]').boundingBox();
      const pps = await page.evaluate(() => pps);
      const y = box.y + box.height - 8, x = box.x + box.width / 2;
      await page.mouse.move(x, y);
      await page.mouse.down();
      await page.mouse.move(x + pps, y, { steps: 5 });
      await page.mouse.move(x + 2 * pps, y, { steps: 5 });
      await page.mouse.up();
      await page.waitForTimeout(800);
      const mv = ops.filter(b => b.op === 'moveClip');
      o.drag = { moves: mv.length, name: (mv[0] || {}).name, start: (mv[0] || {}).start };
      await page.evaluate(async () => { await api('undo'); await refresh(); });
      await page.waitForTimeout(500);

      // Zoom: the same elements stretched, then sharp at the same place
      await scrollTo(600);
      o.zoom = await page.evaluate(async () => {
        const c = () => document.querySelector('.clip[data-name="a4"]');
        const w = () => c().getBoundingClientRect(), mark = w().left + 10;
        const el = c(), w0 = w().width;
        const t = timeAtX(mark);
        zoomBy(1.15, mark); zoomBy(1.15, mark);
        const mid = { same: c() === el, ratio: w().width / w0, at: timeAtX(mark) - t, stretched: el.parentElement.style.transform !== '' };
        const r1 = w();
        await new Promise(r => setTimeout(r, 500));
        const r2 = w();
        const sharp = { fresh: c() !== el, off: Math.abs(r2.left - r1.left) + Math.abs(r2.width - r1.width), stretched: c().parentElement.style.transform !== '' };
        // zooming far out while stretched brings the clips in
        const few = document.querySelectorAll('#linearTracks .clip').length;
        for (let k = 0; k < 8; k++) zoomBy(1 / 1.4, mark);
        const box = document.querySelector('#linearScroll').getBoundingClientRect();
        const t1 = timeAtX(box.right), miss = lastState.trackList.flatMap(t => t.clips).filter(x => x.start < t1 && !document.querySelector('.clip[data-name="' + x.name + '"]')).length;
        return { mid, sharp, out: { few, many: document.querySelectorAll('#linearTracks .clip').length, miss } };
      });
    }
    await ctx.close();
  };
  // one after the other: both change the same song
  for (const [name, viewport] of [['desktop', { width: 1366, height: 768 }], ['phone', { width: 390, height: 844 }]])
    await run(name, viewport).catch(e => out.errors.push(name + ': ' + String(e).split('\n')[0]));
  console.log(JSON.stringify(out));
  await browser.close();
})();
