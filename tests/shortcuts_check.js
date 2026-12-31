// List of the keyboard shortcuts (shortcuts_flow in run_tests.py). Opens the
// UI of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// with the test project "keyboard-areas" open: the search "shortcut" has the
// list as its first hit and Enter opens it, ? and F1 open and close it, Esc
// closes it and leaves the open MIDI editor alone, ? in a text field stays a
// character, the button in the Guides dialog opens it; every key the search
// shows next to a command is in the list; M and Home do what the list says;
// the list fits at 1366 x 768 and phone size.
//   node tests/shortcuts_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.clip[data-name="Bass B"]', { timeout: 30000 });
    await page.waitForTimeout(600);

    const shown = (want) => page.waitForFunction(w => {
      const d = document.querySelector('#keysDlg'), r = document.querySelector('#keysList').getBoundingClientRect();
      return d.open === w && (r.height > 0) === w;
    }, want, { timeout: 5000 }).then(() => page.waitForTimeout(300)).then(() => true, () => false);
    const fits = () => page.evaluate(() => {
      const d = document.querySelector('#keysDlg'), p = d.shadowRoot.querySelector('[part~="dialog"]').getBoundingClientRect();
      const l = document.querySelector('#keysList');
      return { inside: p.left >= 0 && p.top >= 0 && p.right <= innerWidth && p.bottom <= innerHeight,
               sideways: l.scrollWidth > l.clientWidth,
               cut: [...l.querySelectorAll('dt, dd')].filter(x => x.scrollWidth > x.clientWidth + 1).map(x => x.textContent) };
    });

    // The search
    await page.keyboard.press('Control+k');
    await page.waitForTimeout(400);
    await page.keyboard.type('shortcut');
    await page.waitForFunction(() => /hits/.test(document.querySelector('#paletteFoot').textContent), null, { timeout: 15000 });
    out.firstHit = await page.evaluate(() => paletteHits[0] && paletteHits[0].title);
    await page.keyboard.press('Enter');
    out.fromSearch = await shown(true);
    out.groups = await page.evaluate(() => [...document.querySelectorAll('#keysList h3')].map(h => h.textContent));
    out.listed = await page.evaluate(() => [...document.querySelectorAll('#keysList kbd')].map(k => k.textContent));
    out.commandKeys = await page.evaluate(() => paletteCommands().map(c => c.keys).filter(Boolean));
    out.desktop = await fits();
    await shot('shortcuts-desktop.png');
    await page.keyboard.press('Escape');
    out.escCloses = await shown(false);

    // ? and F1 open and close
    await page.evaluate(() => document.activeElement && document.activeElement.blur());
    out.keys = [];
    for (const k of ['?', 'F1']) {
      await page.keyboard.press(k);
      out.keys.push(await shown(true));
      await page.keyboard.press(k);
      out.keys.push(await shown(false));
    }

    // Esc closes the list, not the MIDI editor below it
    await page.dblclick('.clip[data-name="Chords A"]');
    await page.waitForFunction(() => !!prEdit, null, { timeout: 5000 });
    await page.evaluate(() => document.activeElement && document.activeElement.blur());
    await page.keyboard.press('?');
    await shown(true);
    await page.keyboard.press('Escape');
    out.escKeepsEditor = await shown(false) && await page.evaluate(() => !!prEdit);

    // ? in a field is a character
    await page.evaluate(() => { const i = document.createElement('input'); i.id = 'keyProbe'; document.querySelector('#topbar').appendChild(i); i.focus(); });
    await page.keyboard.press('?');
    out.inField = await page.evaluate(() => ({ value: document.querySelector('#keyProbe').value, open: !!document.querySelector('#keysDlg').open }));
    await page.evaluate(() => document.querySelector('#keyProbe').remove());

    // Guides dialog
    await page.evaluate(() => doGuides());
    await page.click('#keysBtn');
    out.fromGuides = await shown(true) && await page.evaluate(() => !document.querySelector('#guideDlg').open);
    await page.keyboard.press('Escape');
    await shown(false);

    // The two keys no tooltip names
    await page.evaluate(() => { document.activeElement && document.activeElement.blur(); cursorPos = 4; drawCursor(); });
    await page.keyboard.press('m');
    out.marker = await page.waitForFunction(() => (lastState.markers || []).some(m => Math.abs(m.time - 4) < 0.01), null, { timeout: 5000 })
      .then(() => true, () => false);
    await page.evaluate(() => document.activeElement && document.activeElement.blur());
    await page.keyboard.press('Home');
    out.home = await page.evaluate(() => cursorPos);

    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(500);
    await page.keyboard.press('?');
    await shown(true);
    out.phone = await fits();
    await shot('shortcuts-phone.png');
  } catch (e) {
    out.errors.push(String(e).slice(0, 400));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
