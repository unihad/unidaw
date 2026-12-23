// Plugin preview in the search (plugin_preview_flow in run_tests.py).
// Opens the UI of a running unidaw instance with the test project
// plugin-preview in headless Chromium (playwright, NODE_PATH): Ctrl+K, 4osc,
// ▶ next to the plugin hit; then the track Keys selected through the search
// and Shift+Enter on Reverb. Playing is stubbed (headless has no output):
// the stub notes the URL the page plays.
//   node tests/plugin_preview_check.js --port <port> [--shots <dir>]
// Output: one JSON line {button, click, shift, open, errors}; with --shots
// desktop.png and phone.png of the hits with ▶.
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');

const stubPlay = () => {
  window.__played = [];
  HTMLMediaElement.prototype.play = function () {
    const u = new URL(this.src);
    window.__played.push(u.pathname + u.search);
    return Promise.resolve();
  };
};

async function run (browser, viewport, out, full) {
  const page = await browser.newPage({ viewport });
  page.on('pageerror', e => out.errors.push(String(e)));
  await page.addInitScript(stubPlay);
  const sent = [];
  page.on('request', rq => {
    if (!rq.url().endsWith('/command')) return;
    let body = {};
    try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
    if (['previewPlugin', 'addPlugin', 'loadPreset', 'addClip'].includes(body.op)) sent.push(body);
  });
  const status = () => page.evaluate(() => document.querySelector('#status .msg').textContent);
  const played = () => page.evaluate(() => window.__played.slice(-1)[0] || '');

  await page.goto(`http://127.0.0.1:${port}/ui`);
  await page.waitForSelector('.ltrow[data-name="Keys"]', { timeout: 30000 });
  await page.waitForTimeout(800);

  const search = async (words, kind, title) => {
    if (!await page.evaluate(() => !!document.querySelector('#paletteDlg').open)) {
      await page.keyboard.press('Control+k');
      await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
    }
    await page.waitForFunction(() => document.activeElement && document.activeElement.id === 'paletteInput', null, { timeout: 5000 });
    await page.fill('#paletteInput', '');
    await page.keyboard.type(words);
    const sel = '#paletteList .phit[data-kind="' + kind + '"][data-title="' + title + '"]';
    await page.waitForSelector(sel, { timeout: 15000 });
    await page.waitForTimeout(250);
    return sel;
  };
  const waitPreview = async (k) => {
    await page.waitForFunction((n) => (document.querySelector('#status .msg').textContent || '').startsWith('preview of ')
                                      || window.__played.length > n, k, { timeout: 30000 }).catch(() => {});
    await page.waitForTimeout(200);
  };

  // ▶ next to 4OSC
  const sel = await search('4osc', 'plugin', '4OSC');
  out.button = await page.locator(sel + ' button.pprev').isVisible();
  if (shots) await page.screenshot({ path: shots + '/' + (full ? 'desktop' : 'phone') + '.png' });
  if (!full) { await page.close(); return; }
  let k = sent.length;
  const n = await page.evaluate(() => window.__played.length);
  await page.locator(sel + ' button.pprev').click();
  await waitPreview(n);
  out.click = { ops: sent.slice(k).map(s => s.op), params: sent.slice(k)[0] || {}, played: await played(), status: await status() };

  // Track Keys through the search (Enter selects it), then Shift+Enter on Reverb
  const keys = await search('keys', 'track', 'Keys');
  const idx = await page.evaluate(s => [...document.querySelectorAll('#paletteList .phit')].indexOf(document.querySelector(s)), keys);
  for (let i = 0; i < idx; i++) await page.keyboard.press('ArrowDown');
  await page.keyboard.press('Enter');
  await page.waitForFunction(() => !document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
  await page.waitForTimeout(900);
  const rev = await search('reverb', 'plugin', 'Reverb');
  const ri = await page.evaluate(s => [...document.querySelectorAll('#paletteList .phit')].indexOf(document.querySelector(s)), rev);
  for (let i = 0; i < ri; i++) await page.keyboard.press('ArrowDown');
  k = sent.length;
  const m = await page.evaluate(() => window.__played.length);
  await page.keyboard.press('Shift+Enter');
  await waitPreview(m);
  out.shift = { ops: sent.slice(k).map(s => s.op), params: sent.slice(k)[0] || {}, played: await played(), status: await status() };
  out.open = await page.evaluate(() => !!document.querySelector('#paletteDlg').open);
  await page.close();
}

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    await run(browser, { width: 1366, height: 768 }, out, true);
    if (shots) await run(browser, { width: 390, height: 844 }, { errors: out.errors }, false);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
