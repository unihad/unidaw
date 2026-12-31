// Keyboard between the areas (keyboard_areas_flow in run_tests.py, UX review
// v0.3 #15). Opens the UI of a running unidaw instance in headless Chromium
// (playwright, NODE_PATH) with the test project "keyboard-areas" open (sections
// Verse and Chorus, Keys with Chords A/B, Bass with Bass A/B): F6 walks the top
// bar and every open area once and comes back to the top bar, Shift+F6 goes
// the other way, the timeline lands on its section Verse, an area shows the
// focus ring and Tab goes on inside it; F6 also leaves a text field. In the
// timeline sections and clips have one tab stop; the arrow keys select the
// neighbour (right: Chorus, down: Chords B, left: Chords A, down: Bass A, up:
// Chords A, up: Verse) with its start right of the track headers, a rebuild keeps the focus, Enter on a clip opens its
// ± popover and on a section the tempo popover. The tooltips name the keys.
//   node tests/keyboard_areas_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { localStorage.clear(); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, name) }); };
    await page.goto(url);
    await page.waitForSelector('.clip[data-name="Bass B"]', { timeout: 30000 });
    await page.waitForTimeout(600);

    // Where the focus is: top bar, a clip or section, or the tabs of an area
    const where = () => page.evaluate(() => {
      const a = document.activeElement;
      if (!a || a === document.body) return 'body';
      if (a.id === 'topbar') return 'topbar';
      if (a.matches('.clip, .section')) return (a.classList.contains('clip') ? 'clip:' : 'section:') + a.dataset.name;
      const ar = a.closest('.larea');
      return ar ? 'area:' + ar.dataset.tabs : 'other:' + (a.id || a.tagName);
    });
    out.areaCount = await page.evaluate(() => kbdAreas().length);
    out.tabStops = await page.evaluate(() => [...document.querySelectorAll('.clip, .section')].filter(e => e.tabIndex >= 0).map(e => e.dataset.name));

    // F6 from nowhere: top bar, then each area once, then the top bar again
    await page.evaluate(() => document.activeElement && document.activeElement.blur());
    out.f6 = [];
    for (let i = 0; i <= out.areaCount; i++) {
      await page.keyboard.press('F6');
      out.f6.push(await where());
      if (i === 1) out.ring = await page.evaluate(() => getComputedStyle(document.activeElement).outlineStyle);
    }
    // Shift+F6 from the top bar: the last area, then the one before
    out.shiftF6 = [];
    for (let i = 0; i < 2; i++) { await page.keyboard.press('Shift+F6'); out.shiftF6.push(await where()); }

    // Tab after F6 goes on inside the area
    await page.evaluate(() => document.activeElement.blur());
    await page.keyboard.press('F6');
    await page.keyboard.press('F6');
    const landed = await where();
    await page.keyboard.press('Tab');
    out.tabInside = await page.evaluate((l) => { const a = document.activeElement.closest('.larea'); return !!a && 'area:' + a.dataset.tabs === l; }, landed);

    // F6 leaves a text field
    await page.evaluate(() => { const i = document.createElement('input'); i.id = 'kbdProbe'; document.querySelector('#topbar').appendChild(i); i.focus(); });
    await page.keyboard.press('F6');
    out.fromField = await where();
    await page.evaluate(() => document.querySelector('#kbdProbe').remove());

    // Timeline: from the section Verse through the grid
    await page.evaluate(() => document.activeElement.blur());
    let w = '';
    for (let i = 0; i <= out.areaCount && !w.startsWith('section:'); i++) { await page.keyboard.press('F6'); w = await where(); }
    out.timelineHome = w;
    await shot('keyboard-section-desktop.png');
    const sel = () => page.evaluate(() => ({ clip: selectedClip ? selectedClip.name : null, section: selectedSection || null,
      shownSel: [...document.querySelectorAll('.clip.sel, .section.sel')].map(e => e.dataset.name) }));
    out.moves = [];
    for (const key of ['ArrowRight', 'ArrowDown', 'ArrowLeft', 'ArrowDown', 'ArrowUp', 'ArrowUp', 'ArrowDown']) {
      await page.keyboard.press(key);
      await page.waitForTimeout(150);
      out.moves.push({ key, focus: await where(), ...(await sel()) });
    }
    // the selected clip starts right of the sticky track headers, not under them
    out.visibleStart = await page.evaluate(() => {
      const r = document.activeElement.getBoundingClientRect(), h = document.querySelector('#linearScroll .ltlabel').getBoundingClientRect();
      return r.left >= h.right - 1;
    });
    out.tabStopsAfter = await page.evaluate(() => [...document.querySelectorAll('.clip, .section')].filter(e => e.tabIndex >= 0).map(e => e.dataset.name));
    out.clipRing = await page.evaluate(() => getComputedStyle(document.activeElement).outlineStyle);
    await shot('keyboard-clip-desktop.png');

    // A rebuild (poll, other change) keeps the focus on the clip
    await page.evaluate(() => renderLinear(lastState));
    out.afterRebuild = await where();

    // Enter on a clip: its ± popover; Escape closes it
    await page.keyboard.press('Enter');
    await page.waitForSelector('#swatchPop', { timeout: 5000 }).catch(() => {});
    out.clipPop = await page.evaluate(() => !!document.querySelector('#swatchPop input[title^="Clip start"]'));
    await shot('keyboard-clip-popover-desktop.png');
    await page.keyboard.press('Escape');
    await page.waitForTimeout(200);

    // Enter on a section: the tempo popover
    await page.focus('.section[data-name="Chorus"]');
    await page.keyboard.press('Enter');
    await page.waitForSelector('#swatchPop', { timeout: 5000 }).catch(() => {});
    out.sectionPop = await page.evaluate(() => !!document.querySelector('#swatchPop [title^="Ramp:"]'));
    await page.keyboard.press('Escape');

    // Tooltips name the keys
    out.tips = await page.evaluate(() => ({
      clip: document.querySelector('.clip[data-name="Chords A"]').title.includes('Enter: ± settings · F6: next area'),
      section: document.querySelector('.section[data-name="Verse"]').title.includes('arrow keys select'),
      tab: [...document.querySelectorAll('.lhead .docktab, .lhead .ltitle')].every(t => t.title.includes('F6 / Shift+F6')) }));

    // The mouse in between: a click on a clip or section puts the focus there
    // (the drag cancels the focus of the click), a click on Next in the guide
    // or the focus on the page leaves it — the arrow keys go on from the tab stop
    await page.waitForTimeout(200);
    out.mouse = [];
    const step = async (label, key) => {
      await page.keyboard.press(key);
      await page.waitForTimeout(150);
      out.mouse.push({ label, key, focus: await where(), ...(await sel()) });
    };
    await page.click('.clip[data-name="Bass B"]');
    await page.waitForTimeout(400);
    await step('click Bass B', 'ArrowLeft');
    await page.click('.section[data-name="Verse"] .secname');
    await page.waitForTimeout(400);
    await step('click Verse', 'ArrowRight');
    await page.evaluate(() => api('guideStart', { name: 'keyboard-areas' }, false));
    await page.waitForSelector('#guideNextBtn', { state: 'visible', timeout: 5000 });
    await page.click('#guideNextBtn');
    await page.waitForTimeout(300);
    out.guideFocus = await page.evaluate(() => document.activeElement.id);
    await step('guide Next', 'ArrowDown');
    await page.evaluate(() => api('guideStop', {}, false));
    await page.evaluate(() => document.activeElement.blur());
    await step('body', 'ArrowLeft');

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(600);
      await page.focus('.clip[data-name="Chords A"]');
      await page.keyboard.press('ArrowRight');
      await page.waitForTimeout(300);
      await shot('keyboard-clip-phone.png');
    }
  } catch (e) {
    out.errors.push(String(e).slice(0, 400));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
