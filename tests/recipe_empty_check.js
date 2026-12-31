// Recipes tab with an empty catalog (recipe_empty_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), shows the Recipes tab and reads its line and hint. With --save:
// follows the hint — Save…, a goal, Save recipe — and reads the tab again.
// With --from <track>: the current node added no plugin (a fader move) — selects
// that track, Save… is refused and points at From, the track chosen there saves.
// With --shots <dir>: screenshot of the empty tab.
//   node tests/recipe_empty_check.js --port <port> --size <w>x<h> [--save | --from <track>] [--shots <dir>]
// Output: one JSON line {info, hint, visible, noHits, after: {info, list}, from: {status, focus, open, visible, saved}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const [width, height] = arg('size').split('x').map(Number);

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
    await page.evaluate(() => showComponent('recipes'));
    if (arg('from')) {
      const status = () => page.evaluate(() => document.querySelector('#status').textContent);
      await page.click(`.ltrow[data-name="${arg('from')}"] .ltname`);
      await page.keyboard.press('Escape');
      await page.click('#recipeSaveBtn');
      await page.fill('#swatchPop input[placeholder^="One sentence"]', 'A plain synth');
      await page.click('#swatchPop button.primary');
      await page.waitForFunction(() => { const t = document.querySelector('#status').textContent; return t && !/saving the recipe/.test(t); }, null, { timeout: 15000 });
      const from = page.locator('#swatchPop select').nth(1);
      out.from = { status: await status(), open: await page.locator('#swatchPop').count() };
      out.from.focus = await from.evaluate(e => e === document.activeElement && [...e.options].some(o => o.value === 'track'));
      const b = await from.boundingBox();
      out.from.visible = b.x >= 0 && b.y >= 0 && b.x + b.width <= width && b.y + b.height <= height;
      if (arg('shots')) await page.screenshot({ path: arg('shots') + '/recipe-from-' + arg('size') + '.png' });
      await from.selectOption('track');
      await page.click('#swatchPop button.primary');
      await page.waitForSelector('#swatchPop', { state: 'detached', timeout: 15000 });
      out.from.saved = await status();
      return;
    }
    const hint = page.locator('#recipeList > .dim');
    await hint.waitFor({ timeout: 10000 });
    out.info = await page.innerText('#recipeInfo');
    out.hint = await hint.innerText();
    await hint.scrollIntoViewIfNeeded();
    const b = await hint.boundingBox();
    out.visible = b.x >= 0 && b.y >= 0 && b.x + b.width <= width && b.y + b.height <= height;
    if (arg('shots')) await page.screenshot({ path: arg('shots') + '/recipes-empty-' + arg('size') + '.png' });
    // words that find nothing: the way back, then the empty catalog again
    await page.fill('#recipeQuery', 'nosuchrecipe');
    await page.waitForFunction(() => /matches/.test(document.querySelector('#recipeList').textContent), null, { timeout: 10000 });
    out.noHits = await hint.innerText();
    await page.fill('#recipeQuery', '');
    await page.waitForFunction((t) => document.querySelector('#recipeList').textContent === t, out.hint, { timeout: 10000 });
    if (args.includes('--save')) {
      await page.click('#recipeSaveBtn');
      await page.fill('#swatchPop input[placeholder^="One sentence"]', 'A plain synth');
      await page.click('#swatchPop button.primary');
      await page.waitForSelector('#recipeList .rrow', { timeout: 15000 });
      out.after = { info: await page.innerText('#recipeInfo'), list: await page.innerText('#recipeList') };
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();
