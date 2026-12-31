// Floating panels of the layout (floating_panel_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH); the test project "floating-panel" is open. At 1366×768: the
// Mixer tab dropped onto the top bar floats Routing and Mixer as one panel
// (working copy floating [{component, x, y, w, h}] in fractions), its head
// moves it and stops at the window edge and below the top bar, its corner
// resizes it and stops at the minimum, a reload keeps spot and size, a smaller
// window keeps it inside, a drop of its head onto the tab row of an area docks
// it there at the line; every component of COMPONENTS floats; ⧉ floats and ⇲ docks;
// × closes with Undo; the last panel stays in the layout; Reset layout clears
// the floating ones; phone size keeps a panel inside.
//   node tests/floating_panel_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;
const W = 1366, H = 768;
const MIX = '.lfloat[data-tabs~="mixer"]';

const areas = page => page.evaluate(() => [...document.querySelectorAll('#layRoot .larea')].map(a => a.dataset.tabs));
const floats = page => page.evaluate(() => [...document.querySelectorAll('#layFloat .lfloat')].map(a => a.dataset.tabs));
const saved = page => page.evaluate(() => JSON.parse(localStorage.getItem('unidaw.view')).windows[0].floating);
const rectOf = (page, sel) => page.evaluate((s) => {
  const e = document.querySelector(s);
  if (!e || !e.offsetWidth) return null;
  const r = e.getBoundingClientRect();
  return { x: Math.round(r.left), y: Math.round(r.top), r: Math.round(r.right), b: Math.round(r.bottom), w: Math.round(r.width), h: Math.round(r.height) };
}, sel);
const inside = (r, w, h) => !!r && r.x >= 0 && r.y >= 0 && r.r <= w && r.b <= h;
// Drag with the mouse; returns the drop zone that lit up just before letting go
async function drag (page, from, to) {
  await page.mouse.move(from.x, from.y);
  await page.mouse.down();
  await page.mouse.move(from.x + 8, from.y + 3, { steps: 2 });
  await page.mouse.move(to.x, to.y, { steps: 12 });
  const zone = await page.evaluate(() => { const z = document.querySelector('#layZone'); return z ? z.dataset.zone : null; });
  await page.mouse.up();
  await page.waitForTimeout(250);
  return zone;
}
// a free spot in the head of the floating Mixer panel (right of its tabs)
const mixHead = async page => { const r = await rectOf(page, MIX + ' > .lhead .spacer'); return r && { x: r.x + r.w / 2, y: r.y + r.h / 2 }; };
const shot = async (page, name) => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };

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
    await page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(600);
  };
  try {
    let page = await newPage({ width: W, height: H });
    await open(page);
    out.topH = await page.evaluate(() => Math.round(document.querySelector('#topbar').getBoundingClientRect().bottom));

    // 1 Mixer tab onto the top bar = floating panel with Routing and Mixer
    const tab = await rectOf(page, '.docktab[data-tab="mixer"]');
    const sp = await rectOf(page, '#topbar > .spacer');
    out.floatZone = await drag(page, { x: tab.x + tab.w / 2, y: tab.y + tab.h / 2 }, { x: sp.x + sp.w / 2, y: sp.y + sp.h / 2 });
    await page.waitForTimeout(300);
    out.afterFloat = { areas: await areas(page), floats: await floats(page), saved: await saved(page) };
    out.mixerFloat = await page.evaluate(() => ({ view: routingView(), shown: shown('mixer'),
      inFloat: !!document.querySelector('#processStrip').closest('#layFloat .lfloat'),
      strips: [...document.querySelectorAll('#routing .mixer .mxstrip')].length,
      text: document.querySelector('#routing').textContent.includes('Keys') }));
    out.floatRect = await rectOf(page, MIX);
    out.floatStatus = await page.evaluate(() => document.querySelector('#status').textContent);
    await shot(page, 'floating-desktop.png');

    // the Routing tab in its head switches, Mixer back
    await page.click(MIX + ' .docktab[data-tab="routing"]');
    await page.waitForTimeout(200);
    out.routingTab = await page.evaluate(() => ({ view: routingView(), shown: shown('routing'), saved: JSON.parse(localStorage.getItem('unidaw.view')).windows[0].floating[0].component }));
    await page.click(MIX + ' .docktab[data-tab="mixer"]');
    await page.waitForTimeout(200);

    // 2 Move by the head
    let r0 = await rectOf(page, MIX), h0 = await mixHead(page);
    await drag(page, h0, { x: h0.x - 120, y: h0.y + 70 });
    let r1 = await rectOf(page, MIX);
    out.moveDelta = { x: r1.x - r0.x, y: r1.y - r0.y, w: r1.w - r0.w };
    const s1 = (await saved(page))[0];
    out.movedSaved = Math.abs(s1.x * W - r1.x) <= 2 && Math.abs(s1.y * H - r1.y) <= 2;
    // far past the lower right corner and past the top: stops at the window and the top bar
    h0 = await mixHead(page);
    await drag(page, h0, { x: W + 300, y: H + 300 });
    out.clampedBR = await rectOf(page, MIX);
    h0 = await mixHead(page);
    await drag(page, h0, { x: 20, y: -200 });
    out.clampedTL = await rectOf(page, MIX);

    // 3 Resize at the corner
    r0 = await rectOf(page, MIX);
    let g = await rectOf(page, MIX + ' .lfgrip');
    await drag(page, { x: g.x + 7, y: g.y + 7 }, { x: g.x + 7 + 90, y: g.y + 7 + 60 });
    r1 = await rectOf(page, MIX);
    out.resizeDelta = { w: r1.w - r0.w, h: r1.h - r0.h, x: r1.x - r0.x, y: r1.y - r0.y };
    g = await rectOf(page, MIX + ' .lfgrip');
    await drag(page, { x: g.x + 7, y: g.y + 7 }, { x: r1.x + 10, y: r1.y + 10 });
    out.minSize = await rectOf(page, MIX);
    g = await rectOf(page, MIX + ' .lfgrip');
    await drag(page, { x: g.x + 7, y: g.y + 7 }, { x: g.x + 300, y: g.y + 200 });
    const before = await rectOf(page, MIX);
    const savedBefore = await saved(page);
    await shot(page, 'floating-resized-desktop.png');

    // 4 Reload keeps spot and size
    await open(page);
    const after = await rectOf(page, MIX);
    out.reload = { floats: await floats(page), same: JSON.stringify(await saved(page)) === JSON.stringify(savedBefore),
                   delta: after ? Math.max(Math.abs(after.x - before.x), Math.abs(after.y - before.y), Math.abs(after.w - before.w), Math.abs(after.h - before.h)) : 99,
                   mixerShown: await page.evaluate(() => shown('mixer')) };

    // 5 A smaller window keeps it inside, the larger one again as saved
    await page.setViewportSize({ width: 900, height: 560 });
    await page.waitForTimeout(300);
    out.small = { rect: await rectOf(page, MIX), savedSame: JSON.stringify(await saved(page)) === JSON.stringify(savedBefore) };
    await page.setViewportSize({ width: W, height: H });
    await page.waitForTimeout(300);
    const back = await rectOf(page, MIX);
    out.smallBack = Math.max(Math.abs(back.x - before.x), Math.abs(back.y - before.y), Math.abs(back.w - before.w));

    // 6 Dock: head onto the tab row below the timeline
    const notesHead = await rectOf(page, '#layRoot .larea[data-tabs~="notes"] > .lhead');
    h0 = await mixHead(page);
    out.dockZone = await drag(page, h0, { x: notesHead.x + notesHead.w - 60, y: notesHead.y + notesHead.h / 2 });
    out.afterDock = { areas: await areas(page), floats: await floats(page), saved: await saved(page),
                      view: await page.evaluate(() => routingView()), shown: await page.evaluate(() => shown('mixer')) };

    // 7 ⧉ on Reference floats it, ⇲ docks it into the largest area
    await page.click('#layRoot .larea[data-tabs~="reference"] .lfloatbtn');
    await page.waitForTimeout(300);
    out.refFloat = { areas: await areas(page), floats: await floats(page), rect: await rectOf(page, '.lfloat[data-tabs="reference"]'),
                     shown: await page.evaluate(() => shown('reference')) };
    await page.click('.lfloat[data-tabs="reference"] .lfdock');
    await page.waitForTimeout(300);
    out.refDocked = { floats: await floats(page), inArea: await page.evaluate(() => (areaOf('reference') || {}).tabs || null) };

    // 8 × closes a floating panel, Undo brings it back
    await page.evaluate(() => resetLayout());
    await page.waitForTimeout(200);
    await page.click('#layRoot .larea[data-tabs~="analysis"] .lfloatbtn');
    await page.waitForTimeout(200);
    await page.click('.lfloat[data-tabs="analysis"] .lclose');
    await page.waitForTimeout(200);
    out.closed = { floats: await floats(page), status: await page.evaluate(() => document.querySelector('#status').textContent),
                   inLayout: await page.evaluate(() => inLayout('analysis')) };
    await page.click('#status .toastbtn');
    await page.waitForTimeout(300);
    out.closeUndo = await floats(page);

    // 9 Two floating panels: a click brings the lower one on top; both survive a reload
    await page.evaluate(() => floatComponent('video'));
    await page.waitForTimeout(200);
    const order1 = (await saved(page)).map(f => f.component);
    await page.click('.lfloat[data-tabs="analysis"] > .lhead .ltitle');
    await page.waitForTimeout(200);
    const order2 = (await saved(page)).map(f => f.component);
    await open(page);
    out.twoFloats = { order1, order2, afterReload: await floats(page),
                      zTop: await page.evaluate(() => { const e = [...document.querySelectorAll('#layFloat .lfloat')]; return e.sort((a, b) => b.style.zIndex - a.style.zIndex)[0].dataset.tabs; }) };

    // 10 Reset layout clears the floating panels, Undo brings them back
    await page.evaluate(() => resetLayout());
    await page.waitForTimeout(200);
    out.resetFloats = { floats: await floats(page), saved: await saved(page) };
    await page.click('#status .toastbtn');
    await page.waitForTimeout(300);
    out.resetUndo = await floats(page);

    // 11 Every component floats: inside the window, its root in the panel, shown
    out.each = {};
    const ids = await page.evaluate(() => Object.keys(COMPONENTS));
    for (const id of ids) {
      await page.evaluate(() => { layoutFloating = []; layout = layoutNormalize(defaultLayout()); layoutChanged(); });
      await page.evaluate((i) => floatComponent(i), id);
      await page.waitForTimeout(250);
      out.each[id] = await page.evaluate((i) => {
        const el = document.querySelector(COMPONENTS[i].root);
        const p = el && el.closest('#layFloat .lfloat');
        const r = p && p.getBoundingClientRect();
        const top = document.querySelector('#topbar').getBoundingClientRect().bottom;
        const f = JSON.parse(localStorage.getItem('unidaw.view')).windows[0].floating;
        return { panel: !!p, shown: shown(i), notInTree: !areaOf(i),
                 inside: !!r && r.left >= 0 && r.top >= top && r.right <= innerWidth && r.bottom <= innerHeight,
                 saved: f.length === 1 && f[0].component === i && ['x', 'y', 'w', 'h'].every(k => f[0][k] > 0 && f[0][k] <= 1) };
      }, id);
    }
    await shot(page, 'floating-last-desktop.png');

    // 12 The last panel stays in the layout
    await page.evaluate(() => {
      layoutFloating = [];
      layout = { tabs: ['timeline'] };
      layout = layoutNormalize(layout);
      layoutChanged();
      floatComponent('timeline');
    });
    await page.waitForTimeout(200);
    out.lastStays = { areas: await areas(page), floats: await floats(page),
                      status: await page.evaluate(() => document.querySelector('#status').textContent) };
    await page.evaluate(() => resetLayout());

    // 13 Phone size: a floating panel stays inside the window
    const phone = await newPage({ width: 390, height: 844 });
    await open(phone);
    await phone.evaluate(() => floatComponent('mixer'));
    await phone.waitForTimeout(300);
    const pr = await rectOf(phone, MIX);
    out.phone = { inside: inside(pr, 390, 844), floats: await floats(phone) };
    await shot(phone, 'floating-phone.png');
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
