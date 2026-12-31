// Clips dragged onto another track (clip_to_track_flow in run_tests.py). Opens
// the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "clip-to-track" open and drags with the
// mouse, at 1366x768 and at phone size:
// - Riff from Keys straight down onto Pluck, and down with a move in time;
// - Riff onto Pluck with Ctrl (copy);
// - Riff onto the audio track Loop (nothing is sent), onto the clip Answer
//   (refused, stays on Keys);
// - Riff open in the piano roll: the roll follows it.
// Every drag starts from the same state (undo after it).
//   node tests/clip_to_track_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the ops sent, labels, places and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try {
        const b = JSON.parse(rq.postData() || '{}');
        if (['moveClip', 'trimClip', 'duplicateClip'].includes(b.op)) sent.push(b);
      } catch (e) {}
    });
    const RIFF = '.clip[data-name="Riff"]';
    const lane = name => page.locator(`#linearTracks .ltrow[data-name="${name}"] .ltlane`).first();
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector(RIFF, { timeout: 30000 });
    await page.evaluate(async () => { await api('guideStop', {}, false); await api('treeSettings', { autoBranch: false }, false); });
    await page.waitForTimeout(600);

    // The row each clip is drawn in
    const places = () => page.evaluate(() => Object.fromEntries([...document.querySelectorAll('#linearTracks .clip')]
      .map(c => [c.closest('.ltrow').dataset.name + '/' + c.dataset.name, Math.round(parseFloat(c.style.left) / pps * 100) / 100])));

    const drag = async (name, to, secs, o = {}) => {
      const k = sent.length;
      await page.locator(RIFF).first().scrollIntoViewIfNeeded();
      const b = await page.locator(`.clip[data-name="${name}"]`).first().boundingBox();
      const t = await lane(to).boundingBox();
      const pps = await page.evaluate(() => window.eval('pps'));
      const x = b.x + b.width / 2, y = b.y + b.height / 2;
      const x1 = x + secs * pps, y1 = t.y + t.height / 2;
      if (o.mod) await page.keyboard.down(o.mod);
      await page.mouse.move(x, y);
      await page.mouse.down();
      for (let i = 1; i <= 8; i++) await page.mouse.move(x + (x1 - x) * i / 8, y + (y1 - y) * i / 8);
      const during = await page.evaluate((mid) => {
        const el = document.querySelector('.clip.cghost') || document.querySelector('.clip.cmoving');
        const r = el && el.getBoundingClientRect();
        const lit = document.querySelector('.ltrow.droptgt');
        return { label: (document.querySelector('.clip .cdraglab') || {}).textContent || '',
                 lit: lit ? lit.dataset.name : null, inRow: !!r && r.top < mid && r.bottom > mid };
      }, y1);
      if (shots && o.shot) await page.screenshot({ path: path.join(shots, o.shot) });
      await page.mouse.up();
      if (o.mod) await page.keyboard.up(o.mod);
      await page.waitForTimeout(700);
      const ops = sent.slice(k);
      const r = { ...during, n: ops.length, op: ops[0], places: await places(),
                  left: await page.evaluate(() => document.querySelectorAll('.droptgt, .cghost, .cmoving').length),
                  status: await page.evaluate(() => document.querySelector('#status').textContent),
                  roll: await page.evaluate(() => window.eval('prEdit && { track: trackName(prEdit.track), name: prEdit.name, notes: prNotes.length }')) };
      if (ops.length && !o.refused) await page.evaluate(async () => { await api('undo'); await refresh(); });
      await page.waitForTimeout(400);
      return r;
    };

    out.down = await drag('Riff', 'Pluck', 0, { shot: 'clip-to-track-move.png' });
    out.time = await drag('Riff', 'Pluck', 1.02);
    out.copy = await drag('Riff', 'Pluck', 0, { mod: 'Control', shot: 'clip-to-track-copy.png' });
    out.wrong = await drag('Riff', 'Loop', 1, { shot: 'clip-to-track-wrong-type.png' });
    out.overlap = await drag('Riff', 'Pluck', 4, { refused: true });

    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(600);
    out.phone = await drag('Riff', 'Pluck', 0, { shot: 'clip-to-track-phone.png' });
    await page.setViewportSize({ width: 1366, height: 768 });
    await page.waitForTimeout(600);

    await page.locator(RIFF).first().dblclick({ position: { x: 60, y: 30 } });
    await page.waitForFunction(() => window.eval('prEdit && prEdit.name === "Riff" && prNotes.length === 4'), null, { timeout: 10000 });
    out.roll = await drag('Riff', 'Pluck', 0);
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
