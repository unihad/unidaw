// Arrange the components of the Flow UI (layout_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH). Mode "project" (the test project "arrange-layout" is open):
// default arrangement, drag the Mixer tab onto the right edge of the timeline,
// resize at the split handle, reload keeps it, close with Undo, fold, add from
// the Layout menu, drop a head into the middle of another area, close down to
// the timeline alone, reset; old layout keys become the working copy once;
// phone size shows only the main column. Mode "noproject": start panel in the
// area of the timeline, components that need a project say so.
//   node tests/layout_check.js --port <port> [--mode project|noproject] [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const mode = arg('mode', 'project');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

const areas = page => page.evaluate(() => [...document.querySelectorAll('#layRoot .larea')].map(a => a.dataset.tabs));
const box = async (page, sel) => {
  const b = await page.locator(sel).first().boundingBox();
  return b && { x: b.x, y: b.y, w: b.width, h: b.height, r: b.x + b.width, b: b.y + b.height, cx: b.x + b.width / 2, cy: b.y + b.height / 2 };
};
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
const shot = async (page, name) => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const newPage = async (viewport, init) => {
    const ctx = await browser.newContext({ viewport });
    if (init) await ctx.addInitScript(init);
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    return page;
  };
  try {
    if (mode === 'noproject') {
      const page = await newPage({ width: 1400, height: 900 });
      await page.goto(url);
      await page.waitForSelector('#layRoot .larea #seedPanel', { timeout: 30000 });
      await page.waitForTimeout(500);
      out.seedIn = await page.evaluate(() => document.querySelector('#seedPanel').closest('.larea').dataset.tabs);
      out.seedVisible = await page.locator('#seedPanel').isVisible();
      out.treeText = await page.evaluate(() => (document.querySelector('.larea[data-tabs="tree"] .needproj') || {}).textContent || '');
      out.referenceVisible = await page.locator('#refStrip').isVisible();
      out.analysisVisible = await page.locator('#analysis').isVisible();
      await shot(page, 'noproject-desktop.png');
      console.log(JSON.stringify(out));
      return;
    }

    // 1 Default arrangement in a fresh browser profile
    let page = await newPage({ width: 1400, height: 900 });
    await page.goto(url);
    await page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(800);
    out.defaultAreas = await areas(page);
    out.parked = await page.evaluate(() => [...document.querySelector('#parking').children].map(e => e.id));
    out.view = await page.evaluate(() => { const v = JSON.parse(localStorage.getItem('unidaw.view')); return { format: v.format, version: v.version, title: v.title, window: v.windows[0].id }; });
    await shot(page, 'default-desktop.png');

    // 2 Drag the Mixer tab onto the right edge of the timeline
    const tab = await box(page, '.docktab[data-tab="mixer"]');
    let tl = await box(page, '.larea[data-tabs~="timeline"]');
    out.dropZone = await drag(page, { x: tab.cx, y: tab.cy }, { x: tl.r - 10, y: tl.cy });
    await page.waitForTimeout(400);
    out.afterMove = await areas(page);
    tl = await box(page, '.larea[data-tabs~="timeline"]');
    let mx = await box(page, '.larea[data-tabs~="mixer"]');
    out.mixerRightOfTimeline = !!mx && mx.x >= tl.r - 3 && Math.abs(mx.y - tl.y) < 3;
    out.mixerView = await page.evaluate(() => ({ view: routingView(), shown: shown('mixer'),
      inArea: (document.querySelector('#processStrip').closest('.larea') || {}).dataset?.tabs,
      strips: [...document.querySelectorAll('#routing .mixer .mxstrip')].length,
      text: document.querySelector('#routing').textContent.includes('Keys') && document.querySelector('#routing').textContent.includes('Bass') }));
    await shot(page, 'moved-desktop.png');

    // 3 Resize at the handle between timeline and mixer
    const h = await page.evaluateHandle(() => document.querySelector('.larea[data-tabs~="mixer"]').previousElementSibling);
    const hb = await h.boundingBox();
    const w0 = mx.w;
    await drag(page, { x: hb.x + hb.width / 2, y: hb.y + 80 }, { x: hb.x + hb.width / 2 - 60, y: hb.y + 80 });
    mx = await box(page, '.larea[data-tabs~="mixer"]');
    out.resizeDelta = Math.round(mx.w - w0);
    // a handle stops at the minimum of the timeline (320 px)
    const hb2 = await (await page.evaluateHandle(() => document.querySelector('.larea[data-tabs~="mixer"]').previousElementSibling)).boundingBox();
    await drag(page, { x: hb2.x, y: hb2.y + 80 }, { x: 5, y: hb2.y + 80 });
    out.timelineMinW = Math.round((await box(page, '.larea[data-tabs~="timeline"]')).w);
    await drag(page, { x: (await box(page, '.larea[data-tabs~="mixer"]')).x, y: hb2.y + 80 }, { x: hb.x - 60, y: hb2.y + 80 });
    mx = await box(page, '.larea[data-tabs~="mixer"]');

    // 4 Reload keeps the arrangement
    await page.reload();
    await page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(500);
    out.afterReload = await areas(page);
    const mx2 = await box(page, '.larea[data-tabs~="mixer"]');
    out.reloadWidthDelta = mx2 ? Math.round(Math.abs(mx2.w - mx.w)) : null;

    // 5 Close the mixer, Undo in the status line brings it back
    await page.click('.docktab[data-tab="mixer"] .lclose');
    await page.waitForTimeout(250);
    out.closedAreas = await areas(page);
    out.closedStatus = await page.evaluate(() => document.querySelector('#status .msg').textContent);
    out.mixerParked = await page.evaluate(() => !inLayout('mixer') && shown('routing'));
    await page.click('#status .toastbtn');
    await page.waitForTimeout(250);
    out.undoAreas = await areas(page);

    // 6 Fold the area of MIDI editor · Recipes with a click on its open tab, open it again
    await page.click('.docktab[data-tab="notes"]');
    await page.waitForTimeout(200);
    out.folded = await page.evaluate(() => document.querySelector('.larea[data-tabs~="notes"]').classList.contains('folded') && !shown('notes'));
    await page.click('.docktab[data-tab="notes"]');
    await page.waitForTimeout(200);
    out.unfolded = await page.evaluate(() => !document.querySelector('.larea[data-tabs~="notes"]').classList.contains('folded') && shown('notes'));

    // 7 Close Recipes, add it again from the Layout menu
    await page.click('.docktab[data-tab="recipes"] .lclose');
    await page.waitForTimeout(200);
    out.recipesClosed = await page.evaluate(() => !inLayout('recipes'));
    await page.click('#layoutBtn');
    out.menuItems = await page.evaluate(() => [...document.querySelectorAll('#layoutMenu [data-add]')].map(b => b.dataset.add));
    await page.click('#layoutMenu [data-add="recipes"]');
    await page.waitForTimeout(300);
    out.recipesBack = await page.evaluate(() => inLayout('recipes') && shown('recipes'));

    // 8 Drop the head of Video into the middle of the Analysis area: one area, two tabs
    const vh = await box(page, '.larea[data-tabs="video"] .ltitle');
    const an = await box(page, '.larea[data-tabs~="analysis"]');
    out.middleZone = await drag(page, { x: vh.x + 10, y: vh.cy }, { x: an.cx, y: an.cy });
    out.afterMiddle = await areas(page);

    // 9 Minimal: close everything but the timeline; the last one stays
    for (const id of ['tree', 'input', 'mixer', 'routing', 'notes', 'recipes', 'agent', 'reference', 'analysis', 'video', 'monitor']) {
      await page.evaluate(i => closeComponent(i), id);
      await page.waitForTimeout(60);
    }
    out.minimalAreas = await areas(page);
    out.minimalWidth = Math.round((await box(page, '.larea[data-tabs="timeline"]')).w);
    out.minimalButtons = await page.evaluate(() => ({ side: getComputedStyle(document.querySelector('#sideBtn')).display,
      right: getComputedStyle(document.querySelector('#rightBtn')).display, layout: getComputedStyle(document.querySelector('#layoutBtn')).display }));
    await page.evaluate(() => closeComponent('timeline'));
    await page.waitForTimeout(100);
    out.lastStays = await page.evaluate(() => inLayout('timeline') && document.querySelector('#status').classList.contains('err'));
    await shot(page, 'minimal-desktop.png');

    // 10 Reset layout
    await page.click('#layoutBtn');
    await page.click('#layoutReset');
    await page.waitForTimeout(300);
    out.resetAreas = await areas(page);
    await page.context().close();

    // 11 Old layout keys become the working copy once
    page = await newPage({ width: 1400, height: 900 }, () => {
      if (sessionStorage.getItem('seeded')) return;
      sessionStorage.setItem('seeded', '1');
      localStorage.setItem('dawd.dockTab', 'notes');
      localStorage.setItem('dawd.dockFolded', '1');
      localStorage.setItem('dawd.noright', '1');
      localStorage.setItem('dawd.iface', '1');
      localStorage.setItem('dawd.sideW', '300');
    });
    await page.goto(url);
    await page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(500);
    out.migrated = await page.evaluate(() => {
      const d = document.querySelector('.larea[data-tabs~="notes"]');
      return { areas: [...document.querySelectorAll('#layRoot .larea')].map(a => a.dataset.tabs),
               active: areaOf('notes').active, folded: d.classList.contains('folded'),
               noright: document.querySelector('#app').classList.contains('noright'),
               rightVisible: !!document.querySelector('.larea[data-tabs="reference"]').offsetParent,
               rightBtnOn: document.querySelector('#rightBtn').classList.contains('on'),
               oldKeys: ['dawd.sideW', 'dawd.noside', 'dawd.noright', 'dawd.dockH', 'dawd.dockTab', 'dawd.dockFolded', 'dawd.iface'].filter(k => localStorage.getItem(k) !== null) };
    });
    await page.click('#rightBtn');
    await page.waitForTimeout(200);
    out.rightBack = await page.evaluate(() => !!document.querySelector('.larea[data-tabs="reference"]').offsetParent
      && !JSON.parse(localStorage.getItem('unidaw.view')).windows[0].collapsed.includes('end'));
    // dawd.sideW 300 px: the tree opens at 300 px (with the right column shown)
    out.treeW = await page.evaluate(() => Math.round(document.querySelector('.larea[data-tabs="tree"]').getBoundingClientRect().width));
    await page.context().close();

    // 12 Phone: only the main column, the tree button shows the tree
    page = await newPage({ width: 390, height: 844 });
    await page.goto(url);
    await page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(600);
    out.phone = await page.evaluate(() => ({ tree: !!document.querySelector('.larea[data-tabs="tree"]').offsetParent,
      ref: !!document.querySelector('.larea[data-tabs="reference"]').offsetParent, timeline: shown('timeline'),
      overflow: document.querySelector('#app').scrollWidth > window.innerWidth + 1 }));
    await shot(page, 'default-phone.png');
    await page.click('#sideBtn');
    await page.waitForTimeout(300);
    out.phoneTree = await page.evaluate(() => Math.round(document.querySelector('.larea[data-tabs="tree"]').getBoundingClientRect().width));
    await shot(page, 'tree-phone.png');
    await page.context().close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
