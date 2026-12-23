// Subsections in the timeline (subsections_flow in run_tests.py). Opens the UI
// of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// with the test project subsections open: the Subsections row shows Verse A,
// Verse B (level 1) and Fill (level 2, one strip lower) under their section;
// a click on Fill sends loop {section: Fill}; Shift+drag in the ruler across
// two bars of the Chorus and + Sub send addSubsection; a double-click opens
// the card, Enter renames; Delete with Undo in the status line; every band a
// 24 px hit area; phone size.
//   node tests/subsections_check.js --port <port> [--shot <png>] [--phone-shot <png>]
// Output: one JSON line {bands, levels, fillBelow, fillInVerse, loopSent, added,
//   addedGeo, renamed, deleted, undone, minHeight, phoneFits, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');
const phoneShot = arg('phone-shot');

const sub = (name) => `#subsecLane .subsec[data-name="${name}"]`;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (rq.url().endsWith('/command') && rq.method() === 'POST') {
        try { sent.push(JSON.parse(rq.postData())); } catch (e) { /* not JSON */ }
      }
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector(sub('Fill'), { timeout: 30000 });
    await page.waitForTimeout(600);
    out.bands = await page.$$eval('#subsecLane .subsec', els => els.map(e => e.dataset.name).sort());
    out.levels = await page.$$eval('#subsecLane .subsec', els => Object.fromEntries(els.map(e => [e.dataset.name, +e.dataset.level])));
    const geo = await page.evaluate(() => {
      const r = (sel) => document.querySelector(sel).getBoundingClientRect();
      const f = r('#subsecLane .subsec[data-name="Fill"]'), b = r('#subsecLane .subsec[data-name="Verse B"]'), v = r('.section[data-name="Verse"]');
      return { fillBelow: f.top >= b.bottom - 1, fillInB: f.left >= b.left - 1 && f.right <= b.right + 1,
               bInVerse: b.left >= v.left - 1 && b.right <= v.right + 1,
               minHeight: Math.min(...[...document.querySelectorAll('#subsecLane .subsec')].map(e => e.getBoundingClientRect().height)) };
    });
    out.fillBelow = geo.fillBelow && geo.fillInB;
    out.fillInVerse = geo.bInVerse;
    out.minHeight = geo.minHeight;

    // A click on Fill: selected and loop {section: Fill}
    sent.length = 0;
    await page.click(sub('Fill'));
    await page.waitForFunction(() => selectedSubsection === 'Fill', null, { timeout: 3000 });
    await page.waitForTimeout(400);
    out.loopSent = sent.some(c => c.op === 'loop' && c.section === 'Fill');

    // Shift+drag in the ruler across the first two bars of the Chorus (16-20 s), + Sub
    const x = await page.evaluate(() => {
      const r = document.querySelector('#linearRuler').getBoundingClientRect();
      return { top: r.top + r.height / 2 };
    });
    const rx = async (t) => page.evaluate((t) => {
      const r = document.querySelector('#linearRuler').getBoundingClientRect();
      return r.left + t * pps;
    }, t);
    await page.keyboard.down('Shift');
    await page.mouse.move(await rx(16.02), x.top);
    await page.mouse.down();
    await page.mouse.move(await rx(18), x.top, { steps: 4 });
    await page.mouse.move(await rx(19.98), x.top, { steps: 4 });
    await page.mouse.up();
    await page.keyboard.up('Shift');
    sent.length = 0;
    await page.click('#subsecBtn');
    await page.waitForSelector(sub('Part 1'), { timeout: 5000 });
    out.added = sent.filter(c => c.op === 'addSubsection').length === 1;
    out.addedGeo = await page.evaluate(() => {
      const s = lastState.subsections.find(x => x.name === 'Part 1');
      return s && Math.abs(s.start - 16) < 0.1 && Math.abs(s.end - 20) < 0.1 && s.level === 1;
    });

    // Double-click: card, type a name, Enter
    await page.dblclick(sub('Part 1'));
    await page.waitForSelector('#subNameInput', { state: 'visible', timeout: 5000 });
    await page.fill('#subNameInput', 'Drop');
    await page.press('#subNameInput', 'Enter');
    await page.waitForSelector(sub('Drop'), { timeout: 5000 });
    out.renamed = !(await page.$(sub('Part 1')));
    if (shot) await page.screenshot({ path: shot });

    // Delete, then Undo in the status line
    await page.dblclick(sub('Drop'));
    await page.waitForSelector('#subDelBtn', { state: 'visible', timeout: 5000 });
    await page.click('#subDelBtn');
    await page.waitForFunction(() => !document.querySelector('#subsecLane .subsec[data-name="Drop"]'), null, { timeout: 5000 });
    out.deleted = true;
    await page.click('#status button');
    await page.waitForSelector(sub('Drop'), { timeout: 5000 });
    out.undone = true;

    if (phoneShot) {
      const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, deviceScaleFactor: 2 });
      phone.on('pageerror', e => out.errors.push(String(e)));
      await phone.goto(`http://127.0.0.1:${port}/ui`);
      await phone.waitForSelector(sub('Fill'), { timeout: 30000 });
      await phone.waitForTimeout(600);
      await phone.dblclick(sub('Verse A'));
      await phone.waitForSelector('#subNameInput', { state: 'visible', timeout: 5000 });
      out.phoneFits = await phone.evaluate(() => {
        const r = document.querySelector('#swatchPop').getBoundingClientRect();
        return r.left >= 0 && r.right <= innerWidth && r.bottom <= innerHeight;
      });
      await phone.screenshot({ path: phoneShot });
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
