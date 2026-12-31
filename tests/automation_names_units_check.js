// Names and units in the automation lane (automation_names_units_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "automation-record" open, opens the A lane
// of Chords and picks the plugin parameter --param (with a curve) in it. Then
// adds, renames and removes a module: the list follows without a reload.
//   node tests/automation_names_units_check.js --port <port> --param <p1.Frequency>
//        [--width 1366 --height 768] [--shot <png>]
// Output: one JSON line {options, value, points, between, loadsAfterFader,
//   goneTarget, backTarget, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), param = arg('param'), shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: +arg('width', 1366), height: +arg('height', 768) } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    const aBtn = '.ltrow[data-name="Chords"] .autobtn', row = '.autorow[data-name="Chords"]';
    await page.waitForSelector(aBtn, { timeout: 30000 });
    await page.waitForTimeout(800);
    if (!await page.$(row)) await page.click(aBtn);
    // the targets arrive after the lane
    await page.waitForFunction(([r, p]) => [...document.querySelectorAll(r + ' .autosel option')].some(o => o.value === p), [row, param], { timeout: 10000 });
    await page.selectOption(row + ' .autosel', param);
    await page.waitForFunction(r => / Hz$/.test(document.querySelector(r + ' .autoval')?.textContent || '')
                                    && / Hz/.test(document.querySelector(r + ' .apt title')?.textContent || ''), row, { timeout: 10000 });
    Object.assign(out, await page.evaluate(([r, p]) => ({
      options: [...document.querySelectorAll(r + ' .autosel option')].map(o => o.textContent),
      value: document.querySelector(r + ' .autoval').textContent,
      points: [...document.querySelectorAll(r + ' .apt title')].map(t => t.textContent.split('\n')[0]),
      between: autoValueText({ param: p, realUnit: 'Hz' }, 0.2),
    }), [row, param]));
    if (shot) await page.screenshot({ path: shot });

    // The list follows the song without a reload of the page: a new module, its
    // name, undo and redo; a fader move does not load it again
    const cmd = (op, params) => page.evaluate(([o, q]) => api(o, q, false), [op, params || {}]);
    const has = (text, yes = true) => page.waitForFunction(([r, t, y]) => [...document.querySelectorAll(r + ' .autosel option')]
      .some(o => o.textContent.startsWith(t)) === y, [row, text, yes], { timeout: 10000 })
      .catch(() => { throw new Error(`list ${yes ? 'without' : 'still with'} "${text}"`); });
    const id = (await cmd('addPlugin', { name: 'Reverb', track: 'Chords', at: 'end' })).id;
    await has('Reverb \u00b7 ');
    await page.selectOption(row + ' .autosel', id + '.wet');
    await cmd('renamePlugin', { plugin: id, name: 'Hall' });
    await has('Hall \u00b7 ');
    await has('Reverb \u00b7 ', false);
    if (shot) await page.screenshot({ path: shot.replace('.png', '-renamed.png') });
    let loads = 0;
    page.on('request', q => { if ((q.postData() || '').includes('"listAutomatable"')) loads++; });
    await cmd('trackMix', { track: 'Chords', volumeDb: -7 });
    await page.waitForFunction(() => lastState.trackList.find(t => t.name === 'Chords').volumeDb === -7, null, { timeout: 10000 });
    await page.waitForTimeout(500);
    out.loadsAfterFader = loads;
    await cmd('removePlugin', { plugin: id });
    await has('Hall \u00b7 ', false);
    out.goneTarget = await page.$eval(row + ' .autosel', x => x.selectedOptions[0].textContent);
    await page.keyboard.press('Control+z');
    await has('Hall \u00b7 ');
    out.backTarget = await page.$eval(row + ' .autosel', x => x.selectedOptions[0].textContent);
    await cmd('removePlugin', { plugin: id });
    await has('Hall \u00b7 ', false);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
