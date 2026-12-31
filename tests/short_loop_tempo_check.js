// Source BPM next to Follow tempo in the Clip settings (short_loop_tempo_flow
// in run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH), opens the clip in the Audio editor, ticks
// Follow tempo — with --bpm: types the tempo — and applies. Opened again it
// types half of --bpm on the clip that follows already.
// With --shots <dir>: screenshot of the popover and of the result.
//   node tests/short_loop_tempo_check.js --port <port> --track <index> --clip <name> --size <w>x<h> [--bpm <n>] [--shots <dir>]
// Output: one JSON line {locked: [off, on, offAgain], visible, ops, status, reopened: {follow, locked, length}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const [width, height] = arg('size').split('x').map(Number);
const track = +arg('track');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], ops: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      const b = JSON.parse(rq.postData() || '{}');
      if (['stretchClip', 'warpClip', 'setClip'].includes(b.op)) { delete b.track; delete b.name; out.ops.push(b); }
    });
    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);
    const row = '#linearTracks .ltrow:is([data-track="' + track + '"], [data-lane="' + track + '"])';
    const c = await page.locator(row + ' .clip[data-name="' + arg('clip') + '"]').first().boundingBox();
    await page.mouse.dblclick(c.x + Math.min(c.width / 3, 40), c.y + 6);
    await page.waitForSelector('#aeView .aeclip', { timeout: 10000 });
    const follow = page.locator('#swatchPop input[title^="Follow the song tempo"]');
    const locked = () => page.$eval('#clipSourceBpm', el => el.disabled);
    await page.click('#aeProps');
    await page.waitForSelector('#clipSourceBpm', { timeout: 5000 });
    out.locked = [await locked()];
    await follow.check();
    out.locked.push(await locked());
    await follow.uncheck();
    out.locked.push(await locked());
    await follow.check();
    if (arg('bpm')) await page.fill('#clipSourceBpm', arg('bpm'));
    await page.locator('#clipSourceBpm').scrollIntoViewIfNeeded();
    const b = await page.locator('#clipSourceBpm').boundingBox();
    out.visible = b.x >= 0 && b.y >= 0 && b.x + b.width <= width && b.y + b.height <= height;
    const shot = (what) => arg('shots') ? page.screenshot({ path: arg('shots') + '/source-bpm-' + arg('clip') + (arg('bpm') ? '-typed' : '') + '-' + what + '-' + arg('size') + '.png' }) : null;
    await shot('settings');
    const answer = page.waitForResponse(r => r.url().endsWith('/command') && (r.request().postData() || '').includes('"stretchClip"'), { timeout: 20000 });
    await page.locator('#swatchPop button.primary').click();
    const ok = (await (await answer).json()).ok;
    await page.waitForTimeout(800);
    out.status = await page.evaluate(() => (document.querySelector('#status .msg') || {}).textContent || '');
    await shot('applied');
    // Follows now: another tempo of the recording can still be given
    if (ok) {
      await page.click('#aeProps');
      await page.waitForSelector('#clipSourceBpm', { timeout: 5000 });
      out.reopened = { follow: await follow.isChecked(), locked: await locked() };
      if (arg('bpm')) {
        const again = page.waitForResponse(r => r.url().endsWith('/command') && (r.request().postData() || '').includes('"stretchClip"'), { timeout: 20000 });
        await page.fill('#clipSourceBpm', String(+arg('bpm') / 2));
        await page.locator('#swatchPop button.primary').click();
        out.reopened.length = (await (await again).json()).length;
      }
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
