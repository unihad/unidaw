// Clip popover without the plugin scan (clip_popover_scan_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), opens the Clip settings of an audio clip in the Audio editor
// (double-click, "Clip settings" — they hold the live clip plugins), then the
// ± popover in the timeline ("Clip name"), sets "Copy at s" and presses Enter
// (Apply). The first listPlugins after a start scans every plugin for
// seconds, and the ops of Apply queue behind it — so opening the popovers and
// Apply must send no listPlugins. Only the focus on "+ effect" loads the
// catalogue, for both lists: "+ effect" and "+ ARA editor" are filled in either
// order after a fresh page.
//   node tests/clip_popover_check.js --port <port> --track <index> --clip <name> --copy <seconds>
// Output: one JSON line {opsOpen, opsApply, dup, placeholder, opsFocus, effects, araSecond, opsAraFirst, araFirst, effectsSecond, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const track = +arg('track');
const clip = arg('clip');
const copy = arg('copy');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState'];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body);
    });
    const answers = {};
    page.on('response', async rs => {
      if (!rs.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rs.request().postData() || '{}'); } catch (e) {}
      try { answers[body.op] = await rs.json(); } catch (e) {}
    });
    const waitAnswer = async (op, ms = 30000) => {
      for (const t0 = Date.now(); Date.now() - t0 < ms && !answers[op]; ) await page.waitForTimeout(100);
      return answers[op];
    };
    const ops = (k) => sent.slice(k).map(s => s.op);
    const options = (sel) => page.evaluate(q => [...document.querySelector(q).options].map(o => o.textContent), sel);
    const ready = async () => {
      await page.waitForFunction(() => typeof tree !== 'undefined' && tree && document.querySelector('#linearTracks .ltrow[data-track]'),
                                 null, { timeout: 30000 });
      await page.waitForTimeout(800);
    };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await ready();

    const row = '#linearTracks .ltrow:is([data-track="' + track + '"], [data-lane="' + track + '"])';   // a single lane sits in its track's row
    // Clip settings: double-click the clip (Audio editor), then "Clip settings"
    const settings = async () => {
      if (!await page.evaluate(() => !!document.querySelector('#aeView .aeclip'))) {
        const c = await page.locator(row + ' .clip[data-name="' + clip + '"]').first().boundingBox();
        await page.mouse.dblclick(c.x + c.width / 3, c.y + 6);
        await page.waitForSelector('#aeView .aeclip', { timeout: 10000 });
      }
      await page.click('#aeProps');
      await page.waitForSelector('#clipChainAdd', { timeout: 5000 });
    };
    let k = sent.length;
    await settings();
    await page.waitForTimeout(500);
    out.opsOpen = ops(k);
    out.placeholder = await page.evaluate(() => document.querySelector('#clipChainAdd').options[0].textContent);
    await page.keyboard.press('Escape');
    await page.waitForTimeout(300);

    // ± popover of the clip: select it, then the button "Clip name"
    k = sent.length;
    await page.evaluate(([t, n]) => { selectedClip = { track: t, name: n }; renderLinear(lastState); }, [track, clip]);
    await page.waitForTimeout(300);
    await page.locator(row + ' .clip.sel .clbtns button[title^="Clip name"], '
                       + row + ' .clip.sel + .clbtns.beside button[title^="Clip name"]').first().click();
    await page.waitForSelector('#clipNameIn', { timeout: 5000 });
    await page.waitForTimeout(500);
    out.opsOpen = out.opsOpen.concat(ops(k));

    // Apply: copy at <copy> s
    k = sent.length;
    const field = page.locator('#swatchPop > span', { hasText: /^Copy at s$/ }).locator('xpath=following-sibling::*[1]');
    await field.fill(copy, { timeout: 3000 });
    await page.keyboard.press('Enter');
    out.dup = await waitAnswer('duplicateClip');
    await page.waitForTimeout(300);
    out.opsApply = ops(k);

    // Clip settings again, focus on "+ effect": now the catalogue loads
    k = sent.length;
    await settings();
    await page.focus('#clipChainAdd');
    await waitAnswer('listPlugins', 60000);
    await page.waitForTimeout(300);
    out.opsFocus = ops(k);
    out.effects = await options('#clipChainAdd');
    // … and the ARA list next to it is filled from the same catalogue
    await page.focus('#clipAraAdd');
    await page.waitForTimeout(300);
    out.araSecond = await options('#clipAraAdd');
    out.opsFocus = ops(k);

    // The other order on a fresh page: ARA editor first, then effect
    await page.reload();
    await ready();
    delete answers.listPlugins;
    k = sent.length;
    await settings();
    await page.focus('#clipAraAdd');
    await waitAnswer('listPlugins', 60000);
    await page.waitForTimeout(300);
    out.araFirst = await options('#clipAraAdd');
    await page.focus('#clipChainAdd');
    await page.waitForTimeout(300);
    out.effectsSecond = await options('#clipChainAdd');
    out.opsAraFirst = ops(k);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
