// Global search in the Flow UI (global_search_flow in run_tests.py). Opens the
// UI of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// with the test project "global-search" open; a sample library with
// "kick-808 deep", the preset "Warm Search Bass" and the recipe "Glassy search
// bass" are there. Ctrl+K opens the palette, words find the hits, Enter runs:
// track, plugin, clip, sample (Shift+Enter only listens), preset, command, op
// with JSON parameters, view (scope chip Views); the next search starts on All.
//   node tests/global_search_check.js --port <port> [--shots <dir>]
// Output: one JSON line {steps: {...}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { steps: {}, errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                  'listAutomatable', 'guideStatus', 'guideState', 'search', 'routing', 'listViews', 'getView', 'clipPeaks', 'clipNotes',
                  'liveAnalyzer', 'agentStatus', 'push2', 'recipeInfo', 'listPlugins'];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'search') out.searches = (out.searches || 0) + 1;
      if (!POLL.includes(body.op)) sent.push(body);
    });
    const status = () => page.evaluate(() => document.querySelector('#status .msg').textContent);
    const isOpen = () => page.evaluate(() => !!document.querySelector('#paletteDlg').open);

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.ltrow[data-name="Pad"]', { timeout: 30000 });
    await page.waitForTimeout(800);

    // Search for words, wait for the hit kind/title, move there with the arrows
    // and press Enter (or Shift+Enter); returns the ops sent by it
    const pick = async (words, kind, title, opts = {}) => {
      if (!await isOpen()) {
        await page.keyboard.press('Control+k');
        await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
      }
      await page.waitForFunction(() => document.activeElement && document.activeElement.id === 'paletteInput', null, { timeout: 5000 });
      if (opts.scope) await page.click('#paletteScopes button[data-scope="' + opts.scope + '"]');
      await page.fill('#paletteInput', '');
      await page.keyboard.type(words);
      const sel = '#paletteList .phit[data-kind="' + kind + '"][data-title="' + title + '"]';
      await page.waitForSelector(sel, { timeout: 15000 });
      await page.waitForTimeout(250);
      const idx = await page.evaluate(s => [...document.querySelectorAll('#paletteList .phit')].indexOf(document.querySelector(s)), sel);
      const groups = await page.evaluate(() => [...document.querySelectorAll('#paletteList .pgroup')].map(g => g.textContent));
      for (let i = 0; i < idx; i++) await page.keyboard.press('ArrowDown');
      const active = await page.evaluate(() => (document.querySelector('#paletteList .phit.active') || {}).dataset);
      const k = sent.length;
      if (opts.shot) await page.screenshot({ path: opts.shot });
      await page.keyboard.press(opts.shift ? 'Shift+Enter' : 'Enter');
      await page.waitForTimeout(opts.wait || 900);
      return { groups, active: active && active.kind + ':' + active.title, ops: sent.slice(k) };
    };

    // 1. Track: Pad is selected
    let r = await pick('pad', 'track', 'Pad', { shot: shots && shots + '/desktop.png' });
    out.steps.track = { ...r, open: await isOpen(), selected: await page.evaluate(() => !!document.querySelector('.ltrow.sel[data-name="Pad"]')),
                        status: await status() };

    // 2. Plugin: Reverb at the end of the chain of the selected track Pad
    r = await pick('reverb', 'plugin', 'Reverb', { wait: 1500 });
    out.steps.plugin = { ...r, status: await status() };

    // 3. Clip: Lead Hook selected, cursor at its start
    r = await pick('lead hook', 'clip', 'Lead Hook');
    out.steps.clip = { ...r, selectedClip: await page.evaluate(() => selectedClip), cursor: await page.evaluate(() => cursorPos),
                       status: await status() };

    // 4. Sample: Shift+Enter listens (palette stays, nothing inserted), Enter inserts at the cursor
    r = await pick('kick 808', 'sample', 'kick-808 deep', { shift: true, wait: 500 });
    out.steps.samplePreview = { ...r, open: await isOpen() };
    r = await pick('kick 808', 'sample', 'kick-808 deep', { wait: 1500 });
    out.steps.sample = { ...r, status: await status() };

    // 5. Preset into its module
    r = await pick('warm search', 'preset', 'Warm Search Bass', { wait: 1500 });
    out.steps.preset = { ...r, status: await status() };

    // 6. Recipe hit shows (applying it has its own test)
    await page.keyboard.press('Control+k');
    await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
    await page.keyboard.type('glassy');
    out.steps.recipe = await page.waitForSelector('#paletteList .phit[data-kind="recipe"][data-title="Glassy search bass"]', { timeout: 15000 })
      .then(() => true, () => false);
    await page.keyboard.press('Escape');
    await page.waitForTimeout(400);
    out.steps.escape = !await isOpen();

    // 7. Command: Play / Stop twice
    // the page learns the play state from its poll: wait for it (machine load)
    const playing = (on) => page.waitForFunction(v => playOn === v, on, { timeout: 15000 }).then(() => on, () => !on);
    r = await pick('play', 'command', 'Play / Stop');
    out.steps.play = { ...r, playing: await playing(true) };
    r = await pick('play', 'command', 'Play / Stop');
    out.steps.stop = { ...r, playing: await playing(false) };

    // 8. Op with parameters: Esc in the parameter step goes back, then run it
    r = await pick('trackmix', 'op', 'trackMix', { wait: 300 });
    const placeholder = await page.evaluate(() => document.querySelector('#paletteInput').placeholder);
    await page.keyboard.press('Escape');
    const back = await page.waitForSelector('#paletteList .phit[data-kind="op"][data-title="trackMix"]', { timeout: 10000 }).then(() => true, () => false)
      && await isOpen() && await page.evaluate(() => document.querySelector('#paletteInput').value) === 'trackmix';
    r = await pick('trackmix', 'op', 'trackMix', { wait: 300 });
    let k = sent.length;
    await page.keyboard.type('{"track": "Bass", "volumeDb": -12}');
    await page.keyboard.press('Enter');
    await page.waitForTimeout(1200);
    out.steps.op = { placeholder, back, ops: sent.slice(k), open: await isOpen(), status: await status() };

    // 9. View via the scope chip Views
    r = await pick('mix', 'view', 'Mix', { scope: 'view', wait: 1200 });
    out.steps.view = { ...r, view: await page.evaluate(() => viewName) };

    // 10. The Search button opens it too, on All again (the chip Views was on
    // before); with a chip on, "Nothing found" names it
    const chips = () => page.evaluate(() => [...document.querySelectorAll('#paletteScopes button.on')].map(b => b.textContent));
    const foot = () => page.evaluate(() => document.querySelector('#paletteFoot').textContent);
    const settled = () => page.waitForFunction(() => /^(\d+ hits|Nothing found)/.test(document.querySelector('#paletteFoot').textContent),
                                               null, { timeout: 15000 });
    await page.click('#searchBtn');
    await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
    out.steps.button = true;
    out.steps.reset = { chips: await chips() };
    await page.fill('#paletteInput', 'reverb');
    await settled();
    out.steps.reset.reverb = await page.evaluate(() => !!document.querySelector('#paletteList .phit[data-kind="plugin"][data-title="Reverb"]'));
    await page.click('#paletteScopes button[data-scope="command"]');
    await settled();
    out.steps.reset.foot = await foot();
    if (shots) await page.screenshot({ path: shots + '/desktop-filter.png' });
    await page.click('#paletteScopes button[data-scope="all"]');
    await page.fill('#paletteInput', 'zzqqxx');
    await settled();
    out.steps.reset.footAll = await foot();
    await page.click('#paletteScopes button[data-scope="command"]');
    await page.keyboard.press('Escape');
    await page.waitForFunction(() => !document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(800);
    // the phone: Search folds into ⋯ when the bar is full — the entry opens it
    const folded = await page.evaluate(() => document.querySelector('#searchBtn').classList.contains('tbhide'));
    if (folded) {
      await page.click('#moreBtn');
      await page.click('#moreMenu [data-for="searchBtn"]');
    } else await page.click('#searchBtn');
    await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
    out.steps.phoneOpen = { folded, open: true, chips: await chips() };
    await page.keyboard.type('bass');
    await page.waitForSelector('#paletteList .phit[data-kind="track"]', { timeout: 15000 });
    await page.waitForTimeout(400);
    out.steps.phone = await page.evaluate(() => {
      const box = el => el.getBoundingClientRect();
      const inside = b => b.left >= 0 && b.right <= innerWidth + 0.5 && b.top >= 0 && b.bottom <= innerHeight + 0.5;
      const input = box(document.querySelector('#paletteInput'));
      const hit = box(document.querySelector('#paletteList .phit'));
      return { input: inside(input), hit: inside(hit), hitHeight: hit.height,                proj: box(document.querySelector('#projBtn')).width };
    });
    if (shots) await page.screenshot({ path: shots + '/phone.png' });
    if (shots) {
      await page.click('#paletteScopes button[data-scope="command"]');
      await page.fill('#paletteInput', 'reverb');
      await settled();
      await page.screenshot({ path: shots + '/phone-filter.png' });
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
