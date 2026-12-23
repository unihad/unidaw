// Swap, gain and mute of one drum sample in the sampler card (sampler_gaps_flow
// in run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) with the test project sampler-kit open:
// clicks Kit in the chain of Drums, searches "kick deep", puts the hit on key
// 36 with +, sets -60 dB under ⚙ and clicks M in the row.
//   node tests/sampler_kit_check.js --port <port> [--shots <dir>]
// Output: one JSON line {swap, gain, mute, rows, muted, shots, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots', '');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], shots: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      try { sent.push(JSON.parse(rq.postData() || '{}')); } catch (e) {}
    });
    // the next setSamples sent after a click, with its answer
    const nextSet = async (k) => {
      for (const t0 = Date.now(); Date.now() - t0 < 15000 && !sent.slice(k).some(s => s.op === 'setSamples'); ) await page.waitForTimeout(100);
      await page.waitForTimeout(600);
      return sent.slice(k).filter(s => s.op === 'setSamples');
    };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);
    const slot = '.chain[data-name="Drums"] .slot[data-name="Kit"] .sname';
    if (!(await page.locator(slot).first().isVisible().catch(() => false)))
      await page.locator('.docktab[data-tab="routing"]').first().click();
    await page.locator(slot).first().click();
    await page.waitForSelector('#sampleQuery', { timeout: 10000 });

    // Swap: search, key 36, + on the hit = one setSamples update with the file
    await page.fill('#sampleQuery', 'kick deep');
    await page.keyboard.press('Enter');
    const hit = page.locator('.samplerow:not([data-name])').filter({ hasText: '035 kick deep' }).first();
    await hit.waitFor({ timeout: 15000 });
    await page.fill('#sampleQuery ~ input[type="number"]', '36');
    let k = sent.length;
    await hit.locator('button', { hasText: '+' }).click();
    out.swap = await nextSet(k);
    const row = '.samplerow[data-name="035 kick deep"]';
    await page.waitForSelector(row, { timeout: 10000 });

    // Gain under ⚙
    await page.locator(row + ' button[title^="Gain"]').click();
    const gin = '.sampleopts[data-name="035 kick deep"] input[name="gainDb"]';
    await page.waitForSelector(gin, { timeout: 5000 });
    k = sent.length;
    await page.fill(gin, '-60');
    await page.keyboard.press('Enter');
    out.gain = await nextSet(k);

    // Mute
    k = sent.length;
    await page.locator(row + ' .smute').click();
    out.mute = await nextSet(k);
    await page.waitForSelector(row + '.muted', { timeout: 5000 }).catch(() => {});
    out.rows = await page.evaluate(() => [...document.querySelectorAll('.samplerow[data-name]')].map(r => r.dataset.name));
    out.muted = await page.evaluate((r) => !!document.querySelector(r + '.muted .smute.on'), row);
    out.tags = await page.evaluate((r) => (document.querySelector(r + ' .sopts') || {}).textContent || '', row);

    if (shots) {
      await page.locator(row).scrollIntoViewIfNeeded();
      const a = shots + '/agent-daw-sampler-kit-desktop.png';
      await page.screenshot({ path: a });
      out.shots.push(a);
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(800);
      await page.locator(row).scrollIntoViewIfNeeded().catch(() => {});
      const b = shots + '/agent-daw-sampler-kit-phone.png';
      await page.screenshot({ path: b });
      out.shots.push(b);
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
