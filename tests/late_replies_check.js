// Flow UI with late replies (late_replies_flow in run_tests.py): what a loaded
// machine does by chance, on purpose — headless Chromium (playwright,
// NODE_PATH) holds the replies of single ops back. Test project
// mackie-control open, its guide on step 2 (Mackie in, far down in Settings).
//   settings (1366 x 768 and phone size): the sections of the dialog answer
//     late — it opens in one piece, the lit field stays where it is and in view
//   view: the built-in view arrives after the user opened Song goal — the
//     panel stays, a point typed there still goes out with Enter
//   fresh: nothing touched — the built-in view is taken over when it arrives
//   node tests/late_replies_check.js --port <port>
// Output: one JSON line {desktop, phone, view, fresh, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const port = args[args.indexOf('--port') + 1];
// longer than the 2 s in which a guide step scrolls its target into view again
const LATE = 2600;
const ROWS = { oscRows: 'oscSettings', midiSyncRows: 'midiSync', midiChaseRows: 'midiChase', push2Rows: 'push2', mackieRows: 'mackie', todoRows: 'uiTodoSettings' };

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const open = async (tag, viewport, hold) => {
    const ctx = await browser.newContext(viewport);
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(tag + ': ' + String(e)));
    await page.route('**/command', async r => {
      const op = (JSON.parse(r.request().postData() || '{}')).op;
      const wait = hold(op);
      if (!wait) return r.continue();
      const reply = await r.fetch();
      await wait;
      return r.fulfill({ response: reply }).catch(() => {});   // (page closed meanwhile)
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.clip', { state: 'attached', timeout: 30000 });
    return page;
  };
  const late = () => new Promise(res => setTimeout(res, LATE));

  const settings = async (tag, viewport) => {
    // Mackie answers first, everything above it late
    const page = await open(tag, viewport, op => op !== 'mackie' && Object.values(ROWS).includes(op) ? late() : null);
    const res = {};
    await page.waitForFunction(() => guide && guide.step === 1, null, { timeout: 15000 });
    await page.evaluate(() => { doAudioSettings(); });
    await page.waitForSelector('#swatchPop', { state: 'attached', timeout: 15000 });
    res.empty = await page.evaluate(ids => ids.filter(id => !document.getElementById(id).childElementCount), Object.keys(ROWS));
    const at = () => page.evaluate(() => { const h = document.querySelector('.guideHi'); return { lit: h && h.name, top: h && Math.round(h.getBoundingClientRect().top), inView: !!h && guideInView(h) }; });
    await page.waitForFunction(() => { const h = document.querySelector('.guideHi'); return h && h.name === 'mackieInput' && guideInView(h); }, null, { timeout: 5000 });
    res.first = await at();
    await page.waitForTimeout(LATE + 600);
    res.last = await at();
    // the picture of the Push 2 display comes in after the dialog is open
    res.picture = await page.waitForFunction(() => $('#push2Display').naturalWidth === 960, null, { timeout: 10000 }).then(() => true, () => false);
    out[tag] = res;
  };

  const view = async (touch) => {
    let letGo;
    const gate = new Promise(res => { letGo = res; });
    const page = await open(touch ? 'view' : 'fresh', { viewport: { width: 1366, height: 768 } }, op => op === 'getView' ? gate : null);
    const res = {};
    if (touch) {
      await page.click('#layoutBtn');
      await page.click('[data-add="goal"]');
      await page.waitForSelector('#goalNew', { state: 'visible', timeout: 10000 });
      await page.fill('#goalNew', 'Late view');
    }
    letGo();
    await page.waitForFunction(() => viewSaved, null, { timeout: 15000 });
    await page.waitForTimeout(200);
    if (touch) {
      res.goalShown = await page.isVisible('#goalNew');
      if (res.goalShown) {
        await page.press('#goalNew', 'Enter');
        res.added = await page.waitForFunction(() => goal.points.some(p => p.text === 'Late view'), null, { timeout: 10000 }).then(() => true, () => false);
      }
    } else res.asSaved = await page.evaluate(() => JSON.stringify(viewMainOf(viewJson())) === JSON.stringify(viewSavedMain()));
    out[touch ? 'view' : 'fresh'] = res;
  };

  const run = (tag, p) => p.catch(e => out.errors.push(tag + ': ' + String(e).split('\n')[0]));
  try {
    await Promise.all([
      run('desktop', settings('desktop', { viewport: { width: 1366, height: 768 } })),
      run('phone', settings('phone', { viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true })),
      run('view', view(true)), run('fresh', view(false))]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
