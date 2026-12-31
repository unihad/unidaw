// Colour scheme per view in the Flow UI (view_colors_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium
// (playwright, NODE_PATH); the test project "view-colours" is open.
// Fresh browser profile at 1366x768: each built-in view shows its scheme
// (data-scheme on html, accent, stripe on top of the top bar) and keeps the
// contrast (white on the primary button, accent and muted text on the
// panels at least 4.5:1); the View menu has a dot per view in its colour and
// the swatches. A swatch colours the view at once and sets the dot of
// unsaved changes; Save on the built-in view asks for a name and saves the
// copy with that colour, the built-in view keeps its own; a reload keeps
// the colour; a pop-out window shows the colour of the view and follows a
// change; Reset to saved goes back to the saved colour. Phone size: the
// menu shows the swatches.
//   node tests/view_colors_check.js --port <port> --views arrange,mix,… [--shots <dir>]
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

// Scheme of the page: name, colours as rgb (through a canvas, so color-mix
// counts as drawn) and the contrast ratios (WCAG 2.x)
const scheme = page => page.evaluate(() => {
  const cv = document.createElement('canvas');
  cv.width = cv.height = 1;
  const g = cv.getContext('2d', { willReadFrequently: true });
  const rgb = css => { g.clearRect(0, 0, 1, 1); g.fillStyle = '#000'; g.fillStyle = css; g.fillRect(0, 0, 1, 1); return [...g.getImageData(0, 0, 1, 1).data].slice(0, 3); };
  const probe = prop => { const d = document.createElement('div'); d.style.color = 'var(' + prop + ')'; document.body.appendChild(d); const c = getComputedStyle(d).color; d.remove(); return rgb(c); };
  const lum = c => { const f = v => { v /= 255; return v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4; }; return 0.2126 * f(c[0]) + 0.7152 * f(c[1]) + 0.0722 * f(c[2]); };
  const cr = (a, b) => { const x = lum(a), y = lum(b); return Math.round((Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05) * 100) / 100; };
  const accent = probe('--accent'), strong = probe('--accent-strong'), p3 = probe('--panel-3'), muted = probe('--muted');
  return { name: document.documentElement.dataset.scheme || '', accent, stripe: rgb(getComputedStyle(document.querySelector('#topbar')).borderTopColor),
           primary: cr(strong, [255, 255, 255]), accentOnPanel: cr(accent, p3), mutedOnPanel: cr(muted, p3) };
});

async function menu (page) {
  if (!(await page.evaluate(() => document.querySelector('#layoutMenu').classList.contains('open')))) await page.click('#layoutBtn');
  await page.waitForSelector('#layoutMenu.open [data-view]', { timeout: 10000 });
  await page.waitForTimeout(300);
  return page.evaluate(() => ({
    dots: Object.fromEntries([...document.querySelectorAll('#layoutMenu [data-view]')].map(b => [b.dataset.view, (b.querySelector('.vdot') || {}).dataset?.scheme || ''])),
    swatches: [...document.querySelectorAll('#layoutMenu .vcolors .swatch')].map(b => b.dataset.scheme),
    on: [...document.querySelectorAll('#layoutMenu .vcolors .swatch.on')].map(b => b.dataset.scheme) }));
}
async function pick (page, name) {
  await menu(page);
  await page.click(`#layoutMenu [data-view="${name}"]`);
  await page.waitForTimeout(600);
}
async function swatch (page, c) {
  await menu(page);
  await page.click(`#layoutMenu .vcolors [data-scheme="${c}"]`);
  await page.waitForTimeout(300);
}

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], views: {} };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    ctx.on('page', p => p.on('pageerror', e => out.errors.push(p.url().replace(/^.*\/ui/, '/ui') + ': ' + String(e))));
    const page = await ctx.newPage();
    await page.goto(url);
    await page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(1000);
    out.start = await scheme(page);
    out.menu = await menu(page);
    await shot(page, 'view-colours-menu-desktop.png');
    await page.keyboard.press('Escape');

    // every built-in view: its scheme, Arrange last
    for (const name of names.slice(1).concat(names[0])) {
      await pick(page, name);
      out.views[name] = { scheme: await scheme(page), btn: await btn(page) };
      await page.keyboard.press('Escape');
      await shot(page, `view-colours-${name}-desktop.png`);
    }

    // a swatch colours the built-in Record view, Save makes a copy in that colour
    await pick(page, 'record');
    // every scheme of the set once: colours and contrast
    out.schemes = {};
    for (const c of out.menu.swatches) { await swatch(page, c); out.schemes[c] = await scheme(page); }
    await swatch(page, 'rose');
    out.picked = { scheme: (await scheme(page)).name, btn: await btn(page), on: (await menu(page)).on };
    let asked = null;
    page.once('dialog', async d => { asked = d.type(); await d.accept('Record rose'); });
    await page.click('#viewSave');
    await page.waitForTimeout(800);
    out.saved = { asked, scheme: (await scheme(page)).name, btn: await btn(page), dots: (await menu(page)).dots };
    await page.keyboard.press('Escape');
    await shot(page, 'view-colours-own-desktop.png');
    await pick(page, 'record');
    out.builtInAgain = { scheme: (await scheme(page)).name, btn: await btn(page) };
    await pick(page, 'record-rose');
    await page.reload();
    await page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(1000);
    out.reloaded = { scheme: (await scheme(page)).name, btn: await btn(page) };

    // pop-out window: shows the colour of the view and follows a change
    const [pop] = await Promise.all([ctx.waitForEvent('page', { timeout: 15000 }),
      page.click('#layRoot .larea[data-tabs~="monitor"] .lpopbtn')]);
    await pop.waitForSelector('#layRoot .larea[data-tabs~="monitor"]', { timeout: 30000 });
    await pop.waitForTimeout(800);
    out.pop = { first: (await scheme(pop)).name };
    await swatch(page, 'teal');
    await pop.waitForTimeout(500);
    out.pop.changed = { main: (await scheme(page)).name, pop: (await scheme(pop)).name, btn: await btn(page) };
    await page.keyboard.press('Escape');
    await shot(pop, 'view-colours-popout-desktop.png');

    // Reset to saved: the saved colour again, the pop-out closes with the layout
    await menu(page);
    await page.click('#layoutReset');
    await page.waitForTimeout(800);
    out.reset = { scheme: (await scheme(page)).name, btn: await btn(page), popClosed: pop.isClosed() };
    await pick(page, 'arrange');

    // Phone: the menu shows the swatches
    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(400);
    await pick(page, 'mix');
    out.phone = { scheme: (await scheme(page)).name, menu: await menu(page) };
    await shot(page, 'view-colours-menu-phone.png');
    await page.keyboard.press('Escape');
    await page.evaluate(() => { scrollTo(0, 0); document.querySelectorAll('*').forEach(e => { if (e.scrollLeft) e.scrollLeft = 0; }); });
    await shot(page, 'view-colours-mix-phone.png');
    await ctx.close();
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
