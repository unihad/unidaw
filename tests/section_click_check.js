// A click on a section selects it, also zoomed out (section_click_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) with the sections "Section 1", "B" and
// "Long section name" of 4 bars each. At every zoom step from the default one
// outwards the pointer comes from outside and clicks into the middle of each
// section: selected, no popover, no op but loop range and play cursor; the buttons show
// only then. Clicked again: deselected, buttons gone, though the section has
// the focus. A double-click into the middle renames. The tempo tag opens its
// popover at once in a wide section, in a narrow one after the selection.
//   node tests/section_click_check.js --port <port> [--shots <dir>]
// Output: one JSON line {desktop, phone, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port');
const shots = arg('shots');
const NAMES = ['Section 1', 'B', 'Long section name'];
const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState'];

const run = async (browser, viewport, size, out) => {
  const page = await browser.newPage({ viewport });
  page.setDefaultTimeout(10000);
  page.on('pageerror', e => out.errors.push(size + ': ' + e));
  const sent = [];
  page.on('request', rq => {
    if (!rq.url().endsWith('/command')) return;
    try { const c = JSON.parse(rq.postData()); if (!POLL.includes(c.op)) sent.push(c.op); } catch (e) { /* not JSON */ }
  });
  await page.goto(`http://127.0.0.1:${port}/ui`);
  await page.waitForSelector('#linearSections .section[data-name="B"]', { timeout: 30000 });
  await page.waitForTimeout(800);

  // The middle of a section or of its tag, scrolled into view
  const middle = (name, inner) => page.evaluate(([name, inner]) => {
    const el = document.querySelector(`#linearSections .section[data-name="${name}"]`), sc = document.querySelector('#linearScroll');
    const head = document.querySelector('#secRow .ltlabel').getBoundingClientRect().right;
    const mid = () => { const r = (inner ? el.querySelector(inner) : el).getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; };
    sc.scrollLeft += mid().x - (head + sc.getBoundingClientRect().right) / 2;
    return { ...mid(), w: Math.round(el.getBoundingClientRect().width) };
  }, [name, inner]);
  const away = async () => { await page.mouse.move(viewport.width - 3, viewport.height - 3); await page.waitForTimeout(200); };
  const look = (name) => page.evaluate(name => {
    const el = document.querySelector(`#linearSections .section[data-name="${name}"]`);
    return { selected: selectedSection, pop: !!document.querySelector('#swatchPop'),
             buttons: [...document.querySelectorAll('#linearSections .secbtns')].filter(b => b.getBoundingClientRect().width > 0)
               .map(b => b.closest('.section').dataset.name), focus: document.activeElement === el };
  }, name);
  const clear = async () => { await page.keyboard.press('Escape'); await page.evaluate(() => { closeSwatches(); selectedSection = ''; renderLinear(lastState); }); };

  const res = { clicks: [] };
  for (let z = 0; z <= 6; z++) {
    if (z) { await page.evaluate(() => zoomBy(1 / 1.4)); await page.waitForTimeout(300); }
    for (const name of NAMES) {
      await clear();
      await away();
      const p = await middle(name);
      const k = sent.length;
      await page.mouse.move(p.x - 5, p.y);
      await page.mouse.move(p.x, p.y);
      await page.waitForTimeout(200);
      const hover = (await look(name)).buttons;
      await page.mouse.click(p.x, p.y);
      await page.waitForTimeout(450);
      res.clicks.push({ z, name, w: p.w, hover, ...await look(name), ops: sent.slice(k).filter(o => !['loop', 'playCursor'].includes(o)) });
    }
    if (shots && (z === 2 || z === 4)) await page.screenshot({ path: `${shots}/section-click-z${z}-${size}.png` });
  }

  // Default zoom again: a second click into the middle, right of the buttons, takes the selection back
  await page.evaluate(() => { pps = 60; renderLinear(lastState); });
  await clear();
  const right = await middle('B');
  await page.mouse.click(right.x, right.y);
  await page.waitForTimeout(450);
  res.wideOn = await look('B');
  await page.mouse.click(right.x, right.y);
  await page.waitForTimeout(450);
  res.wideOff = await look('B');

  // Tempo tag of the wide section: one click
  await away();
  let t = await middle('B', '.sectempo');
  await page.mouse.click(t.x, t.y);
  await page.waitForTimeout(450);
  res.tagWide = { ...await look('B'), tempo: await page.locator('.tempopop').count() };
  await clear();

  // … of a narrow one (about 175 px): selects first, then opens
  await page.evaluate(() => { pps = 60 / 1.4 ** 3; renderLinear(lastState); });
  res.tagNarrow = [];
  for (let i = 0; i < 2; i++) {
    t = await middle('Section 1', '.sectempo');
    await page.mouse.click(t.x, t.y);
    await page.waitForTimeout(450);
    res.tagNarrow.push({ selected: (await look('Section 1')).selected, tempo: await page.locator('.tempopop').count() });
  }
  await clear();

  // Double-click into the middle of the narrow one: rename field, no popover
  await away();
  const p = await middle('Section 1');
  await page.mouse.dblclick(p.x, p.y);
  await page.waitForTimeout(450);
  res.rename = { field: await page.locator('.section .secname input').count(), pop: (await look('Section 1')).pop };
  await page.keyboard.press('Escape');
  await page.waitForTimeout(200);
  await page.close();
  return res;
};

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  for (const [size, viewport] of [['desktop', { width: 1366, height: 768 }], ['phone', { width: 390, height: 844 }]]) {
    try { out[size] = await run(browser, viewport, size, out); } catch (e) { out.errors.push(size + ': ' + e); }
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
