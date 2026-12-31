// Save and switch views in the Flow UI (views_flow in run_tests.py). Opens
// the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH); the test project "views" is open.
// Mode "save": fresh browser profile — the View button says Arrange without a
// dot; the Mixer tab dragged next to the timeline sets the dot; Save as…
// "Mix wide" saves it; the tree closed and saved as "No tree"; the View menu
// lists Arrange (built-in), Mix wide and No tree; switching shows each
// arrangement; a changed view keeps its working copy across a switch until
// Reset to saved; Rename… and Delete… (with Undo) on an own view; Save on a
// built-in view asks for a name (Ctrl+Shift+S); Save as… and Rename… with the
// title of another view leave no second entry of that title (Save as… asks,
// Cancel keeps both views, OK replaces); a saved view brings back its
// floating panels after a switch; at the end Mix wide is active.
// Mode "after" (after a restart of unidaw, fresh browser profile): the menu
// lists both own views and switching shows their arrangements.
//   node tests/views_check.js --port <port> --mode save|after [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const mode = arg('mode', 'save');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

const areas = page => page.evaluate(() => [...document.querySelectorAll('#layRoot .larea')].map(a => a.dataset.tabs));
const btn = page => page.evaluate(() => ({ name: document.querySelector('#viewName').textContent,
  dirty: !document.querySelector('#viewDirty').hidden }));
const box = async (page, sel) => {
  const b = await page.locator(sel).first().boundingBox();
  return b && { x: b.x, y: b.y, w: b.width, h: b.height, r: b.x + b.width, b: b.y + b.height, cx: b.x + b.width / 2, cy: b.y + b.height / 2 };
};
async function drag (page, from, to) {
  await page.mouse.move(from.x, from.y);
  await page.mouse.down();
  await page.mouse.move(from.x + 8, from.y + 3, { steps: 2 });
  await page.mouse.move(to.x, to.y, { steps: 12 });
  await page.mouse.up();
  await page.waitForTimeout(250);
}
const shot = async (page, name) => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };

