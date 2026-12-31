// Frame check of the video in the Flow UI (video_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium
// (playwright, NODE_PATH), whose project carries the sync test video
// (setVideo {testPattern}): every frame shows its number as 12 blocks on
// top (white = 1, highest bit left). The script reads the number from the
// picture the page shows and compares it with the frame under the playhead.
//   node tests/video_sync_check.js --port <port> [--play <seconds>]
// Then the same frame check with the Goniometer as a tab in front of the
// timeline; played = seconds the video moved on while playing there.
// Output: one JSON line {still: [{t, want, got}], play: {samples, within1, maxAbs, …},
// covered: {hidden, want, got, played}}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const playSeconds = parseFloat(arg('play', '0'));
// Answers to the position poll held back in turn (ms), as on a loaded machine
const LATE = [0, 220, 40, 0, 160, 230, 0, 90];

(async () => {
  const browser = await chromium.launch({ args: ['--autoplay-policy=no-user-gesture-required'] });
  const out = { still: [], errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    let polls = 0;
    await page.route('**/command', async r => {
      if (JSON.parse(r.request().postData() || '{}').op !== 'position') return r.continue();
      const wait = LATE[polls++ % LATE.length];
      try {
        const reply = await r.fetch();
        await new Promise(res => setTimeout(res, wait));
        await r.fulfill({ response: reply });
      } catch (e) { /* page closed meanwhile */ }
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof lastState !== 'undefined' && lastState && lastState.video
                                      && document.querySelector('#videoEl').readyState >= 2, null, { timeout: 30000 });

    // Number of the frame the element shows now (null: no picture)
    await page.evaluate(() => {
      const c = document.createElement('canvas');
      c.width = 640; c.height = 360;
      window.__frameNow = () => {
        const v = document.querySelector('#videoEl');
        if (v.readyState < 2) return null;
        const g = c.getContext('2d', { willReadFrequently: true });
        g.drawImage(v, 0, 0, 640, 360);
        let n = 0;
        for (let i = 0; i < 12; i++) {
          const p = g.getImageData(Math.round(i * 640 / 12 + 26), 15, 1, 1).data;
          n = n * 2 + (p[0] > 128 ? 1 : 0);
        }
        return n;
      };
    });
    const video = await page.evaluate(() => lastState.video);
    out.video = video;
    const expect = (t) => Math.floor((t - video.offset) * video.fps + 1e-6);

    // Stopped: playhead (cursor) at song times inside the video, also
    // right after and right before a frame border; the picture must show exactly that frame
    const times = [video.offset, video.offset + 0.04, video.offset + 1.0, video.offset + 1.52 - 0.001,
                   video.offset + 1.52 + 0.001, video.offset + 7.37, video.offset + 3.02];
    for (const t of times) {
      await page.evaluate((x) => { cursorPos = x; drawCursor(); }, t);
      const want = expect(t);
      let got = null;
      for (let i = 0; i < 60; i++) {
        await page.waitForTimeout(50);
        got = await page.evaluate(() => {
          const v = document.querySelector('#videoEl');
          return v.seeking ? null : window.__frameNow();
        });
        if (got === want) break;
      }
      out.still.push({ t: Math.round(t * 1000) / 1000, want, got });
    }

    // Before the video: the picture is hidden
    if (video.offset > 0.5) {
      await page.evaluate((x) => { cursorPos = x; drawCursor(); }, video.offset - 0.5);
      await page.waitForTimeout(200);
      out.hiddenBefore = await page.evaluate(() => document.querySelector('#videoBox').classList.contains('out'));
    }

    // Playing: frame shown against the frame under the playhead of the UI, on
    // every new frame of the element (requestVideoFrameCallback)
    if (playSeconds > 0) {
      await page.evaluate((x) => { cursorPos = x; drawCursor(); }, video.offset);
      await page.waitForTimeout(300);
      await page.evaluate(() => {
        window.__samples = [];
        const v = document.querySelector('#videoEl');
        const onFrame = (now, meta) => {
          if (playOn) {
            const t = playPos + (Date.now() - playAt) / 1000;
            window.__samples.push({ t, now: Date.now() / 1000, got: window.__frameNow(), media: meta.mediaTime });
          }
          v.requestVideoFrameCallback(onFrame);
        };
        v.requestVideoFrameCallback(onFrame);
        doPlay();
      });
      await page.waitForTimeout(playSeconds * 1000);
      const samples = await page.evaluate(() => { doPlay(); return window.__samples; });
      // Reference: the playhead of the UI as one straight line at rate 1
      // (median offset to the wall clock): a playhead that jumps shows in
      // uiJumpMs, not as a frame of the video that is off.
      const offs = samples.map(s => s.t - s.now).sort((a, b) => a - b);
      const off = offs.length ? offs[Math.floor(offs.length / 2)] : 0;
      const ref = s => s.now + off;
      // The first 0.5 s: the element starts and settles
      const t0 = samples.length ? ref(samples[0]) : 0;
      const diffs = samples.filter(s => ref(s) - t0 > 0.5 && s.got !== null).map(s => s.got - expect(ref(s)));
      out.play = {
        samples: diffs.length,
        within1: diffs.filter(d => Math.abs(d) <= 1).length,
        exact: diffs.filter(d => d === 0).length,
        maxAbs: diffs.reduce((m, d) => Math.max(m, Math.abs(d)), 0),
        meanDiff: diffs.length ? Math.round(diffs.reduce((a, b) => a + b, 0) / diffs.length * 100) / 100 : null,
        span: samples.length ? Math.round((ref(samples[samples.length - 1]) - t0) * 100) / 100 : 0,
        // largest gap between the playhead of the UI and the line (ms)
        uiJumpMs: Math.round(samples.reduce((m, s) => Math.max(m, Math.abs(s.t - ref(s))), 0) * 1000),
      };
    }

    // Another tab in front of the timeline: the video still follows
    // (it stands before: one that still runs would pass the wanted frame)
    await page.waitForFunction(() => !playOn && document.querySelector('#videoEl').paused, null, { timeout: 5000 });
    await page.evaluate(() => addComponent('goniometer'));
    await page.waitForFunction(() => shown('goniometer'), null, { timeout: 5000 });
    const c = out.covered = { hidden: await page.evaluate(() => !shown('timeline')), want: expect(video.offset + 5) };
    await page.evaluate((x) => { cursorPos = playPos = x; drawCursor(); }, video.offset + 5);
    for (let i = 0; i < 60 && c.got !== c.want; i++) {
      await page.waitForTimeout(50);
      c.got = await page.evaluate(() => document.querySelector('#videoEl').seeking ? null : window.__frameNow());
    }
    if (playSeconds > 0) {
      const at = () => page.evaluate(() => document.querySelector('#videoEl').currentTime);
      const from = await at();
      await page.evaluate(() => { doPlay(); });
      await page.waitForTimeout(2000);
      c.played = Math.round((await at() - from) * 100) / 100;
      await page.evaluate(() => { doPlay(); });
    }
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
