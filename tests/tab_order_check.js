// Order of the tabs in an area (tab_order_flow in run_tests.py). Opens the UI
// of a running unidaw instance in headless Chromium (playwright, NODE_PATH);
// the test project "tab-order" is open. At 1366×768: a tab dragged along its
// row, Esc, no spot between Routing and Mixer, the two swap and move together,
// a head of another area and a floating panel onto the row, a tab before the
// title of a single component, the middle of an area = last tab, reload,
// Ctrl+Shift+arrows, a saved view, the same keys right after a click; phone size.
//   node tests/tab_order_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the orders after each step and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

const row = (page, id) => page.evaluate(i => areaOf(i).tabs.join(' '), id);
const drawn = (page, id) => page.evaluate(i => [...document.querySelector('#layRoot .larea[data-tabs~="' + i + '"] > .lhead').querySelectorAll('[data-tab]')]
  .map(b => b.dataset.tab).join(' '), id);
const box = (page, sel) => page.evaluate(s => {
  const r = document.querySelector(s).getBoundingClientRect();
  return { l: r.left, t: r.top, r: r.right, b: r.bottom, cx: (r.left + r.right) / 2, cy: (r.top + r.bottom) / 2 };
}, sel);
const tabSel = id => `#layRoot .lhead [data-tab="${id}"]`;
const shot = async (page, name) => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const open = async (viewport) => {
    const page = await (await browser.newContext({ viewport })).newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(url);
    await ready(page);
    return page;
  };
  const ready = async (page) => {
    await page.waitForSelector('#layRoot .larea[data-tabs~="timeline"] .ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(600);
  };
  const zone = page => page.evaluate(() => (document.querySelector('#layZone') || { dataset: {} }).dataset.zone || null);
  const hold = async (page, from, to) => {
    await page.mouse.move(from.x, from.y);
    await page.mouse.down();
    await page.mouse.move(from.x + 8, from.y + 2, { steps: 2 });
    await page.mouse.move(to.x, to.y, { steps: 10 });
  };
  const drop = async (page) => { await page.mouse.up(); await page.waitForTimeout(200); };
  // Tab or head `id` onto the left / right part of the tab `at`
  const onto = async (page, id, at, side) => {
    const f = await box(page, tabSel(id)), t = await box(page, tabSel(at));
    await hold(page, { x: f.l + 14, y: f.cy }, { x: side === 'left' ? t.l + 4 : t.r - 4, y: t.cy });
  };
  // Order of the row; the drawn tabs must be the same
  const order = async (page, id) => {
    const a = await row(page, id), b = await drawn(page, id);
    return a === b ? a : `${a} / drawn: ${b}`;
  };
  try {
    let page = await open({ width: 1366, height: 768 });
    out.start = await order(page, 'notes');

    // 1 Within the row, with the line at the gap; Esc cancels
    await onto(page, 'agent', 'notes', 'left');
    out.line = await page.evaluate(() => {
      const z = document.querySelector('#layZone'), r = z.getBoundingClientRect();
      const n = document.querySelector('.docktab[data-tab="notes"]'), h = n.closest('.lhead').getBoundingClientRect();
      return { zone: z.dataset.zone, w: Math.round(r.width), off: r.left - n.getBoundingClientRect().left, inHead: r.top >= h.top - 1 && r.bottom <= h.bottom + 1 };
    });
    await shot(page, 'tab-order-line-desktop.png');
    await drop(page);
    out.within = await order(page, 'notes');
    out.openStays = await page.evaluate(() => areaOf('notes').active);
    await onto(page, 'recipes', 'routing', 'left');
    await page.keyboard.press('Escape');
    await drop(page);
    out.escaped = await order(page, 'notes');

    // 2 No spot between Routing and Mixer; the two swap and move together
    await onto(page, 'recipes', 'mixer', 'left');
    await drop(page);
    const between = await order(page, 'notes');
    // left part of Mixer: the nearest spots are before Routing and behind Mixer
    if (!/routing mixer/.test(between)) out.errors.push('between Routing and Mixer: ' + between);
    await onto(page, 'recipes', 'mixer', 'right');
    await drop(page);
    out.notBetween = await order(page, 'notes');
    // (agent before notes stays from step 1)
    await onto(page, 'mixer', 'routing', 'left');
    await drop(page);
    out.swap = await order(page, 'notes');
    await onto(page, 'routing', 'notes', 'right');
    await drop(page);
    out.pairToEnd = await order(page, 'notes');

    // 3 The head of Video between two tabs, then a floating panel
    await onto(page, 'video', 'agent', 'left');
    await shot(page, 'tab-order-from-other-area-desktop.png');
    await drop(page);
    out.headBetween = await order(page, 'notes');
    out.headOpen = await page.evaluate(() => areaOf('notes').active);
    await page.evaluate(() => floatComponent('reference'));
    await page.waitForTimeout(200);
    const fh = await box(page, '.lfloat[data-tabs~="reference"] .ltitle'), ag = await box(page, tabSel('agent'));
    await hold(page, { x: fh.l + 14, y: fh.cy }, { x: ag.l + 4, y: ag.cy });
    out.floatZone = await zone(page);
    await drop(page);
    out.floatDocked = await order(page, 'notes');
    out.floatsLeft = await page.evaluate(() => layoutFloating.length);

    // 4 Before the title of a single component; the middle = last tab
    const an = await box(page, tabSel('analysis')), rc = await box(page, tabSel('recipes'));
    await hold(page, { x: rc.l + 14, y: rc.cy }, { x: an.l + 3, y: an.cy });
    await drop(page);
    out.beforeTitle = await order(page, 'analysis');
    await page.evaluate(() => closeComponent('recipes'));
    await page.waitForTimeout(200);
    const at = await box(page, tabSel('agent')), ab = await box(page, '#layRoot .larea[data-tabs="analysis"] > .lbody');
    await hold(page, { x: at.l + 14, y: at.cy }, { x: ab.cx, y: ab.cy });
    await drop(page);
    out.middleEnd = await order(page, 'analysis');

    // 5 A reload keeps the order
    await page.reload();
    await ready(page);
    out.reloaded = await order(page, 'notes');

    // 6 Keyboard: Ctrl+Shift+arrow, the focus stays on the tab
    const focused = () => page.evaluate(() => (document.activeElement.dataset || {}).tab || document.activeElement.tagName);
    out.focus = [];
    await page.focus(tabSel('notes'));
    for (let i = 0; i < 3; i++) {   // the third press: already the first tab
      await page.keyboard.press('Control+Shift+ArrowLeft');
      out.focus.push(await focused());
      if (i === 1) out.keyStatus = await page.evaluate(() => document.querySelector('#status .msg').textContent);
    }
    out.keyLeft = await order(page, 'notes');
    await shot(page, 'tab-order-keyboard-desktop.png');
    await page.focus(tabSel('reference'));
    await page.keyboard.press('Control+Shift+ArrowRight');   // past Mixer and Routing in one step
    out.focus.push(await focused());
    out.keyPastPair = await order(page, 'notes');
    await page.focus(tabSel('mixer'));
    await page.keyboard.press('Control+Shift+ArrowLeft');    // Routing comes along
    out.keyPairBlock = await order(page, 'notes');

    // 7 In a saved view: another view, then back
    out.unsaved = await page.evaluate(() => viewDirty());
    out.viewSaved = await page.evaluate(async () => {
      const v = viewJson();
      const r = await api('saveView', { name: 'tab-order-test', title: 'Tab order test', view: v }, false);
      if (!r.ok) return r.error;
      const areas = (n, o = []) => { if (n.tabs) o.push(n.tabs); else n.children.forEach(c => areas(c, o)); return o; };
      const g = await api('getView', { name: 'tab-order-test' }, false);
      return areas(g.view.windows[0].layout).find(t => t.includes('notes')).join(' ');
    });
    await page.evaluate(async () => { await switchView('mix'); await switchView('tab-order-test'); });
    await page.waitForTimeout(400);
    out.viewBack = await order(page, 'notes');
    await page.context().close();

    // 8 Ctrl+Shift+arrow right after a click on a tab that was not open (the
    // guide's step); the click takes neither Space nor the arrow keys from the song
    const afterClick = async (page) => {
      const o = {};
      await page.click(tabSel('recipes'), { position: { x: 14, y: 10 } });
      o.focus = await focused();
      o.byKeyboard = await page.evaluate(() => !!keyFocused);
      await page.keyboard.press('Control+Shift+ArrowLeft');
      await page.keyboard.press('Control+Shift+ArrowLeft');
      o.order = await order(page, 'notes');
      o.open = await page.evaluate(() => areaOf('notes').active);
      await shot(page, 'tab-order-after-click-desktop.png');
      await page.click(tabSel('agent'), { position: { x: 14, y: 10 } });
      await page.keyboard.press('ArrowDown');
      o.arrow = await page.evaluate(() => document.activeElement.matches('.clip, .section'));
      await page.focus(tabSel('notes'));
      await page.keyboard.press('Enter');
      o.enter = await focused();
      return o;
    };
    page = await open({ width: 1366, height: 768 });
    out.afterClick = await afterClick(page);
    await page.context().close();

    // 9 Phone size
    page = await open({ width: 390, height: 844 });
    await onto(page, 'notes', 'routing', 'left');
    await shot(page, 'tab-order-line-phone.png');
    await drop(page);
    out.phone = await order(page, 'notes');
    await shot(page, 'tab-order-phone.png');
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
