// Floating popovers, menus, dialogs and the plugin card (popover_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH); the test project "floating-popovers" is
// open. At 1366×768: every kind opens fully inside the window with a head;
// the tempo popover follows a drag by its head, stops at the window edge,
// opens at the remembered spot again (also after a reload) and goes back to
// its control with a double click; Export at a low window scrolls with the
// head on top; the Layout menu moves and stays open; the card of a module
// floats, survives a redraw and docks back; the About dialog moves by its
// title and opens there again; Reset layout forgets the spots; phone size.
//   node tests/popover_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;
const W = 1366, H = 768;
const TEMPO = '.section[data-name="Section 1"] .sectempo';

const rectOf = (page, sel) => page.evaluate((s) => {
  const e = document.querySelector(s);
  if (!e || !e.offsetWidth) return null;
  const r = e.getBoundingClientRect();
  return { x: Math.round(r.left), y: Math.round(r.top), r: Math.round(r.right), b: Math.round(r.bottom), w: Math.round(r.width), h: Math.round(r.height) };
}, sel);
const inside = (r, w, h) => !!r && r.x >= 0 && r.y >= 0 && r.r <= w && r.b <= h;
const spots = page => page.evaluate(() => JSON.parse(localStorage.getItem('unidaw.view')).windows[0].popovers || {});
async function drag (page, from, to) {
  await page.mouse.move(from.x, from.y);
  await page.mouse.down();
  await page.mouse.move(from.x + 6, from.y + 3, { steps: 2 });
  await page.mouse.move(to.x, to.y, { steps: 10 });
  await page.mouse.up();
  await page.waitForTimeout(200);
}
const headAt = async (page, sel) => { const r = await rectOf(page, sel + ' .pophead'); return r && { x: r.x + 12, y: r.y + r.h / 2 }; };
const shot = async (page, name) => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
const aboutRect = page => page.evaluate(() => {
  const p = document.querySelector('#aboutDlg').shadowRoot.querySelector('[part~="dialog"]');
  const r = p.getBoundingClientRect();
  return { x: Math.round(r.left), y: Math.round(r.top), r: Math.round(r.right), b: Math.round(r.bottom), w: Math.round(r.width), h: Math.round(r.height) };
});

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const newPage = async (viewport) => {
    const ctx = await browser.newContext({ viewport });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    return page;
  };
  const open = async (page) => {
    await page.goto(url);
    await page.waitForSelector(TEMPO, { timeout: 30000 });
    await page.waitForTimeout(600);
  };
  try {
    let page = await newPage({ width: W, height: H });
    await open(page);

    // 1 Tempo popover: at its tag, head with title and ×
    const tag = await rectOf(page, TEMPO);
    await page.click(TEMPO);
    await page.waitForTimeout(200);
    let pop = await rectOf(page, '#swatchPop');
    out.tempoOpen = { inside: inside(pop, W, H), below: !!pop && pop.y >= tag.b,
      head: await page.evaluate(() => { const h = document.querySelector('#swatchPop .pophead'); return h ? h.textContent : null; }),
      first: await page.evaluate(() => document.querySelector('#swatchPop').firstElementChild.className) };

    // 2 Drag to the middle, then far past the bottom right corner
    await drag(page, await headAt(page, '#swatchPop'), { x: 683, y: 384 });
    const mid = await headAt(page, '#swatchPop');
    out.tempoMoved = !!mid && Math.abs(mid.x - 683) <= 3 && Math.abs(mid.y - 384) <= 3;
    await drag(page, await headAt(page, '#swatchPop'), { x: 1600, y: 1000 });
    pop = await rectOf(page, '#swatchPop');
    out.tempoClamped = { inside: inside(pop, W, H), right: W - pop.r, bottom: H - pop.b };
    await drag(page, await headAt(page, '#swatchPop'), { x: 500, y: 300 });
    const spot = await rectOf(page, '#swatchPop');
    out.tempoSpot = (await spots(page)).tempo || null;
    await shot(page, 'tempo-moved-desktop.png');

    // 3 Close with ×, open again: at the spot
    await page.click('#swatchPop .popx');
    await page.waitForTimeout(150);
    out.closedByX = await page.evaluate(() => !document.querySelector('#swatchPop'));
    await page.click(TEMPO);
    await page.waitForTimeout(200);
    pop = await rectOf(page, '#swatchPop');
    out.reopenDelta = pop ? Math.abs(pop.x - spot.x) + Math.abs(pop.y - spot.y) : null;

    // 4 Reload: the spot stays
    await page.reload();
    await page.waitForSelector(TEMPO, { timeout: 30000 });
    await page.waitForTimeout(500);
    await page.click(TEMPO);
    await page.waitForTimeout(200);
    pop = await rectOf(page, '#swatchPop');
    out.reloadDelta = pop ? Math.abs(pop.x - spot.x) + Math.abs(pop.y - spot.y) : null;

    // 5 Double click on the head: back below the tag, spot forgotten
    const hd = await headAt(page, '#swatchPop');
    await page.mouse.dblclick(hd.x, hd.y);
    await page.waitForTimeout(200);
    pop = await rectOf(page, '#swatchPop');
    const tag2 = await rectOf(page, TEMPO);
    out.backAtTag = !!pop && pop.y >= tag2.b && pop.y - tag2.b <= 10 && Math.abs(pop.x - Math.max(8, tag2.x)) <= 3;
    out.spotForgotten = !('tempo' in await spots(page));
    await page.keyboard.press('Escape');
    await page.evaluate(() => closeSwatches());

    // 6 Every kind at 1366×768: inside the window, with a head
    const kinds = {
      colour: () => document.querySelector('.section[data-name="Section 1"] .secbtn').click(),
      clip: () => document.querySelector('.clip[data-name="Chords"] .cprops').click(),
      instrument: () => document.querySelector('#addMidiBtn').click(),
      audio: () => document.querySelector('#audioBtn').click(),
      export: () => document.querySelector('#renderBtn').click(),
      recipe: () => document.querySelector('#recipeSaveBtn').click(),
    };
    out.kinds = {};
    out.openMs = {};
    for (const [k, fn] of Object.entries(kinds)) {
      await page.evaluate(() => closeSwatches());
      const t0 = Date.now();
      try { await page.evaluate(fn); } catch (e) { out.kinds[k] = 'open: ' + String(e).split('\n')[0]; continue; }
      try { await page.waitForSelector(`#swatchPop[data-pop="${k}"]`, { timeout: 20000 }); } catch (e) {}
      // The instrument popover opens at once with "scanning plugins …" and
      // fills its list after listPlugins. The first listPlugins of a fresh
      // instance scans all plugins (10-13 s, more under load; without the
      // sandbox on the message thread, where every later op such as
      // audioSettings of the next popover waits behind it). Wait for the
      // list, so the next kind measures its own popover, not the scan.
      if (k === 'instrument')
        try { await page.waitForSelector('#swatchPop .instrlist button:not([disabled])', { timeout: 180000 }); } catch (e) {}
      out.openMs[k] = Date.now() - t0;
      await page.waitForTimeout(200);
      const r = await rectOf(page, '#swatchPop');
      const kind = await page.evaluate(() => { const p = document.querySelector('#swatchPop'); return p && p.dataset.pop; });
      const head = await page.evaluate(() => !!document.querySelector('#swatchPop > .pophead:first-child'));
      out.kinds[k] = { inside: inside(r, W, H), kind, head };
    }
    await page.evaluate(() => closeSwatches());

    // 7 Layout menu: moves by its head, stays open, opens at the spot again
    await page.click('#layoutBtn');
    await page.waitForTimeout(200);
    const m0 = await rectOf(page, '#layoutMenu');
    await drag(page, await headAt(page, '#layoutMenu'), { x: 400, y: 400 });
    const m1 = await rectOf(page, '#layoutMenu');
    out.menu = { head: await page.evaluate(() => document.querySelector('#layoutMenu .poptitle').textContent),
      moved: !!m0 && !!m1 && Math.abs(m1.x - m0.x) > 100, open: await page.evaluate(() => document.querySelector('#layoutMenu').classList.contains('open')),
      inside: inside(m1, W, H) };
    await page.mouse.click(700, 15);
    await page.evaluate(() => closeMenus());
    await page.click('#layoutBtn');
    await page.waitForTimeout(200);
    const m2 = await rectOf(page, '#layoutMenu');
    out.menu.reopenDelta = m2 ? Math.abs(m2.x - m1.x) + Math.abs(m2.y - m1.y) : null;
    await page.evaluate(() => closeMenus());
    // a menu of the reference panel dragged over the timeline stays on top
    await page.click('#refDescMenu');
    await page.waitForTimeout(200);
    await drag(page, await headAt(page, '#refDescMenu + .menu'), { x: 600, y: 200 });
    out.menuOnTop = await page.evaluate(() => {
      const m = document.querySelector('#refDescMenu + .menu'), r = m.getBoundingClientRect();
      const hit = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
      return m.classList.contains('open') && r.left < 700 && !!hit && m.contains(hit);
    });
    await shot(page, 'menu-moved-desktop.png');
    await page.evaluate(() => closeMenus());

    // 8 Plugin card: floats, survives a redraw and a reload, docks back
    await page.evaluate(() => showComponent('routing'));
    await page.waitForTimeout(300);
    await page.click('.slot[data-name="Echo"] .sname');
    await page.waitForSelector('.onecard h4', { timeout: 15000 });
    await page.waitForTimeout(300);
    out.cardDocked = await page.evaluate(() => { const c = document.querySelector('.onecard'); return !!c && !c.classList.contains('cardfloat') && document.querySelector('#routing').classList.contains('withcard'); });
    const h4 = await rectOf(page, '.onecard h4');
    await drag(page, { x: h4.x + 30, y: h4.y + h4.h / 2 }, { x: 500, y: 200 });
    let card = await rectOf(page, '.onecard');
    out.cardFloat = { float: await page.evaluate(() => document.querySelector('.onecard').classList.contains('cardfloat')),
      fixed: await page.evaluate(() => getComputedStyle(document.querySelector('.onecard')).position),
      inside: inside(card, W, H), spot: !!(await spots(page)).plugincard, dock: await page.evaluate(() => !!document.querySelector('.onecard .carddock')),
      withcard: await page.evaluate(() => document.querySelector('#routing').classList.contains('withcard')) };
    await shot(page, 'card-floating-desktop.png');
    await page.evaluate(() => renderRouting());
    await page.waitForTimeout(200);
    const card2 = await rectOf(page, '.onecard');
    out.cardRedraw = await page.evaluate(() => document.querySelector('.onecard').classList.contains('cardfloat')) && Math.abs(card2.x - card.x) + Math.abs(card2.y - card.y) <= 2;
    await page.click('.onecard .carddock');
    await page.waitForTimeout(300);
    out.cardDockedBack = await page.evaluate(() => { const c = document.querySelector('.onecard'); return !!c && !c.classList.contains('cardfloat') && document.querySelector('#routing').classList.contains('withcard'); })
      && !('plugincard' in await spots(page));

    // 9 About dialog: drag by its title, opens there again, double click centres
    await page.click('#aboutBtn');
    await page.waitForTimeout(900);
    const a0 = await aboutRect(page);
    await drag(page, { x: a0.x + 40, y: a0.y + 22 }, { x: a0.x + 40 - 250, y: a0.y + 22 - 300 });
    const a1 = await aboutRect(page);
    out.about = { moved: Math.abs(a1.x - (a0.x - 250)) <= 3, clampedTop: a1.y >= 8 && a1.y <= 12, inside: inside(a1, W, H) };
    await page.evaluate(() => { document.querySelector('#aboutDlg').open = false; });
    await page.waitForTimeout(500);
    await page.click('#aboutBtn');
    await page.waitForTimeout(900);
    const a2 = await aboutRect(page);
    out.about.reopenDelta = Math.abs(a2.x - a1.x) + Math.abs(a2.y - a1.y);
    await page.mouse.dblclick(a2.x + 40, a2.y + 22);
    await page.waitForTimeout(200);
    const a3 = await aboutRect(page);
    out.about.centred = Math.abs(a3.x - a0.x) + Math.abs(a3.y - a0.y) <= 3;
    await page.evaluate(() => { document.querySelector('#aboutDlg').open = false; });
    await page.waitForTimeout(400);

    // 10 Reset layout forgets every spot
    await page.click(TEMPO);
    await page.waitForTimeout(150);
    await drag(page, await headAt(page, '#swatchPop'), { x: 600, y: 300 });
    await page.evaluate(() => { closeSwatches(); resetLayout(); });
    await page.waitForTimeout(300);
    out.resetSpots = Object.keys(await spots(page));
    await page.context().close();

    // 11 Low window: Export scrolls, its head stays on top
    page = await newPage({ width: W, height: 320 });
    await open(page);
    await page.click('#renderBtn');
    await page.waitForTimeout(400);
    out.lowExport = await page.evaluate(() => {
      const p = document.querySelector('#swatchPop');
      const before = p.scrollHeight > p.clientHeight;
      p.scrollTop = p.scrollHeight;
      const r = p.getBoundingClientRect(), h = p.querySelector('.pophead').getBoundingClientRect();
      return { scrolls: before, scrolled: p.scrollTop > 0, overflow: getComputedStyle(p).overflowY,
        inside: r.top >= 0 && r.bottom <= window.innerHeight && r.left >= 0 && r.right <= window.innerWidth,
        headOnTop: Math.abs(h.top - r.top) <= 2 };
    });
    await shot(page, 'export-low-window.png');
    await page.context().close();

    // 12 Phone: the tempo popover fits the narrow window
    page = await newPage({ width: 390, height: 844 });
    await open(page);
    await page.evaluate(() => document.querySelector('.section[data-name="Section 1"] .sectempo').click());
    await page.waitForTimeout(300);
    out.phoneTempo = inside(await rectOf(page, '#swatchPop'), 390, 844);
    await shot(page, 'tempo-phone.png');
    await page.context().close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
