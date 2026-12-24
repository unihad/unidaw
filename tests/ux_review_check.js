// Small fixes of the UX review v0.3 (ux_review_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "arrange-layout" open and a second node
// "Other" branched from it (current): Space on a button
// reached with Tab toggles that button and does not play, after a mouse click
// Space plays as before; primary buttons reach 4.5:1; the × of a panel has a
// 24 px hit area; meter and LUFS readout and the song tree nodes are reachable
// by keyboard; the MIDI editor tab says how to edit an existing clip; the
// settings dialog stays narrow, has the sections Audio, OSC, MIDI sync,
// Controllers and Agent with a jump row and a label left of every field and status; guide descriptions stay inside the dialog;
// before the first treeState answers there is no start panel. Small findings:
// a track with one lane shows its clips in its own row,
// "Select a track:" without a selected track, the clip button legend once,
// the export popover buttons and batch heading, guides grouped with a
// filter field. Without a reference and a video their panels show only the
// way in with one sentence.
//   node tests/ux_review_check.js --port <port> [--shots <dir>]
// Output: one JSON line with the measured values and errors
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

// Contrast ratio of two CSS colours rgb(...) (WCAG 2.x)
function contrast (a, b) {
  const lum = s => { const c = s.match(/[\d.]+/g).slice(0, 3).map(Number).map(v => { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); });
    return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; };
  const [x, y] = [lum(a), lum(b)].sort((p, q) => q - p);
  return (x + 0.05) / (y + 0.05);
}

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
    out.loadingGone = await page.evaluate(() => !document.querySelector('#app').classList.contains('loading'));
    // Finding 23: a track with one lane shows its clips in the track row, no lane row below
    out.rows = await page.evaluate(() => [...document.querySelectorAll('#linearTracks .ltrow[data-name]')]
      .map(r => ({ name: r.dataset.name, lane: r.classList.contains('lanerow'), clips: [...r.querySelectorAll('.clip')].map(c => c.dataset.name) })));
    await shot('ux-tracks-desktop.png');
    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(600);
      await shot('ux-tracks-phone.png');
      await page.setViewportSize({ width: 1366, height: 768 });
      await page.waitForTimeout(600);
    }

    // Finding 24: no "Track –:" without a selected track, the name after a click on a header
    const refLabel = () => page.evaluate(() => ({ text: document.querySelector('.reftgt').textContent,
      none: document.querySelector('#refTrackName').classList.contains('none'),
      desc: document.querySelector('#descSide [data-side="track"]').textContent }));
    out.refNoTrack = await refLabel();
    await page.click('.ltrow[data-name="Keys"]:not(.lanerow) .ltlabel');
    await page.waitForTimeout(300);
    out.refTrack = await refLabel();
    await page.keyboard.press('Escape');   // the click also opened the track window (over the clips)
    await page.waitForTimeout(200);

    // Finding 20: the first selected clip names the clip buttons in the status line, once
    await page.click('.clip[data-name="Chords"]');
    await page.waitForTimeout(700);
    out.clipHint = await page.evaluate(() => document.querySelector('#status').textContent);
    await page.evaluate(() => say('marker'));
    await page.click('.clip[data-name="Bass line"]');
    await page.waitForTimeout(700);
    out.clipHintAgain = await page.evaluate(() => document.querySelector('#status').textContent);
    await page.keyboard.press('Escape');
    await page.waitForTimeout(200);

    // Finding 21: the export popover — no Analyze, buttons say what they write, batch under its heading
    await page.click('#renderBtn');
    await page.waitForSelector('#swatchPop', { timeout: 10000 });
    const exportBtns = () => page.evaluate(() => [...document.querySelectorAll('#swatchPop .tpbtns')].map(r => [...r.querySelectorAll('button')].map(b => b.textContent)));
    out.exportRows = await exportBtns();
    out.exportHead = await page.evaluate(() => { const h = document.querySelector('#swatchPop .exphead');
      const n = h && h.nextElementSibling; return h ? [h.textContent, n && n.textContent] : null; });
    out.exportAnalyze = await page.evaluate(() => [...document.querySelectorAll('#swatchPop button')].some(b => b.textContent.trim() === 'Analyze'));
    const stemsBox = page.locator('#swatchPop span', { hasText: /^Stems$/ }).locator('xpath=following-sibling::*[1]').locator('input').first();
    await stemsBox.check();
    out.exportStems = (await exportBtns())[0];
    await stemsBox.uncheck();
    await shot('ux-export.png');
    await page.keyboard.press('Escape');
    await page.waitForTimeout(300);

    // Space on a button reached with the keyboard: the button, not play
    await page.focus('#loopBtn');
    await page.keyboard.press('Tab');
    await page.keyboard.press('Shift+Tab');
    const loopOn = () => page.evaluate(() => document.querySelector('#loopBtn').classList.contains('on'));
    out.tabFocus = await page.evaluate(() => document.activeElement.id);
    const before = await loopOn();
    // The button follows the reply of the daemon, which comes late on a loaded
    // machine: hold the reply of the loop command back for 1 s
    const lateLoop = async (route) => {
      if (JSON.parse(route.request().postData() || '{}').op !== 'batch') return route.continue();
      const reply = await route.fetch();
      await new Promise(res => setTimeout(res, 1000));
      return route.fulfill({ response: reply });
    };
    // Wait for the change of the button, not for a fixed time
    const loopTurns = on => page.waitForFunction(v => document.querySelector('#loopBtn').classList.contains('on') === v, on, { timeout: 15000 })
      .then(() => true, () => false);
    await page.route('**/command', lateLoop);
    await page.keyboard.press('Space');
    out.spaceToggledLoop = await loopTurns(!before);
    out.spaceKeptFocus = await page.evaluate(() => document.activeElement.id);
    await page.keyboard.press('Space');   // back
    out.loopBack = await loopTurns(before);
    await page.unroute('**/command', lateLoop);
    // After a mouse click Space plays: the focus leaves the button, the button stays as it was
    await page.click('#followBtn');
    await page.click('#followBtn');
    const follow = await page.evaluate(() => document.querySelector('#followBtn').className);
    await page.keyboard.press('Space');
    await page.waitForTimeout(400);
    out.clickSpace = await page.evaluate((f) => ({ blurred: document.activeElement === document.body,
      followSame: document.querySelector('#followBtn').className === f }), follow);
    await page.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op: 'play', on: false }) }));

    // Contrast of the primary button (white text)
    const c = await page.evaluate(() => { const s = getComputedStyle(document.querySelector('#anaBtn')); return [s.color, s.backgroundColor]; });
    out.primaryContrast = Math.round(contrast(c[0], c[1]) * 100) / 100;

    // Hit area of a panel × (box plus ::after)
    out.closeHit = await page.evaluate(() => {
      const x = document.querySelector('.lclose'); const b = x.getBoundingClientRect(); const a = getComputedStyle(x, '::after');
      return { w: b.width - parseFloat(a.left) - parseFloat(a.right), h: b.height - parseFloat(a.top) - parseFloat(a.bottom) };
    });

    // Keyboard: meter, LUFS readout; a song tree node other than the current one
    out.meter = await page.evaluate(() => ['#mainMeter', '#lufsDisp'].map(s => { const e = document.querySelector(s); return [e.tabIndex, e.getAttribute('role')]; }));
    // the test made a second node "Other" before the page opened
    await page.waitForFunction(() => document.querySelectorAll('.node').length >= 2, null, { timeout: 10000 });
    out.nodes = await page.evaluate(() => [...document.querySelectorAll('.node')].map(n => ({ current: n.classList.contains('current'), tab: n.tabIndex, role: n.getAttribute('role') })));
    const other = page.locator('.node:not(.current)').first();
    await other.focus();
    // a rebuild of the tree (every tree load) keeps the focus on the node
    out.nodeFocusKept = await page.evaluate(() => {
      const id = document.activeElement.dataset.node; renderTree();
      return document.activeElement.matches('#tree .node') && document.activeElement.dataset.node === id;
    });
    await page.keyboard.press('Enter');
    await page.waitForFunction(() => { const c = document.querySelector('.node.current .nlabel'); return c && c.textContent !== 'Other'; }, null, { timeout: 10000 })
      .then(() => { out.enterChecksOut = true; }, () => { out.enterChecksOut = false; });

    // MIDI editor tab: empty state names the double click
    await page.click('.docktab[data-tab="notes"]');
    await page.waitForTimeout(300);
    out.notesHint = await page.evaluate(() => document.querySelector('#prEditInfo').textContent);
    await shot('ux-notes-hint.png');
    await page.click('.docktab[data-tab="routing"]');

    // Audio settings popover stays narrow (the Push 2 picture used to stretch it)
    await page.click('#audioBtn');
    await page.waitForSelector('#swatchPop', { timeout: 20000 });
    await page.waitForTimeout(500);
    out.audioWidth = await page.evaluate(() => Math.round(document.querySelector('#swatchPop').getBoundingClientRect().width));
    // Settings dialog: four sections with a heading, a jump row, a label left
    // of every field and status value (the lone "Off" under "Allow from")
    await page.waitForSelector('#swatchPop #mackieStatus', { timeout: 10000 }).catch(() => {});
    await page.waitForSelector('#swatchPop #oscRows .setval', { timeout: 10000 }).catch(() => {});
    out.settings = await page.evaluate(() => {
      const p = document.querySelector('#swatchPop');
      const labels = [...p.querySelectorAll('section.setsec span:not(.setval)')].filter(l => l.textContent.trim() && l.getBoundingClientRect().width);
      const lone = [];
      for (const v of p.querySelectorAll('section.setsec .setval, section.setsec select, section.setsec input')) {
        const r = v.getBoundingClientRect();
        if (!r.width) continue;
        const has = labels.some(l => { const q = l.getBoundingClientRect(); return q.right <= r.left && q.bottom > r.top && q.top < r.bottom; });
        if (!has) lone.push(v.id || v.name || v.textContent.slice(0, 30));
      }
      return { head: p.querySelector('.pophead .poptitle').textContent,
               secs: [...p.querySelectorAll('section.setsec')].map(s => [s.id, s.querySelector('h3').textContent]),
               nav: [...p.querySelectorAll('.setnav button')].map(b => b.textContent),
               oscStatus: (p.querySelector('#oscRows .setval') || {}).textContent || null,
               lone };
    });
    await page.click('#swatchPop .setnav button[data-sec="setControllers"]');
    await page.waitForTimeout(300);
    out.settingsJump = await page.evaluate(() => {
      const p = document.querySelector('#swatchPop').getBoundingClientRect();
      const s = document.querySelector('#setControllers').getBoundingClientRect();
      return s.top >= p.top && s.top < p.bottom - 20;
    });
    await shot('ux-audio.png');
    await page.keyboard.press('Escape');
    await page.waitForTimeout(300);

    // Guides: every description inside its entry
    await page.click('#guideBtn');
    await page.waitForTimeout(800);
    out.guides = await page.evaluate(() => {
      const l = document.querySelector('#guideList'); const lr = l.getBoundingClientRect();
      const bs = [...l.querySelectorAll('button')];
      return { count: bs.length, cut: bs.filter(b => b.scrollWidth > b.clientWidth + 1 || b.scrollHeight > b.clientHeight + 1 || b.getBoundingClientRect().right > lr.right + 1).length };
    });
    // Finding 18: headings per group, no "· test project", the filter field narrows the list
    const guideView = () => page.evaluate(() => {
      const shown = e => e.style.display !== 'none';
      const l = document.querySelector('#guideList');
      return { heads: [...l.querySelectorAll('.ghead')].filter(shown).map(h => h.textContent),
               guides: [...l.querySelectorAll('button')].filter(shown).map(b => b.dataset.guide),
               tagged: [...l.querySelectorAll('button')].filter(b => b.textContent.includes('test project')).length,
               none: (document.querySelector('#guideNone') || {}).textContent || '' };
    });
    out.guideGroups = await guideView();
    await page.fill('#guideFilter', 'push');
    out.guideFilter = await guideView();
    await page.fill('#guideFilter', 'zzqx');
    out.guideFilterNone = await guideView();
    await page.fill('#guideFilter', '');
    await shot('ux-guides.png');
    await page.keyboard.press('Escape');

    // Empty side column: Reference and Video show only their way in with one
    // sentence; with a reference the whole form is back. A guide step on
    // Compare without a reference lights up Load….
    const sideState = () => page.evaluate(() => {
      const vis = s => { const e = document.querySelector(s); return !!e && e.getClientRects().length > 0; };
      const ids = ['#refPick', '#refLoad', '#capBtn', '#refEmpty', '#refChip', '#refSrc', '#refParts', '#refStart', '#refBpm',
                   '#refCompare', '#refVoiceBtn', '#refDescMenu', '#refPartMenu', '#refMakeMenu', '#videoLoad', '#videoEmpty', '#videoBox', '#videoFields'];
      return { shown: ids.filter(vis), refH: Math.round(document.querySelector('#refStrip').getBoundingClientRect().height),
               videoH: Math.round(document.querySelector('#videoStrip').getBoundingClientRect().height),
               refText: document.querySelector('#refEmpty').textContent, videoText: document.querySelector('#videoEmpty').textContent };
    });
    await page.evaluate(() => { showComponent('reference'); showComponent('video'); });
    await page.waitForTimeout(300);
    out.sideEmpty = await sideState();
    await shot('ux-side-empty.png');
    await page.evaluate(() => api('guideStart', { title: 'Where: compare-reference', steps: [{ place: 'compare-reference', text: 'Compare here.' }] }, false));
    await page.evaluate(() => refresh());
    await page.waitForTimeout(800);
    out.guideOnLoad = await page.evaluate(() => (document.querySelector('.guideHi') || {}).id || null);
    await page.evaluate(() => api('guideStop', {}, false));
    // A reference of the project must be a real file: render the song once
    await page.evaluate(async () => { const f = '/tmp/ux-review-reference-' + Date.now() + '.wav';
                                      await api('render', { file: f }, false); await useReferenceFile(f); });
    await page.waitForTimeout(300);
    out.sideFull = await sideState();
    await shot('ux-side-full.png');
    await page.evaluate(async () => { for (const r of refList.slice()) await api('removeReference', { reference: r.id }, false);
                                      localStorage.clear(); await loadRefList(); });

    // Loading: treeState answers late — no start panel in the meantime
    await page.route('**/command', async (route) => {
      if ((route.request().postData() || '').includes('"treeState"')) await new Promise(res => setTimeout(res, 2000));
      route.continue();
    });
    await page.reload();
    await page.waitForTimeout(700);
    out.duringLoad = await page.evaluate(() => ({ loading: document.querySelector('#app').classList.contains('loading'),
      hero: getComputedStyle(document.querySelector('#seedPanel .hero')).visibility }));
    await page.waitForFunction(() => !document.querySelector('#app').classList.contains('loading'), null, { timeout: 15000 });
    await page.waitForTimeout(300);
    out.afterLoad = await page.evaluate(() => ({ noproject: document.querySelector('#app').classList.contains('noproject') }));
    await page.unroute('**/command');
  } catch (e) {
    out.errors.push(String(e).slice(0, 400));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
