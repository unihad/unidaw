// Follow tempo on and off in the Clip settings (follow_tempo_off_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH), opens the clip in the Audio editor and
// applies the Clip settings: Follow tempo on, off, then warp markers cleared
// and Follow tempo off in one Apply. Records the ops the page sends.
// With --shots <dir>: screenshots of the popover.
//   node tests/follow_tempo_check.js --port <port> --track <index> --clip <name> --size <w>x<h> [--shots <dir>]
// Output: one JSON line {on, off, unwarp: {before: {follow, speedLocked}, after, ops: [...], length, follow, status}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const [width, height] = arg('size').split('x').map(Number);
const track = +arg('track'), clip = arg('clip');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    let sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      const b = JSON.parse(rq.postData() || '{}');
      if (['stretchClip', 'warpClip', 'setClip', 'moveClip', 'trimClip', 'loopClip'].includes(b.op)) sent.push(b);
    });
    await page.goto(`http://127.0.0.1:${arg('port')}/ui`);
    await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                               null, { timeout: 30000 });
    await page.waitForTimeout(800);
    const row = '#linearTracks .ltrow:is([data-track="' + track + '"], [data-lane="' + track + '"])';
    const c = await page.locator(row + ' .clip[data-name="' + clip + '"]').first().boundingBox();
    await page.mouse.dblclick(c.x + Math.min(c.width / 3, 40), c.y + 6);   // the clip may reach past the phone's edge
    await page.waitForSelector('#aeView .aeclip', { timeout: 10000 });
    const now = () => page.evaluate(([t, n]) => {
      const cl = lastState.trackList.find(x => x.index === t).clips.find(x => x.name === n);
      return { length: cl.length, follow: cl.followTempo, warp: !!cl.warp };
    }, [track, clip]);
    const boxes = () => page.evaluate(() => ({ follow: document.querySelector('#clipFollow').checked,
                                               speedLocked: document.querySelector('#clipSpeed').disabled }));
    // Clip settings: set the box (and the Warp choice), Apply, wait for the new state
    const apply = async (name, follow, warp) => {
      sent = [];
      await page.click('#aeProps');
      await page.waitForSelector('#clipFollow', { timeout: 5000 });
      const r = { before: await boxes() };
      if (warp) await page.selectOption('#swatchPop select[title^="Warp:"]', warp);
      await page.locator('#clipFollow').setChecked(follow);
      r.after = await boxes();
      if (arg('shots')) await page.screenshot({ path: arg('shots') + '/follow-tempo-' + name + '-' + arg('size') + '.png' });
      await page.locator('#swatchPop button.primary').click();
      await page.waitForFunction(([t, n, f]) => {
        const cl = lastState.trackList.find(x => x.index === t).clips.find(x => x.name === n);
        return cl.followTempo === f;
      }, [track, clip, follow], { timeout: 15000 }).catch(() => {});
      await page.waitForTimeout(500);
      if (arg('shots')) await page.screenshot({ path: arg('shots') + '/follow-tempo-' + name + '-applied-' + arg('size') + '.png' });
      out[name] = Object.assign(r, await now(), {
        ops: sent.map(b => { const p = Object.assign({}, b); delete p.track; delete p.name; return p; }),
        status: await page.evaluate(() => (document.querySelector('#status .msg') || {}).textContent || '') });
    };
    await apply('on', true);
    await apply('off', false);
    await page.evaluate(([t, n]) => api('warpClip', { track: t, name: n, markers: [{ source: 0, beat: 0 }, { source: 6, beat: 10 }] }).then(() => refresh()), [track, clip]);
    await page.waitForFunction(([t, n]) => !!lastState.trackList.find(x => x.index === t).clips.find(x => x.name === n).warp, [track, clip], { timeout: 10000 });
    await page.waitForTimeout(500);
    await apply('unwarp', false, 'clear');
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
