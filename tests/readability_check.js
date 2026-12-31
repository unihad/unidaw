// Readability of the Flow UI (readability_flow in run_tests.py, UX review
// v0.3 findings 8, 9, 10). Opens the UI of a running unidaw instance in
// headless Chromium (playwright, NODE_PATH) at 1366x768 with the test project
// "arrange-layout" open, default layout:
// - no visible text below 11 px (a section hovered, a clip selected);
// - the LUFS readout at full opacity, its M/S/I labels at 4.5:1 when idle;
// - every button of the timeline (head, ruler, sections, track headers,
//   clip bar) has a hit area of at least 24 x 24 px (box plus ::after);
// - check boxes in the export popover and the settings dialog have a border
//   (unchecked) and a fill (checked) of at least 3:1 against the popover.
//   node tests/readability_check.js --port <port> [--shots <dir>]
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
    await page.waitForSelector('.clip', { timeout: 30000 });
    await page.waitForTimeout(600);
    // Helpers in the page: contrast of two colours, the colour behind an element
    await page.evaluate(() => {
      // Any CSS colour (also oklab()/color() from color-mix) as [r, g, b, a 0..255] via a canvas pixel
      const cx = Object.assign(document.createElement('canvas'), { width: 1, height: 1 }).getContext('2d', { willReadFrequently: true });
      const rgb = s => { cx.clearRect(0, 0, 1, 1); cx.fillStyle = '#000'; cx.fillStyle = s; cx.fillRect(0, 0, 1, 1); return [...cx.getImageData(0, 0, 1, 1).data]; };
      const lum = c => { const v = c.slice(0, 3).map(x => { x /= 255; return x <= 0.03928 ? x / 12.92 : Math.pow((x + 0.055) / 1.055, 2.4); });
        return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2]; };
      window.__contrast = (a, b) => { const [x, y] = [lum(rgb(a)), lum(rgb(b))].sort((p, q) => q - p); return Math.round((x + 0.05) / (y + 0.05) * 100) / 100; };
      window.__bgOf = el => { for (let e = el; e; e = e.parentElement) { const c = getComputedStyle(e).backgroundColor;
        if (rgb(c)[3] > 230) return c; } return 'rgb(0, 0, 0)'; };
      window.__vis = el => { const s = getComputedStyle(el); if (s.visibility === 'hidden' || s.display === 'none') return false;
        const r = el.getBoundingClientRect(); if (r.width < 1 || r.height < 1) return false;
        if (r.right < 0 || r.bottom < 0 || r.left > innerWidth || r.top > innerHeight) return false;
        let o = 1; for (let e = el; e; e = e.parentElement) o *= +getComputedStyle(e).opacity; return o > 0.01; };
      window.__desc = el => el.tagName.toLowerCase() + (el.id ? '#' + el.id : '') + (typeof el.className === 'string' && el.className.trim() ? '.' + el.className.trim().split(/\s+/).join('.') : '');
      // Visible elements with own text below 11 px
      window.__smallText = () => { const r = [];
        for (const el of document.querySelectorAll('body *')) {
          const t = [...el.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim();
          if (!t || !__vis(el)) continue;
          const fs = parseFloat(getComputedStyle(el).fontSize);
          if (fs < 11) r.push([__desc(el), t.slice(0, 24), fs]);
        }
        return r; };
      // Hit area of the visible buttons below root: box, grown by an absolute ::after
      window.__smallTargets = root => { const r = [];
        for (const el of root.querySelectorAll('button, [role=button]')) {
          if (!__vis(el)) continue;
          const b = el.getBoundingClientRect(); const a = getComputedStyle(el, '::after');
          let w = b.width, h = b.height;
          if (a.content !== 'none' && a.position === 'absolute') {
            w = Math.max(w, b.width - (parseFloat(a.left) || 0) - (parseFloat(a.right) || 0));
            h = Math.max(h, b.height - (parseFloat(a.top) || 0) - (parseFloat(a.bottom) || 0));
          }
          if (w < 23.5 || h < 23.5) r.push([__desc(el), (el.textContent || '').trim().slice(0, 10), Math.round(w), Math.round(h)]);
        }
        return r; };
      window.__checks = root => [...root.querySelectorAll('input[type=checkbox]')].filter(__vis).map(c => {
        const s = getComputedStyle(c); const bg = __bgOf(c.parentElement); const r = c.getBoundingClientRect();
        return { name: (c.closest('label, .setrow, div') || c).textContent.trim().slice(0, 20), w: Math.round(r.width), h: Math.round(r.height),
          border: __contrast(s.borderTopColor, bg), fill: c.checked ? __contrast(s.backgroundColor, bg) : null };
      });
    });
    await page.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op: 'guideStop' }) }));
    await page.waitForTimeout(300);

    // Timeline: select a section (its buttons show), then select a clip (clip bar)
    const timeline = () => page.evaluate(() => __smallTargets(document.querySelector('#linearTracks').closest('.larea')));
    out.text = await page.evaluate(() => __smallText());
    await page.click('.section .secname');
    await page.waitForSelector('.section.sel');
    await page.waitForTimeout(300);
    out.secButtons = await page.evaluate(() => document.querySelectorAll('.section .secbtn').length);
    out.textSection = await page.evaluate(() => __smallText());
    out.targetsSection = await timeline();
    await shot('readability-desktop.png');
    await page.click('.clip[data-name="Chords"]');
    await page.waitForTimeout(500);
    out.clipButtons = await page.evaluate(() => [...document.querySelectorAll('.clbtns .cbtn')].filter(__vis).length);
    out.textClip = await page.evaluate(() => __smallText());
    out.targetsClip = await timeline();
    await page.keyboard.press('Escape');

    // LUFS readout when idle: full opacity, labels 4.5:1
    out.lufs = await page.evaluate(() => { const d = document.querySelector('#lufsDisp'); let o = 1;
      for (let e = d; e; e = e.parentElement) o *= +getComputedStyle(e).opacity;
      const b = d.querySelector('b'); const bg = __bgOf(d);
      return { idle: d.classList.contains('idle'), opacity: o, label: __contrast(getComputedStyle(b).color, bg), value: __contrast(getComputedStyle(d).color, bg) }; });

    // Check boxes in the export popover (Stems checked) and the settings dialog
    await page.click('#renderBtn');
    await page.waitForSelector('#swatchPop', { timeout: 10000 });
    await page.waitForTimeout(300);
    const stems = page.locator('#swatchPop span', { hasText: /^Stems$/ }).locator('xpath=following-sibling::*[1]').locator('input').first();
    await stems.check();
    await page.waitForTimeout(400);   // colour transitions of the theme
    out.exportChecks = await page.evaluate(() => __checks(document.querySelector('#swatchPop')));
    await shot('readability-export.png');
    await stems.uncheck();
    await page.keyboard.press('Escape');
    await page.waitForTimeout(300);
    await page.click('#audioBtn');
    await page.waitForSelector('#swatchPop', { timeout: 20000 });
    await page.waitForSelector('#swatchPop input[type=checkbox]', { timeout: 10000 }).catch(() => {});
    await page.waitForTimeout(500);
    out.settingsChecks = await page.evaluate(() => __checks(document.querySelector('#swatchPop')));
    await page.keyboard.press('Escape');

    // Phone size: the page starts without errors (screenshot only)
    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(600);
      await shot('readability-phone.png');
    }
  } catch (e) {
    out.errors.push(String(e && e.stack || e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
