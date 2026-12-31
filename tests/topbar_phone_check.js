// Top bar on the phone (topbar_phone_flow in run_tests.py). Opens the UI of a
// running unidaw instance in headless Chromium (playwright, NODE_PATH) with
// a project open: at 390x844 the page does not scroll sideways, every shown
// control of the top bar lies inside the window, what does not fit is an
// entry of the ⋯ menu, an entry clicks its control (Loop) and opens a popover
// at ⋯ (Audio settings); at 1366x768 nothing is folded and ⋯ is hidden;
// without a project the bar fits at 390 px too. At every size the guide box
// lies inside the window, its text and Next/Stop guide on top. On the phone
// #sideBtn / #rightBtn show their column inside the window over the main
// column, a second click hides it.
//   node tests/topbar_phone_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

// Width of page and bar, the controls of the bar that show and where they end
const measure = page => page.evaluate(() => {
  const tb = document.querySelector('#topbar');
  const shown = [...tb.querySelectorAll('button[id], [role=button][id], #timeDisp')]
    .filter(el => el.getClientRects().length && !el.closest('.menu'));
  return {
    pageWidth: document.documentElement.scrollWidth,
    barScroll: tb.scrollWidth, barClient: tb.clientWidth,
    outside: shown.filter(el => el.getBoundingClientRect().right > window.innerWidth + 0.5).map(el => el.id),
    shown: shown.map(el => el.id),
    narrow: shown.filter(el => el.getBoundingClientRect().width < 20).map(el => el.id),
    folded: [...tb.querySelectorAll('.tbhide')].map(el => el.id || el.className.split(' ')[0]),
  };
});

