// Play starts where the clock stands (play_from_playhead_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the sections Verse (0-8 s) and Break (8-12 s) and one clip
// over both, and presses Space:
// - without play cursor and selection: stop, clock, play from there; the same
//   with stop and play right after each other;
// - with Break selected, and after a reload with only its loop range;
// - after a click in the ruler at 5 s;
// - after the song ran to its end;
// - Play over OSC after each of these rounds;
// - the play cursor after a reload, set and taken away from outside;
// - with the Goniometer as a tab in front of the timeline: the clock runs on.
//   node tests/play_playhead_check.js --port <port> --osc <port> [--shots <dir>]
// Output: one JSON line {<case>: {from, clock, engine, next}, errors}: start of
// the first Play, clock and engine after the stop, start of the next Play,
// osc {clock, start}: clock and the start of Play over OSC;
// cursor {reload, outside, none};
// covered: {hidden, clocks} — clock and engine while playing, timeline covered
const { chromium } = require('playwright');
const path = require('path');
const dgram = require('dgram');

const args = process.argv.slice(2);
const arg = name => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port');
const shots = arg('shots');
const oscPort = +arg('osc');
const oscPlay = Buffer.from('/unidaw/play\0\0\0\0,\0\0\0');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const starts = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try {
        const b = JSON.parse(rq.postData() || '{}');
        if (b.op === 'play' && b.on) starts.push(b.from === undefined ? null : b.from);
      } catch (e) {}
    });
    const open = async () => {
      await page.goto(`http://127.0.0.1:${port}/ui`);
      await page.waitForSelector('.section[data-name="Break"]', { timeout: 30000 });
      await page.waitForTimeout(800);
    };
    const playing = on => page.waitForFunction(on => playOn === on, on, { timeout: 15000 });
    const space = async on => { await page.keyboard.press('Space'); await playing(on); };
    const clock = () => page.evaluate(async () => {
      const [m, s] = $('#timeDisp').textContent.split(':');
      return { clock: +m * 60 + +s, engine: (await api('position', {}, false)).position };
    });
    // Play, stop, read the clock, play again, stop
    const round = async (name, wait = 1200) => {
      const k = starts.length;
      await space(true);
      await page.waitForTimeout(wait);
      await space(false);
      await page.waitForTimeout(700);
      const c = await clock();
      if (shots) await page.screenshot({ path: path.join(shots, `agent-daw-play-${name}.png`) });
      await space(true);
      await page.waitForTimeout(300);
      await space(false);
      await page.waitForTimeout(700);
      out[name] = { from: starts[k], ...c, next: starts[k + 1] };
      const at = (await clock()).clock;
      const udp = dgram.createSocket('udp4');
      await new Promise(done => udp.send(oscPlay, oscPort, '127.0.0.1', done));
      udp.close();
      const start = await page.evaluate(async () => {
        for (let i = 0; i < 100; i++) {
          const p = await api('position', {}, false);
          if (p.playing) return p.position;
          await new Promise(r => setTimeout(r, 20));
        }
        return null;
      });
      await playing(true);
      await space(false);
      await page.waitForTimeout(700);
      out[name].osc = { clock: at, start };
    };
    const select = () => page.locator('.section[data-name="Break"]').click({ position: { x: 12, y: 8 } });

    await open();
    await round('free');

    // Stop and play right after each other: no position answer in between
    const before = await clock();
    await space(true);
    await page.waitForTimeout(1000);
    await space(false);
    await space(true);
    await space(false);
    await page.waitForTimeout(700);
    out.quick = { before: before.clock, next: starts[starts.length - 1] };

    await select();
    await page.waitForFunction(() => selectedSection === 'Break', null, { timeout: 5000 });
    await round('section');
    await open();   // the selection is gone, the loop range stays
    await round('range');
    const b = await page.locator('#linearRuler').boundingBox();
    await page.mouse.click(b.x + 5 * await page.evaluate(() => pps), b.y + b.height - 4);
    await page.waitForTimeout(300);
    await round('ruler');

    // The daemon keeps the cursor: after a reload, and set by another window
    const cursorIs = t => page.waitForFunction(t => cursorPos === t, t, { timeout: 5000 }).then(() => t, () => 'timeout');
    const outside = at => page.evaluate(at => fetch('/command', { method: 'POST',
      headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op: 'playCursor', at }) }).then(() => {}), at);
    await open();
    out.cursor = { reload: await page.evaluate(() => Math.round(cursorPos * 100) / 100) };
    await outside(3);
    out.cursor.outside = await cursorIs(3);
    await outside(null);
    out.cursor.none = await cursorIs(null);

    // Through the song end, without range and cursor
    await page.evaluate(() => api('loop', {}));
    await open();
    await page.evaluate(() => api('play', { on: true, from: lastState.length - 0.8 }));
    await playing(true);
    await playing(false);
    await page.waitForTimeout(700);
    out.end = await clock();
    await space(true);
    await page.waitForTimeout(300);
    await space(false);
    out.end.next = starts[starts.length - 1];

    // A tab in front of the timeline
    await page.evaluate(() => addComponent('goniometer'));
    await page.waitForFunction(() => shown('goniometer'), null, { timeout: 5000 });
    out.covered = { hidden: await page.evaluate(() => !shown('timeline')), clocks: [] };
    await space(true);
    for (let i = 0; i < 3; i++) {
      await page.waitForTimeout(700);
      out.covered.clocks.push(await clock());
    }
    if (shots) await page.screenshot({ path: path.join(shots, 'agent-daw-play-covered.png') });
    await space(false);
    await page.evaluate(() => showComponent('timeline'));

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await open();
      await round('phone');
    }
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
