// Built-in views in the Flow UI (standard_views_flow in run_tests.py). Opens
// the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH); the test project "standard-views" is open.
// Fresh browser profile at 1366x768: the View menu lists the built-in views
// in their order; a click on each one shows its arrangement without an error
// in the status line, every area of the view is on screen and at least
// 40 px in both directions; Save on a built-in view asks for a name, saves a
// copy and leaves the built-in file as it was. In every view, with both sides
// shown and hidden and at phone size, the View menu names every component that
// is not on the page: "+ Title" for a closed one, else where it is; a click on
// one in a hidden side shows it. Phone size: the View menu lists the built-in
// views and switching works.
//   node tests/standard_views_check.js --port <port> --views arrange,mix,… [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const names = arg('views', '').split(',').filter(Boolean);
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

const shot = async (page, name) => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
const btn = page => page.evaluate(() => ({ name: document.querySelector('#viewName').textContent,
  dirty: !document.querySelector('#viewDirty').hidden }));
// Areas of the layout: tabs, size and whether they sit inside the window
const areas = page => page.evaluate(() => [...document.querySelectorAll('#layRoot .larea')].map(a => {
  const r = a.getBoundingClientRect();
  return { tabs: a.dataset.tabs, w: Math.round(r.width), h: Math.round(r.height),
           inside: r.left >= -1 && r.top >= -1 && r.right <= innerWidth + 1 && r.bottom <= innerHeight + 1 };
}));
const status = page => page.evaluate(() => ({ text: document.querySelector('#status').textContent,
  err: document.querySelector('#status').classList.contains('err') }));

async function menu (page) {
  await page.click('#layoutBtn');
  await page.waitForSelector('#layoutMenu.open [data-view]', { timeout: 10000 });
  await page.waitForTimeout(300);
  return page.evaluate(() => [...document.querySelectorAll('#layoutMenu [data-view]')].map(b => b.dataset.view));
}
async function pick (page, name) {
  await menu(page);
  await page.click(`#layoutMenu [data-view="${name}"]`);
  await page.waitForTimeout(600);
}

// What the open View menu offers against what is on the page: ids of
// COMPONENTS without a tab or head on the page, "+" entries, "where" entries
async function offered (page) {
  await menu(page);
  const r = await page.evaluate(() => {
    const onPage = id => [...document.querySelectorAll(`.larea .lhead [data-tab="${id}"]`)].some(e => {
      const r = e.getBoundingClientRect(), a = e.closest('.larea').getBoundingClientRect();
      return r.width > 0 && (r.left + r.right) / 2 <= Math.min(a.right, innerWidth);
    });
    return { missing: Object.keys(COMPONENTS).filter(id => !onPage(id)),
      add: [...document.querySelectorAll('#layoutMenu [data-add]')].map(b => b.dataset.add),
      away: Object.fromEntries([...document.querySelectorAll('#layoutMenu [data-away]')].map(b => [b.dataset.away, b.textContent])) };
  });
  await page.keyboard.press('Escape');
  return r;
}

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], views: {}, offered: {} };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(url);
    await page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(1000);
    out.menu = await menu(page);
    await page.keyboard.press('Escape');

    // every built-in view: Arrange last, so it switches away from it first
    for (const name of names.slice(1).concat(names[0])) {
      await pick(page, name);
      out.views[name] = { btn: await btn(page), areas: await areas(page), status: await status(page) };
      await shot(page, `view-${name}-desktop.png`);
      out.offered[name] = await offered(page);
      await page.evaluate(() => { toggleSide(); toggleRight(); });
      out.offered[name + ' sides hidden'] = await offered(page);
      if (name === 'arrange') {
        await menu(page);
        await page.evaluate(() => document.querySelector('#layoutMenu [data-away]').scrollIntoView({ block: 'center' }));
        await shot(page, 'view-menu-sides-hidden-desktop.png');
        await page.click('#layoutMenu [data-away="reference"]');
        await page.waitForTimeout(300);
        out.awayClick = await page.evaluate(() => ({ reference: shown('reference'), tree: shown('tree'), collapsed: layoutCollapsed.slice() }));
        await page.evaluate(() => toggleSide());
      } else await page.evaluate(() => { toggleSide(); toggleRight(); });
    }

    // Save on a built-in view asks for a name and saves a copy
    await pick(page, 'produce');
    await page.click('#layRoot .larea[data-tabs="tree"] .lclose');
    await page.waitForTimeout(300);
    out.changed = await btn(page);
    await menu(page);
    let asked = null;
    page.once('dialog', async d => { asked = { type: d.type(), value: d.defaultValue() }; await d.accept('Agent wide'); });
    await page.click('#viewSave');
    await page.waitForTimeout(800);
    out.saved = { asked, btn: await btn(page), tabs: (await areas(page)).map(a => a.tabs) };
    await pick(page, 'produce');
    out.builtInAgain = { btn: await btn(page), tabs: (await areas(page)).map(a => a.tabs) };
    await pick(page, 'arrange');

    // Phone: the View menu lists them, switching works
    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(400);
    out.phoneMenu = await menu(page);
    await shot(page, 'view-menu-phone.png');
    await page.keyboard.press('Escape');
    for (const name of names.slice(1).concat(names[0])) {
      await pick(page, name);
      out.offered[name + ' phone'] = await offered(page);
    }
    await menu(page);
    await page.evaluate(() => document.querySelector('#layoutMenu [data-away]').scrollIntoView({ block: 'center' }));
    await shot(page, 'view-menu-not-on-screen-phone.png');
    await page.click('#layoutMenu [data-view="mix"]');
    await page.waitForTimeout(600);
    out.phoneMix = await btn(page);
    await page.evaluate(() => { scrollTo(0, 0); document.querySelectorAll('*').forEach(e => { if (e.scrollLeft) e.scrollLeft = 0; }); });
    await shot(page, 'view-mix-phone.png');
    out.phoneWide = await page.evaluate(() => document.documentElement.scrollWidth);
    await pick(page, 'record');
    await page.evaluate(() => { scrollTo(0, 0); document.querySelectorAll('*').forEach(e => { if (e.scrollLeft) e.scrollLeft = 0; }); });
    await shot(page, 'view-record-phone.png');
    await ctx.close();
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