// Open the View menu (waits for the list) and return its entries
async function menu (page) {
  await page.click('#layoutBtn');
  await page.waitForSelector('#layoutMenu.open [data-view]', { timeout: 10000 });
  await page.waitForTimeout(300);
  return page.evaluate(() => [...document.querySelectorAll('#layoutMenu [data-view]')].map(b => b.dataset.view + (b.classList.contains('on') ? '*' : '')));
}
// Menu item; a prompt or confirm gets answer (null = cancel)
async function pick (page, sel, answer) {
  let asked = null;
  const onDialog = async d => {
    asked = { type: d.type(), message: d.message(), value: d.defaultValue() };
    if (answer === null) await d.dismiss(); else await d.accept(answer === undefined ? undefined : answer);
  };
  page.once('dialog', onDialog);
  await page.click(sel);
  await page.waitForTimeout(700);
  page.off('dialog', onDialog);
  return asked;
}
const views = page => page.evaluate(async () => (await api('listViews', {}, false)).views.map(v => v.name + (v.builtIn ? '(b)' : '')));

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1400, height: 900 } });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(url);
    await page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(1000);

    if (mode === 'after') {
      out.start = await btn(page);
      out.menu = await menu(page);
      await page.click('#layoutMenu [data-view="mix-wide"]');
      await page.waitForTimeout(500);
      out.mixWide = { btn: await btn(page), areas: await areas(page) };
      await shot(page, 'after-restart-mix-wide-desktop.png');
      await menu(page);
      await page.click('#layoutMenu [data-view="no-tree"]');
      await page.waitForTimeout(500);
      out.noTree = { btn: await btn(page), areas: await areas(page) };
      await ctx.close();
      console.log(JSON.stringify(out));
      return;
    }

    // 1 Fresh profile: Arrange, saved, no dot
    out.start = await btn(page);
    out.startAreas = await areas(page);
    out.menu0 = await menu(page);
    out.builtInOff = await page.evaluate(() => ({ rename: document.querySelector('#viewRename').disabled, del: document.querySelector('#viewDelete').disabled }));
    await page.keyboard.press('Escape');

    // 2 Mixer next to the timeline: dot
    const tab = await box(page, '.docktab[data-tab="mixer"]');
    const tl = await box(page, '#layRoot .larea[data-tabs~="timeline"] .lbody');
    await drag(page, { x: tab.cx, y: tab.cy }, { x: tl.r - 30, y: tl.cy });
    out.moved = { btn: await btn(page), areas: await areas(page) };

    // 3 Save on a built-in view asks for a name (Ctrl+Shift+S); cancel changes nothing
    let asked = null;
    page.once('dialog', async d => { asked = { type: d.type(), value: d.defaultValue() }; await d.dismiss(); });
    await page.locator('#layRoot .larea[data-tabs~="timeline"] .lbody').click({ position: { x: 5, y: 5 } }).catch(() => {});
    await page.keyboard.press('Control+Shift+S');
    await page.waitForTimeout(600);
    out.ctrlShiftS = { asked, btn: await btn(page) };

    // 4 Save as… "Mix wide"
    await menu(page);
    out.saveAsPrompt = await pick(page, '#viewSaveAs', 'Mix wide');
    out.mixSaved = { btn: await btn(page), views: await views(page) };
    await shot(page, 'mix-wide-desktop.png');

    // 5 Close the tree, save as "No tree"
    await page.click('#layRoot .larea[data-tabs="tree"] .lclose');
    await page.waitForTimeout(300);
    out.treeClosed = await btn(page);
    await menu(page);
    await pick(page, '#viewSaveAs', 'No tree');
    out.noTreeSaved = { btn: await btn(page), areas: await areas(page) };
    out.menu1 = await menu(page);
    await shot(page, 'view-menu-desktop.png');

    // 6 Switch: Arrange, Mix wide, No tree
    await page.click('#layoutMenu [data-view="arrange"]');
    await page.waitForTimeout(500);
    out.arrange = { btn: await btn(page), areas: await areas(page) };
    await menu(page);
    await page.click('#layoutMenu [data-view="mix-wide"]');
    await page.waitForTimeout(500);
    out.mixWide = { btn: await btn(page), areas: await areas(page) };
    await menu(page);
    await page.click('#layoutMenu [data-view="no-tree"]');
    await page.waitForTimeout(500);
    out.noTree = { btn: await btn(page), areas: await areas(page) };

    // 7 Working copy across a switch: close Analysis in No tree, go to Arrange and back
    await page.click('#layRoot .larea[data-tabs="analysis"] .lclose');
    await page.waitForTimeout(300);
    await menu(page);
    await page.click('#layoutMenu [data-view="arrange"]');
    await page.waitForTimeout(500);
    await menu(page);
    await page.click('#layoutMenu [data-view="no-tree"]');
    await page.waitForTimeout(500);
    out.kept = { btn: await btn(page), areas: await areas(page) };
    await menu(page);
    await page.click('#layoutReset');
    await page.waitForTimeout(400);
    out.reset = { btn: await btn(page), areas: await areas(page) };

    // 8 Rename "No tree" to "Small", then delete it and take it back with Undo
    await menu(page);
    out.renamePrompt = await pick(page, '#viewRename', 'Small');
    out.renamed = { btn: await btn(page), views: await views(page),
      active: await page.evaluate(() => JSON.parse(localStorage.getItem('unidaw.view')).name) };
    await menu(page);
    out.deleteConfirm = await pick(page, '#viewDelete', '');
    out.deleted = { btn: await btn(page), views: await views(page) };
    await page.click('#status .toastbtn');
    await page.waitForTimeout(800);
    out.undone = { btn: await btn(page), views: await views(page), areas: await areas(page) };
    // back to the name the restart part expects
    await menu(page);
    await pick(page, '#viewRename', 'No tree');
    out.renamedBack = await views(page);

    // 8a A title that is taken: Save as… from the changed "No tree" asks before
    // it replaces "Mix wide" (Cancel: nothing saved, OK: one entry with the new
    // arrangement); a built-in title and Rename… onto another view are refused
    const titles = () => page.evaluate(async () => (await api('listViews', {}, false)).views.filter(v => !v.builtIn).map(v => v.title));
    const savedAreas = name => page.evaluate(async n => {
      const walk = l => l.tabs ? [l.tabs.join(' ')] : l.children.flatMap(walk);
      return walk((await api('getView', { name: n }, false)).view.windows[0].layout);
    }, name);
    const saveAs = async (title, ok) => {
      const seen = [];
      const on = async d => {
        seen.push({ type: d.type(), message: d.message() });
        if (d.type() === 'prompt') await d.accept(title); else if (ok) await d.accept(); else await d.dismiss();
      };
      page.on('dialog', on);
      await menu(page);
      await page.click('#viewSaveAs');
      await page.waitForTimeout(700);
      page.off('dialog', on);
      return { asked: seen.slice(1), btn: await btn(page), titles: await titles(),
               status: await page.evaluate(() => document.querySelector('#status').textContent) };
    };
    const mixFile = await page.evaluate(async () => (await api('getView', { name: 'mix-wide' }, false)).view);
    await page.click('#layRoot .larea[data-tabs="analysis"] .lclose');
    await page.waitForTimeout(300);
    const before = await savedAreas('mix-wide');
    out.takenCancel = await saveAs('mix WIDE', false);
    out.takenCancel.same = JSON.stringify(await savedAreas('mix-wide')) === JSON.stringify(before);
    out.takenBuiltIn = await saveAs('Arrange', true);
    await menu(page);
    await pick(page, '#viewRename', 'Mix wide');
    out.takenRename = { btn: await btn(page), titles: await titles() };
    out.takenReplace = await saveAs('Mix wide', true);
    out.takenReplace.saved = await savedAreas('mix-wide');
    out.takenReplace.menu = await menu(page);
    await shot(page, 'one-mix-wide-desktop.png');
    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(400);
    if (!await page.locator('#layoutMenu.open').count()) await menu(page);
    await shot(page, 'one-mix-wide-phone.png');
    await page.keyboard.press('Escape');
    await page.setViewportSize({ width: 1400, height: 900 });
    await page.waitForTimeout(400);
    // both views as before for the parts that follow
    await page.evaluate(async v => { await api('saveView', { name: 'mix-wide', view: v }, false); viewSaved = v; }, mixFile);
    await menu(page);
    await page.click('#layoutReset');
    await page.waitForTimeout(400);
    await menu(page);
    await page.click('#layoutMenu [data-view="no-tree"]');
    await page.waitForTimeout(500);
    out.takenAfter = { btn: await btn(page), views: await views(page) };

    // 8b A view keeps its floating panels: Reference floats in a copy of
    // Arrange, the copy is saved, Mix wide and back shows the panel again; then
    // the copy goes again
    await menu(page);
    await page.click('#layoutMenu [data-view="arrange"]');
    await page.waitForTimeout(500);
    await page.click('#layRoot .larea[data-tabs~="reference"] .lfloatbtn');
    await page.waitForTimeout(300);
    await menu(page);
    await pick(page, '#viewSaveAs', 'Floating');
    await menu(page);
    await page.click('#layoutMenu [data-view="mix-wide"]');
    await page.waitForTimeout(500);
    const floatsNow = () => page.evaluate(() => [...document.querySelectorAll('#layFloat .lfloat')].map(e => e.dataset.tabs));
    const mixFloats = await floatsNow();
    await menu(page);
    await page.click('#layoutMenu [data-view="floating"]');
    await page.waitForTimeout(500);
    out.floating = { mixFloats, btn: await btn(page), floats: await floatsNow(),
      saved: await page.evaluate(async () => ((await api('getView', { name: 'floating' }, false)).view.windows[0].floating || []).map(f => f.component)) };
    await menu(page);
    await pick(page, '#viewDelete', '');

    // 9 Mix wide active at the end; reload keeps it
    await menu(page);
    await page.click('#layoutMenu [data-view="mix-wide"]');
    await page.waitForTimeout(400);
    await page.reload();
    await page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(1000);
    out.reloaded = { btn: await btn(page), areas: await areas(page) };

    // 10 Phone size: the button keeps the icon, the menu fits
    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(400);
    await menu(page);
    const m = await box(page, '#layoutMenu');
    out.phoneMenu = !!m && m.x >= 0 && m.r <= 390 && m.y >= 0;
    await shot(page, 'view-menu-phone.png');
    await ctx.close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
