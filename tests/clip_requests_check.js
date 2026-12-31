// Requests of the timeline for the content of its clips (clip_requests_flow in
// run_tests.py): headless Chromium (playwright, NODE_PATH), 1366 x 768, a song
// with many MIDI clips, each clipPeaks reply held back for a moment.
//   load: redraws and zoom steps while requests are open — how many are open at
//     once, in all and per clip, how often each clip is asked for, and whether
//     clips out of view were asked for while one in view still waited
//   fader: requests after a fader move (none)
//   scroll: a new tempo, then to the end of the song — the clips in view there
//     come before the rest
//   node tests/clip_requests_check.js --port <port>
// Output: one JSON line {load, fader, scroll, failed, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const port = args[args.indexOf('--port') + 1];
const LATE = 15;

(async () => {
  const browser = await chromium.launch();
  const out = { failed: 0, errors: [] };
  const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
  page.on('pageerror', e => out.errors.push(String(e)));
  page.on('requestfailed', r => { if ((r.postData() || '').includes('"clipPeaks"')) out.failed++; });
  // In the page: every clipPeaks request with what was open and in view then
  await page.addInitScript(late => {
    const real = window.fetch;
    const open = new Map();
    window.__log = [];
    window.fetch = async (url, init) => {
      const body = url === '/command' ? JSON.parse(init.body) : {};
      if (body.op !== 'clipPeaks') return real(url, init);
      const id = body.track + '|' + body.name;
      open.set(id, (open.get(id) || 0) + 1);
      const box = document.querySelector('#linearScroll').getBoundingClientRect();
      const bare = [...document.querySelectorAll('.clip[data-name]')].filter(c => !c.querySelector('svg.wave')).map(c => {
        const r = c.getBoundingClientRect();
        // view: clearly in view; out: clearly out of it — a clip at the edge is neither
        const by = m => r.right > box.left + m && r.left < box.right - m && r.bottom > box.top + m && r.top < box.bottom - m;
        return { name: c.dataset.name, view: by(20), out: !by(-20) };
      });
      window.__log.push({ id, all: [...open.values()].reduce((a, b) => a + b, 0), same: open.get(id),
        out: bare.some(c => c.out && c.name === body.name), view: bare.filter(c => c.view).length });
      try {
        const r = await real(url, init);
        await new Promise(res => setTimeout(res, late));
        return r;
      } finally {
        open.set(id, open.get(id) - 1);
      }
    };
  }, LATE);

  const allPainted = () => page.waitForFunction(() => {
    const c = [...document.querySelectorAll('.clip[data-name]')];
    return c.length > 0 && c.every(x => x.querySelector('svg.wave'));
  }, null, { timeout: 60000 }).then(() => true, () => false);
  const sum = log => {
    const count = {};
    for (const l of log) count[l.id] = (count[l.id] || 0) + 1;
    return { requests: log.length, clips: Object.keys(count).length, open: Math.max(0, ...log.map(l => l.all)), perClip: Math.max(0, ...log.map(l => l.same)),
      asked: Math.max(0, ...Object.values(count)) };
  };
  // Asked for a clip out of view while more clips in view were bare than can be open
  const early = log => log.filter(l => l.out && l.view > l.all).length;

  try {
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => window.__log.length > 0, null, { timeout: 30000 });
    for (let k = 0; k < 5; k++) {
      await page.evaluate(() => renderLinear(lastState));
      await page.waitForTimeout(60);
    }
    await page.evaluate(() => zoomBy(1.15));
    await page.waitForTimeout(60);
    await page.evaluate(() => zoomBy(1 / 1.15));
    const painted = await allPainted();
    const log = await page.evaluate(() => window.__log);
    out.load = { painted, ...sum(log), early: early(log), inView: Math.max(...log.map(l => l.view)) };

    // A fader move leaves the content of the clips as it is
    out.fader = await page.evaluate(async () => {
      window.__log.length = 0;
      await api('trackMix', { track: 0, volumeDb: -5 });
      await refresh();
      await new Promise(r => setTimeout(r, 500));
      return { requests: window.__log.length };
    });
    out.fader.painted = await allPainted();

    // Another tempo changes every clip; to the end while it loads
    await page.evaluate(async () => { window.__log.length = 0; await api('updateSection', { name: lastState.sections[0].name, bpm: 125 }); await refresh(); });
    await page.waitForFunction(() => window.__log.length > 0, null, { timeout: 30000 });
    const at = await page.evaluate(async () => {
      const sc = document.querySelector('#linearScroll');
      sc.scrollLeft = sc.scrollWidth;
      await new Promise(r => requestAnimationFrame(() => requestAnimationFrame(() => setTimeout(r, 0))));   // the observer has reported
      return { from: window.__log.length, left: sc.scrollLeft };
    });
    const painted2 = await allPainted();
    const log2 = await page.evaluate(() => window.__log);
    const rest = log2.slice(at.from);
    out.scroll = { painted: painted2, left: at.left, ...sum(log2), early: early(rest), inView: Math.max(0, ...rest.map(l => l.view)) };
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  }
  console.log(JSON.stringify(out));
  await browser.close();
})();
