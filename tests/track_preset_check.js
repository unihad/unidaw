// Track presets in the Flow UI (track_preset_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "track-preset" open: "+ Preset" without a
// preset says how to save one, "Save as preset…" in the track window of Keys,
// Replace for a taken name, a click on the preset loads it into the Chorus,
// Undo in the status line, without clips, × (two clicks) deletes it.
//   node tests/track_preset_check.js --port <port> [--width w --height h] [--shot <png prefix>]
// Output: one JSON line {...results, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const width = +arg('width', 1366);
const height = +arg('height', 768);
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.setDefaultTimeout(20000);
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let b = {};
      try { b = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (['saveTrackPreset', 'loadTrackPreset', 'deleteTrackPreset', 'undo'].includes(b.op)) sent.push(b);
    });
    const ops = async (fn, wait = 900) => {
      const k = sent.length;
      await fn();
      await page.waitForTimeout(wait);
      return sent.slice(k);
    };
    const inside = () => page.evaluate(() => {
      const w = document.querySelector('#swatchPop'), r = w.getBoundingClientRect();
      return r.left >= 0 && r.right <= innerWidth + 0.5 && r.top >= 0 && r.bottom <= innerHeight + 0.5 && w.scrollWidth <= w.clientWidth + 1;
    });
    const has = name => page.evaluate(n => !!document.querySelector(`.ltrow[data-name="${n}"]`), name);
    const status = () => page.evaluate(() => document.querySelector('#status').textContent);
    const list = async () => {
      if (await page.$('#trackPresetList')) return;
      await page.click('#addPresetBtn');
      await page.waitForSelector('#trackPresetList > *');
    };
    const empty = () => page.evaluate(() => /Save as preset/.test(document.querySelector('#trackPresetList').textContent));
    const saveDialog = async () => {
      if (!await page.$('#trackWin')) await page.click('.ltrow[data-name="Keys"] .ltlabel', { position: { x: 20, y: 10 } });
      await page.click('#trackWinSavePreset');
      await page.waitForSelector('#trackPresetSave');
      await page.waitForTimeout(300);
    };

    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    await page.waitForSelector('.ltrow[data-name="Keys"] .ltlabel', { timeout: 30000 });
    await page.waitForTimeout(800);
    await list();
    out.empty = await empty();
    await page.keyboard.press('Escape');

    await saveDialog();
    out.inside = [await inside()];
    if (shot) await page.screenshot({ path: shot + '-save.png' });
    out.save = await ops(() => page.click('#trackPresetSave'));
    out.saved = await status();
    await saveDialog();
    out.replace = [await page.textContent('#trackPresetSave')];
    await page.fill('#trackPresetName', 'Other keys');
    out.replace.push(await page.textContent('#trackPresetSave'));
    await page.keyboard.press('Escape');
    if (await page.$('#trackWin')) await page.keyboard.press('Escape');

    await list();
    await page.selectOption('#trackPresetSection', 'Chorus');
    out.inside.push(await inside());
    out.row = await page.evaluate(() => ['.tpname', '.tpinfo'].map(s => document.querySelector('#trackPresetList .tprow[data-name="Keys"] ' + s).textContent));
    if (shot) await page.screenshot({ path: shot + '-list.png' });
    out.load = await ops(() => page.click('#trackPresetList .tprow[data-name="Keys"] .tpload'), 1500);
    await page.waitForSelector('.ltrow[data-name="Keys 2"]').catch(() => {});
    out.loaded = await has('Keys 2');
    if (shot) await page.screenshot({ path: shot + '-loaded.png' });
    out.undo = (await ops(() => page.click('#status button'), 1200)).map(b => ({ op: b.op }));
    out.gone = !await has('Keys 2');

    await list();
    await page.selectOption('#trackPresetSection', 'Chorus');
    await page.uncheck('#trackPresetWithClips');
    out.sound = await ops(() => page.click('#trackPresetList .tprow[data-name="Keys"] .tpload'), 1500);

    await list();
    const del = '#trackPresetList .tprow[data-name="Keys"] .tpdel';
    out.del1 = await ops(() => page.click(del), 200);
    out.del2 = await ops(() => page.click(del));
    out.empty2 = await empty();
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
