// The Flow UI loads the cells of the routing matrix only for what shows them
// (matrix_on_demand_flow in run_tests.py). Headless Chromium (playwright,
// NODE_PATH), 1366 x 768, test project "track-window" with a warped clip on
// Guitar. Notes every state/routing reply: which cells it asked for and whether
// it brought a matrix. Simple, Mixer and a change load none; the track window
// loads the row and column of its track and shows the same as with the whole
// matrix; Complex loads all, docked and floating, and nothing twice.
//   node tests/matrix_on_demand_check.js --port <port> [--shot <png>]
// Output: one JSON line {...results, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = name => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const replies = [];
    page.on('response', async rs => {
      if (!rs.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rs.request().postData() || '{}'); } catch (e) {}
      if (body.op !== 'state' && body.op !== 'routing') return;
      const entry = { op: body.op, asked: body.matrix };
      replies.push(entry);
      try {
        const j = await rs.json(), rt = body.op === 'state' ? j.routing : j;
        entry.matrix = !!(rt && (rt.matrix || rt.inputMatrix));
        entry.of = rt && rt.matrixOf;
      } catch (e) { entry.matrix = null; }
    });
    // Runs fn and returns the replies until it is quiet again
    const during = async fn => { const k = replies.length; await fn(); await page.waitForTimeout(900); return replies.slice(k); };
    const change = db => page.evaluate(async v => { await api('trackMix', { track: 'Guitar', volumeDb: v }); await refresh(); }, db);
    const options = sel => page.evaluate(s => { const e = document.querySelector(s); return e ? [...e.options].map(o => o.value).filter(Boolean) : null; }, sel);

    out.load = await during(async () => {
      await page.goto(`http://127.0.0.1:${port}/ui`);
      await page.waitForSelector('.chain[data-name="Guitar"]', { timeout: 30000 });
    });
    out.simpleSends = await options('.chain[data-name="Guitar"] .sendsel');
    out.simpleChange = await during(() => change(-3));
    out.markers = await page.evaluate(() => {
      const c = lastState.trackList.find(t => t.name === 'Guitar').clips.find(x => x.warp);
      return c && c.warp.markers ? c.warp.markers.length : null;
    });

    out.mixer = await during(async () => { await page.evaluate(() => showComponent('mixer')); await change(-4); });
    out.mixerSends = await page.evaluate(() => [...document.querySelectorAll('#routing select')].filter(s => s.options[0] && s.options[0].textContent === '+ send')
      .map(s => [...s.options].map(o => o.value).filter(Boolean)));

    // Track window over the mixer: its own cells, the same picture as with the whole matrix
    const cons = () => page.evaluate(() => [...document.querySelectorAll('#trackWin .twlist')].map(e => e.innerHTML).join('\n'));
    out.window = await during(() => page.click('.ltrow[data-name="Keys"]:not(.lanerow) .ltlabel'));
    out.windowCells = await page.evaluate(() => document.querySelectorAll('#trackWin .rcell').length);
    const part = await cons();
    if (shot) await page.screenshot({ path: shot });
    await page.evaluate(async () => { lastState.routing = await api('routing', { matrix: true }); renderTrackWin(); });
    out.windowSame = part === await cons();
    out.windowChange = await during(() => change(-5));
    out.switched = await during(() => page.click('.ltrow[data-name="Bass"]:not(.lanerow) .ltlabel'));
    await page.keyboard.press('Escape');
    out.windowClosed = await during(() => change(-6));

    // Complex
    const grid = () => page.evaluate(() => ({ cells: document.querySelectorAll('#routing .rmatrix .rcell').length,
      unknown: [...document.querySelectorAll('#routing .rmatrix .rcell')].filter(b => b.title.startsWith('unknown')).length }));
    await page.evaluate(() => showComponent('routing'));
    out.complex = await during(() => page.click('.rmodes button[data-mode="complex"]'));
    out.complexGrid = await grid();
    out.complexChange = await during(() => change(-7));
    out.hidden = await during(async () => { await page.evaluate(() => showComponent('mixer')); await change(-8); });
    out.floating = await during(() => page.evaluate(() => { showComponent('routing'); floatComponent('routing'); }));
    out.floatingGrid = await grid();
    out.floatingChange = await during(() => change(-9));
    out.backToSimple = await during(async () => { await page.click('.rmodes button[data-mode="simple"]'); await change(-10); });
  } catch (e) {
    out.errors.push(String(e));
  }
  console.log(JSON.stringify(out));
  await browser.close();
})();
