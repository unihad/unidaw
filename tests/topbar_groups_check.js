// Groups of the top bar and the progress in the status line
// (topbar_groups_flow in run_tests.py). Opens the UI of a running unidaw
// instance in headless Chromium (playwright, NODE_PATH) with a project open:
// on the right of the top bar the groups Settings, View, Help and Export in
// this order, a line before each, the buttons with a label; a long command
// shows its progress in the status line and covers neither the time display
// nor the meter nor the LUFS readout.
//   node tests/topbar_groups_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

const measure = page => page.evaluate(() => {
  const tb = document.querySelector('#topbar');
  const shown = el => el && el.getClientRects().length > 0;
  const groups = [...tb.querySelectorAll('.tbgrp')].filter(shown).map(g => ({
    group: g.dataset.group,
    line: parseFloat(getComputedStyle(g).borderLeftWidth) >= 1,
    buttons: [...g.querySelectorAll('button[id]')].filter(shown).map(b => b.id),
    labels: [...g.querySelectorAll('button[id] .lbl, #viewName')].filter(shown).map(l => l.textContent.trim()),
  }));
  return { groups, nolbl: [...tb.querySelectorAll('.nolbl')].map(el => el.id),
           folded: [...tb.querySelectorAll('.tbhide')].map(el => el.id || el.className.split(' ')[0]),
           barScroll: tb.scrollWidth, barClient: tb.clientWidth,
           room: Math.round(tb.querySelector(':scope > .spacer').getBoundingClientRect().width) };
});

// A command that holds the page for a second (as a plugin scan does): the
// bar shows it where it shows it for a real one
const busy = page => page.evaluate(async () => {
  busyOps.set(-1, { op: 'listPlugins', t0: Date.now() - 1000 });
  showBusy();
  await new Promise(r => setTimeout(r, 300));
  const rect = sel => { const el = document.querySelector(sel); return el && el.getClientRects().length ? el.getBoundingClientRect() : null; };
  const hit = (a, b) => a && b && a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
  const b = rect('#busy'), s = rect('#statusbar');
  const out = {
    shown: !!b, text: document.querySelector('#busyText').textContent,
    inStatus: !!(b && s && document.querySelector('#busy').closest('#statusbar') && b.top >= s.top - 0.5 && b.bottom <= s.bottom + 0.5),
    covers: ['#timeDisp', '#mainMeter', '#lufsDisp', '#playBtn', '#topbar'].filter(sel => hit(b, rect(sel))),
    bar: !!rect('#busyBar'),
  };
  busyOps.delete(-1);
  showBusy();
  out.gone = !document.querySelector('#busy').getClientRects().length;
  return out;
});

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    for (const [name, w, h] of [['wide', 1920, 1080], ['laptop', 1366, 768], ['narrow', 1100, 800], ['phone', 390, 844]]) {
      const ctx = await browser.newContext({ viewport: { width: w, height: h } });
      await ctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
      const page = await ctx.newPage();
      page.on('pageerror', e => out.errors.push(String(e)));
      await page.goto(url);
      await page.waitForSelector('.clip', { timeout: 30000 });
      await page.waitForTimeout(600);
      const m = await measure(page);
      m.busy = await busy(page);
      if (shots) {
        await page.evaluate(() => { busyOps.set(-2, { op: 'listPlugins', t0: Date.now() - 1500 }); showBusy(); });
        await page.waitForTimeout(300);
        await page.screenshot({ path: path.join(shots, `topbar-groups-${name}.png`) });
        await page.evaluate(() => { busyOps.delete(-2); showBusy(); });
      }
      out[name] = m;
      await ctx.close();
    }
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
