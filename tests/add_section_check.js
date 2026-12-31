// + Section and the search command "New section" (add_section_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) with the test project add-section open
// (Verse, Chorus): + Section with Verse selected puts one after it, Undo in
// the status line takes it back, without a selection it goes to the end and
// is scrolled into view; "new section" and "add section" in the search have
// the command as the first hit, Enter adds one. At both sizes both buttons of
// the row are whole and clickable.
//   node tests/add_section_check.js --port <port> [--shots <dir>]
// Output: one JSON line {desktop, phone, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port');
const shots = arg('shots');

const run = async (browser, viewport, name, out) => {
  const page = await browser.newPage({ viewport });
  page.on('pageerror', e => out.errors.push(name + ': ' + e));
  const sent = [];
  page.on('request', rq => {
    if (!rq.url().endsWith('/command')) return;
    try { const c = JSON.parse(rq.postData()); if (c.op === 'addSection') sent.push(c); } catch (e) { /* not JSON */ }
  });
  const names = () => page.evaluate(() => lastState.sections.map(s => s.name));
  const count = (n) => page.waitForFunction(n => lastState.sections.length === n
    && document.querySelectorAll('#linearSections .section').length === n, n, { timeout: 10000 });
  const res = {};
  await page.goto(`http://127.0.0.1:${port}/ui`);
  await page.waitForSelector('#linearSections .section[data-name="Chorus"]', { timeout: 30000 });
  await page.waitForTimeout(800);

  res.counter = await page.textContent('#curState');

  // Whole and clickable: every corner region of the button hits the button
  res.buttons = await page.evaluate(() => ['#secAddBtn', '#subsecBtn'].map(sel => {
    const b = document.querySelector(sel), r = b.getBoundingClientRect(), l = b.closest('.ltlabel').getBoundingClientRect();
    const hit = [[3, r.height / 2], [r.width - 3, r.height / 2], [r.width / 2, 2], [r.width / 2, r.height - 2]]
      .every(([x, y]) => { const t = document.elementFromPoint(r.left + x, r.top + y); return !!t && b.contains(t); });
    return { h: Math.round(r.height), inside: r.left >= l.left && r.right <= l.right, whole: b.scrollWidth <= b.clientWidth + 1, hit };
  }));
  if (shots) await page.screenshot({ path: `${shots}/add-section-${name}.png` });

  await page.evaluate(() => { selectedSection = 'Verse'; renderLinear(lastState); });
  await page.click('#secAddBtn');
  await count(3);
  res.after = { names: await names(), cmd: sent.pop() };
  await page.waitForSelector('#status button', { timeout: 5000 });
  res.status = await page.evaluate(() => document.querySelector('#status .msg').textContent);
  if (shots) await page.screenshot({ path: `${shots}/add-section-added-${name}.png` });
  await page.click('#status button');
  await count(2);
  res.undone = await names();

  await page.evaluate(() => { selectedSection = ''; renderLinear(lastState); });
  await page.click('#secAddBtn');
  await count(3);
  await page.waitForTimeout(500);
  res.end = { names: await names(), cmd: sent.pop() };
  res.inView = await page.evaluate(() => {
    const all = document.querySelectorAll('#linearSections .section');
    const r = all[all.length - 1].getBoundingClientRect(), s = document.querySelector('#linearScroll').getBoundingClientRect();
    return r.left < s.right - 20 && r.right > s.left + 20;
  });

  res.search = {};
  let n = 3;
  for (const words of ['new section', 'add section']) {
    await page.evaluate(() => openPalette('all'));
    await page.fill('#paletteInput', words);
    await page.waitForFunction(() => /\d+ hits/.test(document.querySelector('#paletteFoot').textContent), null, { timeout: 20000 });
    const first = await page.evaluate(() => { const h = document.querySelector('#paletteList .phit');
      return [h.dataset.kind, h.querySelector('.ptitle').textContent, h.classList.contains('active')]; });
    if (shots) await page.screenshot({ path: `${shots}/add-section-search-${words.split(' ')[0]}-${name}.png` });
    await page.press('#paletteInput', 'Enter');
    await count(++n);
    res.search[words] = { first, cmd: sent.pop() };
  }
  // Opened again while it still closes (30 ms after): the search shows, and closing it again closes it
  res.reopened = await page.evaluate(async () => {
    const wait = (ms) => new Promise(r => setTimeout(r, ms)), shows = () => document.querySelector('#paletteInput').checkVisibility();
    openPalette('all'); await wait(600); closePalette(); await wait(30); openPalette('all'); await wait(800);
    const open = shows();
    closePalette(); await wait(600); openPalette('all'); await wait(600); closePalette(); await wait(30); openPalette('all'); closePalette(); await wait(800);
    return { open, closed: !shows() };
  });
  await page.close();
  return res;
};

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    out.desktop = await run(browser, { width: 1366, height: 768 }, 'desktop', out);
    // back to Verse and Chorus for the phone
    const page = await browser.newPage();
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => lastState && lastState.ok, null, { timeout: 30000 });
    await page.evaluate(async () => { for (const s of lastState.sections) if (!['Verse', 'Chorus'].includes(s.name)) await api('deleteSection', { name: s.name }); });
    await page.close();
    out.phone = await run(browser, { width: 390, height: 844 }, 'phone', out);
  } catch (e) {
    out.errors.push(String(e).split('\n').slice(0, 3).join(' '));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
