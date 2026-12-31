// Clip FX without an audio effect module (clip_fx_hint_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), opens the Clip settings of an audio clip and reads the Clip FX
// choice and the hint below it. With --gain: changes the gain and clicks
// "Open Routing" in the hint. With --shots <dir>: screenshot of the popover.
//   node tests/clip_fx_hint_check.js --port <port> --track <index> --clip <name> --size <w>x<h> [--gain <dB>] [--shots <dir>]
// Output: one JSON line {options, hint, visible, popOpen, addVisible, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const [width, height] = arg('size').split('x').map(Number);
const track = +arg('track');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);
    const row = '#linearTracks .ltrow:is([data-track="' + track + '"], [data-lane="' + track + '"])';
    const c = await page.locator(row + ' .clip[data-name="' + arg('clip') + '"]').first().boundingBox();
    await page.mouse.dblclick(c.x + c.width / 3, c.y + 6);
    await page.waitForSelector('#aeView .aeclip', { timeout: 10000 });
    await page.click('#aeProps');
    await page.waitForSelector('#swatchPop[data-pop="clipcontent"]', { timeout: 5000 });
    out.options = await page.$eval('#swatchPop select[title^="Clip FX"]', el => [...el.options].map(o => o.text));
    const hint = page.locator('#clipFxHint');
    out.hint = await hint.count() ? await hint.innerText() : null;
    if (out.hint) {
      await hint.scrollIntoViewIfNeeded();
      const b = await hint.boundingBox();
      out.visible = b.x >= 0 && b.y >= 0 && b.x + b.width <= width && b.y + b.height <= height;
    }
    if (arg('shots')) await page.screenshot({ path: arg('shots') + '/clip-fx-' + (out.hint ? 'hint' : 'module') + '-' + arg('size') + '.png' });
    if (arg('gain')) {
      await page.locator('#swatchPop > span', { hasText: /^Gain dB$/ }).locator('xpath=following-sibling::*[1]').fill(arg('gain'));
      const applied = page.waitForResponse(r => r.url().endsWith('/command') && (r.request().postData() || '').includes('"setClip"'), { timeout: 10000 });
      // on the phone size by keyboard: Enter is the button, not Apply
      if (width < 900) await page.press('#clipFxRouting', 'Enter'); else await page.click('#clipFxRouting');
      await applied;
      await page.waitForTimeout(800);
      out.popOpen = await page.locator('#swatchPop').count() > 0;
      out.addVisible = await page.locator('#addPluginSel').isVisible();
      if (arg('shots')) await page.screenshot({ path: arg('shots') + '/clip-fx-routing-' + arg('size') + '.png' });
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
