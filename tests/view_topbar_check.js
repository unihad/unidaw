// Top bar groups per view in the Flow UI (view_topbar_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium
// (playwright, NODE_PATH); the test project "view-topbar" is open.
// Fresh browser profile at 1366x768: Arrange shows every group and no ⋯;
// the built-in Record view shows only transport and record — the controls
// of the other groups are in the ⋯ menu and work from there, a guide step on
// one of them lights ⋯; the View menu turns a group on as an unsaved change;
// Save on the built-in view asks for a name and keeps the groups in the copy,
// Save on the own view writes a further change; a reload keeps them; the
// built-in Record view keeps its own; Reset to saved brings the saved groups
// back; Arrange has the whole bar again. Phone size: Record keeps the
// project name out of the bar.
//   node tests/view_topbar_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

const shot = async (page, name) => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
const CONTROLS = ['#projBtn', '#playBtn', '#timeDisp', '#recBtn', '#insertBtn', '#renderBtn', '#audioBtn', '#guideBtn',
                  '#aboutBtn', '#layoutBtn', '#searchBtn', '#sideBtn', '#moreBtn'];
// which controls of the top bar are on screen, the View button
const bar = page => page.evaluate(ids => ({
  shown: ids.filter(s => { const el = document.querySelector(s); return el && el.getClientRects().length > 0; }).map(s => s.slice(1)),
  name: document.querySelector('#viewName').textContent, dirty: !document.querySelector('#viewDirty').hidden,
  over: document.querySelector('#topbar').scrollWidth > document.querySelector('#topbar').clientWidth + 1 }), CONTROLS);

async function menu (page) {
  if (!(await page.evaluate(() => document.querySelector('#layoutMenu').classList.contains('open')))) await page.click('#layoutBtn');
  await page.waitForSelector('#layoutMenu.open [data-view]', { timeout: 10000 });
  await page.waitForTimeout(300);
  return page.evaluate(() => Object.fromEntries([...document.querySelectorAll('#layoutMenu [data-topbar]')]
    .map(b => [b.dataset.topbar, b.classList.contains('on')])));
}
async function pick (page, name) {
  await menu(page);
  await page.click(`#layoutMenu [data-view="${name}"]`);
  await page.waitForTimeout(600);
}
async function toggle (page, g) {
  await menu(page);
  await page.click(`#layoutMenu [data-topbar="${g}"]`);
  await page.waitForTimeout(300);
  const m = await menu(page);
  await page.keyboard.press('Escape');
  await page.waitForTimeout(200);
  return m;
}
async function more (page) {
  await page.click('#moreBtn');
  await page.waitForSelector('#moreMenu.open', { timeout: 5000 });
  return page.evaluate(() => [...document.querySelectorAll('#moreMenu [data-for]')].map(b => b.dataset.for));
}
async function save (page, answer) {
  await menu(page);
  let asked = null;
  page.once('dialog', async d => { asked = d.type(); await d.accept(answer); });
  await page.click('#viewSave');
  await page.waitForTimeout(800);
  return asked;
}
const ready = page => page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    ctx.on('page', p => p.on('pageerror', e => out.errors.push(String(e))));
    const page = await ctx.newPage();
    await page.goto(url);
    await ready(page);
    await page.waitForTimeout(1000);
    out.arrange = { bar: await bar(page), menu: await menu(page) };
    await page.keyboard.press('Escape');

    // built-in Record: transport and record, the rest in ⋯
    await pick(page, 'record');
    out.record = { bar: await bar(page), menu: await menu(page) };
    await page.keyboard.press('Escape');
    await shot(page, 'agent-daw-view-topbar-record-desktop.png');
    out.record.more = await more(page);
    await shot(page, 'agent-daw-view-topbar-more-desktop.png');
    // an entry clicks its control: the About dialog opens
    await page.click('#moreMenu [data-for="aboutBtn"]');
    await page.waitForTimeout(500);
    out.record.about = await page.evaluate(() => document.querySelector('#aboutDlg').open === true);
    await page.evaluate(() => { document.querySelector('#aboutDlg').open = false; });
    await page.waitForTimeout(300);

    // a guide step on a control of a hidden group lights ⋯
    await page.evaluate(() => api('guideStart', { steps: [{ target: '#renderBtn', text: 'Export' }] }, false));
    await page.waitForTimeout(1200);
    out.record.guide = await page.evaluate(() => document.querySelector('#moreBtn').classList.contains('guideHi'));
    await page.evaluate(() => api('guideStop', {}, false));
    await page.waitForTimeout(500);

    // the View menu turns Settings on: an unsaved change
    out.toggled = { menu: await toggle(page, 'settings'), bar: await bar(page) };
    // Save on the built-in view: a copy with its groups
    out.saved = { asked: await save(page, 'Record with settings'), bar: await bar(page) };
    await page.keyboard.press('Escape');
    // Save on the own view: no question, the change goes into the file
    await toggle(page, 'help');
    out.savedOwn = { asked: await save(page, 'unused'), bar: await bar(page) };
    await page.keyboard.press('Escape');
    await page.reload();
    await ready(page);
    await page.waitForTimeout(1000);
    out.reloaded = await bar(page);

    // the built-in Record view keeps its own groups
    await pick(page, 'record');
    out.builtInAgain = await bar(page);
    // Reset to saved: a group turned on goes back
    await toggle(page, 'export');
    out.beforeReset = await bar(page);
    await menu(page);
    await page.click('#layoutReset');
    await page.waitForTimeout(600);
    out.reset = await bar(page);

    await pick(page, 'arrange');
    out.arrangeAgain = await bar(page);

    // Phone: Record keeps the project out of the bar, play stays
    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(400);
    await pick(page, 'record');
    await page.keyboard.press('Escape');
    out.phone = { bar: await bar(page), more: await more(page) };
    await shot(page, 'agent-daw-view-topbar-record-phone.png');
    await page.keyboard.press('Escape');
    await pick(page, 'arrange');
    await ctx.close();
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