// The guide box lies fully inside the window, its text and its buttons are
// on top (not covered) — the step can be read and Next/Stop clicked
const guideBox = page => page.evaluate(() => {
  const box = document.querySelector('#guideBox');
  if (!box || !box.getClientRects().length) return { shown: false };
  const r = box.getBoundingClientRect();
  const W = document.documentElement.clientWidth, H = window.innerHeight;
  const onTop = el => { const q = el.getBoundingClientRect();
    const hit = document.elementFromPoint(q.left + q.width / 2, q.top + q.height / 2);
    return !!hit && el.contains(hit); };
  return {
    shown: true, scrollWidth: document.documentElement.scrollWidth, innerWidth: window.innerWidth,
    inside: r.left >= 0 && r.top >= 0 && r.right <= W + 0.5 && r.bottom <= H + 0.5,
    rect: [r.left, r.top, r.right, r.bottom].map(Math.round),
    reach: ['#guideText', '#guideNextBtn', '#guideStopBtn'].filter(s => onTop(document.querySelector(s))),
  };
});

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    for (const [name, w, h] of [['phone', 390, 844], ['tablet', 768, 1024], ['desktop', 1366, 768]]) {
      // the phone like a phone: isMobile (layout viewport from the meta tag) and touch
      const ctx = await browser.newContext(name === 'phone' ? { viewport: { width: w, height: h }, isMobile: true, hasTouch: true }
                                                            : { viewport: { width: w, height: h } });
      await ctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
      const page = await ctx.newPage();
      page.on('pageerror', e => out.errors.push(String(e)));
      await page.goto(url);
      await page.waitForSelector('.clip', { timeout: 30000 });
      await page.waitForTimeout(600);
      const m = await measure(page);
      m.more = await page.evaluate(() => document.querySelector('#moreBtn').getClientRects().length > 0);
      m.lit = await page.evaluate(() => [...document.querySelectorAll('.guideHi')].map(el => el.id || el.dataset.for));
      m.guideBox = await guideBox(page);
      if (shots) await page.screenshot({ path: path.join(shots, `topbar-${name}.png`) });
      // with a dialog open (Open project folder) the guide box stays on top
      // of it, readable and clickable; after closing it is back in the page
      await page.click('#projBtn');
      await page.waitForFunction(() => document.querySelector('#dirPick').open);
      await page.waitForTimeout(600);
      m.guideBoxDialog = await guideBox(page);
      // ... and the dialog makes room: its footer buttons are not covered
      m.dialogFootFree = await page.evaluate(() => ['#dirNewBtn', '#dirSelBtn'].filter(s => {
        const q = document.querySelector(s).getBoundingClientRect();
        const hit = document.elementFromPoint(q.left + q.width / 2, q.top + q.height / 2);
        return q.bottom <= window.innerHeight && !!hit && document.querySelector(s).contains(hit); }));
      if (shots) await page.screenshot({ path: path.join(shots, `topbar-${name}-dialog.png`) });
      await page.evaluate(() => { document.querySelector('#dirPick').open = false; });
      await page.waitForFunction(() => !document.querySelector('#dirPick').open);
      await page.waitForTimeout(600);
      m.guideBoxAfter = await guideBox(page);
      if (name === 'phone') {
        await page.click('#moreBtn');
        await page.waitForTimeout(200);
        await page.waitForTimeout(500);   // the guide looks again every 300 ms
        m.litOpen = await page.evaluate(() => [...document.querySelectorAll('.guideHi')].map(el => el.dataset.for || el.id));
        m.entries = await page.evaluate(() => [...document.querySelectorAll('#moreMenu.open button[data-for]')].map(b => b.dataset.for));
        m.menuInside = await page.evaluate(() => { const r = document.querySelector('#moreMenu').getBoundingClientRect();
          return r.width > 0 && r.left >= 0 && r.right <= window.innerWidth; });
        if (shots) await page.screenshot({ path: path.join(shots, 'topbar-phone-menu.png') });
        // an entry clicks its control: Loop on and off again. The button
        // changes only after the replies of the daemon (batch, then state):
        // wait for it, under load that takes longer than any fixed pause
        const loopOn = () => page.evaluate(() => document.querySelector('#loopBtn').classList.contains('on'));
        const loopIs = on => page.waitForFunction(on => document.querySelector('#loopBtn').classList.contains('on') === on,
                                                  on, { timeout: 15000 }).then(() => true, () => false);
        const before = await loopOn();
        await page.click('#moreMenu [data-for="loopBtn"]');
        m.loopToggled = await loopIs(!before);
        m.menuClosed = await page.evaluate(() => !document.querySelector('#moreMenu').classList.contains('open'));
        await page.click('#moreBtn');
        await page.waitForTimeout(200);
        m.loopEntryOn = await page.evaluate(() => document.querySelector('#moreMenu [data-for="loopBtn"]').classList.contains('on'));
        await page.click('#moreMenu [data-for="loopBtn"]');
        m.loopBack = await loopIs(before);
        // a popover of a folded control opens below ⋯, inside the window
        await page.click('#moreBtn');
        await page.waitForTimeout(200);
        await page.click('#moreMenu [data-for="audioBtn"]');
        // (it opens after the replies of the daemon too)
        await page.waitForSelector('.floatpop.audiopop', { timeout: 15000 }).catch(() => {});
        await page.waitForTimeout(200);
        m.audioPop = await page.evaluate(() => {
          const p = [...document.querySelectorAll('.floatpop')].find(el => el.offsetWidth && el._float && el._float.kind !== 'menu:moreBtn');
          if (!p) return null;
          const r = p.getBoundingClientRect();
          return { anchor: p._float.anchor && p._float.anchor.id, inside: r.left >= 0 && r.right <= window.innerWidth };
        });
        if (shots) await page.screenshot({ path: path.join(shots, 'topbar-phone-audio.png') });
        // #sideBtn / #rightBtn show the parts before / after the main column
        // fully inside the window, on top of the main column; again hides them
        await page.keyboard.press('Escape');
        for (const [btn, cls] of [['sideBtn', 'lstart'], ['rightBtn', 'lend']]) {
          const parts = () => page.evaluate(cls => {
            const shown = [...document.querySelectorAll(`#layRoot > .lsplit > .${cls}:not(.lhandle)`)].filter(el => el.getClientRects().length);
            return {
              pageWidth: document.documentElement.scrollWidth,
              rects: shown.map(el => { const r = el.getBoundingClientRect(); return [r.left, r.right, r.width].map(Math.round); }),
              inside: shown.length > 0 && shown.every(el => { const r = el.getBoundingClientRect();
                return r.left >= 0 && r.right <= window.innerWidth + 0.5 && r.width >= 200; }),
              // the head of the part is on top, not covered by the main column
              onTop: shown.every(el => { const h = el.querySelector('.lhead'); const q = (h || el).getBoundingClientRect();
                const hit = document.elementFromPoint(q.left + q.width / 2, q.top + q.height / 2); return !!hit && el.contains(hit); }),
            };
          }, cls);
          await page.evaluate(id => document.getElementById(id).click(), btn);
          await page.waitForTimeout(300);
          const open = await parts();
          if (shots) await page.screenshot({ path: path.join(shots, `topbar-phone-${btn}.png`) });
          await page.evaluate(id => document.getElementById(id).click(), btn);
          await page.waitForTimeout(300);
          const closed = await parts();
          m[btn] = { open, hidden: closed.rects.length === 0 };
        }
      }
      out[name] = m;
      await ctx.close();
    }
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
