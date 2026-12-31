// The controller picture of a guide step (guide_device_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) while a guide runs whose first step has a device (Push 2, two
// controls) and whose second has none, reads the picture, clicks Next and
// reads it again.
//   node tests/guide_device_check.js --port <port> [--shot <png>]
// Output: one JSON line {first: {shown, lit, caption, wide, width}, second: {...}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');

const read = page => page.evaluate(() => {
  const pic = document.querySelector('#guideDevice');
  const cap = document.querySelector('#guideDeviceCap');
  return {
    shown: pic.getClientRects().length > 0,
    lit: [...pic.querySelectorAll('.ctl.on')].map(el => el.dataset.ctl),
    caption: cap.getClientRects().length > 0 ? cap.textContent : '',
    wide: document.querySelector('#guideBox').classList.contains('wide'),
    width: Math.round(pic.getBoundingClientRect().width),
    text: document.querySelector('#guideText').textContent,
  };
});

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => document.querySelector('#guideBox').style.display !== 'none', null, { timeout: 30000 });
    await page.waitForTimeout(300);
    out.first = await read(page);
    if (shot) await page.locator('#guideBox').screenshot({ path: shot });
    await page.click('#guideNextBtn');
    await page.waitForFunction(() => document.querySelector('#guideStep').textContent.startsWith('step 2'), null, { timeout: 10000 });
    out.second = await read(page);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
