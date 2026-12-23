// Projects in the global search (project_search_flow in run_tests.py). Opens
// the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "project-search" open — its second song
// "Sunset demo" is open next to it. Ctrl+K, chip Projects, "sunset": the hit
// shows folder, last change and "open" with the buttons Open and Use as
// reference; Use as reference sends addReference {fromProject} and shows the
// reference; Enter on the hit switches to the song; on a phone the hit and
// its buttons fit the screen.
//   node tests/project_search_check.js --port <port> --dir <test project dir> [--shots <dir>]
// Output: one JSON line {steps: {...}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const dir = arg('dir');
const shots = arg('shots');
const sunset = dir + '/Sunset demo';

(async () => {
  const browser = await chromium.launch();
  const out = { steps: {}, errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (['addReference', 'switchProject', 'treeOpen', 'treeSeed', 'findProjects'].includes(body.op)) sent.push(body);
    });
    const status = () => page.evaluate(() => document.querySelector('#status .msg').textContent);
    const hitSel = '#paletteList .phit[data-kind="project"][data-title="Sunset demo"]';

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.ltrow[data-name="Chords"]', { timeout: 30000 });
    await page.waitForTimeout(800);

    // Search with the chip Projects; returns what the hit row shows
    const find = async () => {
      await page.keyboard.press('Control+k');
      await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
      await page.click('#paletteScopes button[data-scope="project"]');
      await page.fill('#paletteInput', '');
      await page.keyboard.type('sunset');
      await page.waitForSelector(hitSel, { timeout: 15000 });
      await page.waitForTimeout(250);
      return page.evaluate(s => {
        const row = document.querySelector(s);
        const r = row.getBoundingClientRect();
        const btn = (c) => { const b = row.querySelector(c); if (!b) return null; const x = b.getBoundingClientRect();
                             return { text: b.textContent, inside: x.left >= 0 && x.right <= innerWidth && x.width > 0, height: x.height }; };
        return { groups: [...document.querySelectorAll('#paletteList .pgroup')].map(g => g.textContent),
                 detail: row.querySelector('.dim').textContent, open: btn('.pprojopen'), ref: btn('.pprojref'),
                 rowInside: r.left >= 0 && r.right <= innerWidth, hits: document.querySelectorAll('#paletteList .phit[data-kind="project"]').length };
      }, hitSel);
    };

    // 1. The hit with folder, last change and "open"; Use as reference renders its mix
    out.steps.hit = await find();
    if (shots) await page.screenshot({ path: shots + '/desktop.png' });
    let k = sent.length;
    await page.click(hitSel + ' .pprojref');
    await page.waitForFunction(() => /^reference /.test(document.querySelector('#status .msg').textContent), null, { timeout: 60000 })
      .catch(() => {});
    out.steps.reference = { ops: sent.slice(k).filter(o => o.op !== 'findProjects'), status: await status(),
                            paletteOpen: await page.evaluate(() => !!document.querySelector('#paletteDlg').open),
                            shown: await page.evaluate(() => { const e = refEntry(); return e ? e.name : null; }),
                            strip: await page.evaluate(() => { const s = document.querySelector('#refStrip'); return !!s && s.offsetParent !== null; }) };

    // 2. Enter on the hit opens it: the song is open already, so it is switched to
    await find();
    k = sent.length;
    await page.keyboard.press('Enter');
    await page.waitForSelector('.ltrow[data-name="Bass"]', { timeout: 30000 }).catch(() => {});
    out.steps.open = { ops: sent.slice(k).filter(o => o.op !== 'findProjects'), status: await status(),
                       bass: await page.evaluate(() => !!document.querySelector('.ltrow[data-name="Bass"]')),
                       project: await page.evaluate(() => tree && tree.projectDir) };

    // 3. Phone: the hit and its two buttons inside the screen
    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(500);
    await page.evaluate(() => openPalette('project'));
    await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
    await page.fill('#paletteInput', '');
    await page.keyboard.type('sunset');
    await page.waitForSelector(hitSel, { timeout: 15000 });
    await page.waitForTimeout(250);
    out.steps.phone = await page.evaluate(s => {
      const row = document.querySelector(s);
      const inside = (el) => { const x = el.getBoundingClientRect(); return x.width > 0 && x.left >= 0 && x.right <= innerWidth; };
      return { row: inside(row), open: inside(row.querySelector('.pprojopen')), ref: inside(row.querySelector('.pprojref')),
               height: row.querySelector('.pprojref').getBoundingClientRect().height };
    }, hitSel);
    if (shots) await page.screenshot({ path: shots + '/phone.png' });
    await page.keyboard.press('Escape');
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
