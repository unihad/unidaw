// Op parameters in the Flow UI (fine_controls_flow in run_tests.py): every
// control that got a field for a parameter only the API knew before sends it.
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) at 1366x768 with the test project "fine-controls" open and one
// reference in it. Long or library-writing ops (To MIDI, Match, Tune, Repeats,
// saveRecipe, findSamples, presets of all plugins) are answered here; the
// others run in the daemon.
//   node tests/fine_controls_check.js --port <port> [--shots <dir>]
// Output: one JSON line { sent: {name: params}, seen: {…}, small, errors }
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');
const url = `http://127.0.0.1:${port}/ui`;

const STUB = {
  addMidiFromAudio: { ok: false, error: 'stub' }, audioToMidi: { ok: false, error: 'stub' },
  matchSound: { ok: false, error: 'stub' }, tuneSound: { ok: false, error: 'stub' }, saveRecipe: { ok: false, error: 'stub' },
  pickInstrument: { ok: false, error: 'stub' },
  findRepeats: { ok: true, part: { start: 0, end: 4 }, repeats: [{ start: 4, end: 8, similarity: 0.97, levelDb: 0, playing: ['bass', 'drums'] }], hints: [] },
  findSamples: { ok: true, samples: [], total: 0, analyzed: 3, notAnalyzed: 5 },
};

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], sent: {}, seen: {}, small: [] };
  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { if (!sessionStorage.getItem('x')) { localStorage.clear(); localStorage.setItem('dawd.clipBarHint', '1'); sessionStorage.setItem('x', '1'); } } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    const log = [];
    await page.route('**/command', async route => {
      let b = {};
      try { b = JSON.parse(route.request().postData() || '{}'); } catch (e) {}
      log.push(b);
      // Presets of all plugins: the catalogs, answered by the daemon
      if (STUB[b.op]) return route.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify(STUB[b.op]) });
      return route.continue();
    });
    // Runs fn and returns the params of the first command `op` it sends
    const catchOp = async (name, op, fn, pred = () => true) => {
      const k = log.length;
      await fn();
      const until = Date.now() + 20000;
      while (Date.now() < until) {
        const hit = log.slice(k).find(x => x.op === op && pred(x));
        if (hit) { const { op: _, ...p } = hit; out.sent[name] = p; break; }
        await page.waitForTimeout(50);
      }
      if (!out.sent[name]) out.errors.push(name + ': no ' + op + ' — status: ' + await page.evaluate(() => (document.querySelector('#statusbar') || {}).textContent));
      await page.waitForTimeout(400);
    };
    // Redraws replace the elements: scroll in one step
  const see = async sel => { await page.waitForSelector(sel); await page.evaluate(q => document.querySelector(q).scrollIntoView({ block: 'center', inline: 'nearest' }), sel); };
  const shot = async name => { if (shots) await page.screenshot({ path: path.join(shots, 'fine-controls-' + name + '.png') }); };
    // Height of the new controls (at most 30 px) and inside the window
    const measure = async (sels) => out.small.push(...await page.evaluate(list => list.map(s => {
      const e = document.querySelector(s);
      if (!e) return { s, missing: true };
      const r = e.getBoundingClientRect();
      return { s, h: Math.round(r.height), w: Math.round(r.width), inside: r.left >= 0 && r.right <= innerWidth + 1, font: parseFloat(getComputedStyle(e).fontSize) };
    }), sels));
    const enter = async (sel, v) => { await page.fill(sel, v); await page.keyboard.press('Enter'); };

    await page.goto(url);
    await page.waitForSelector('.clip[data-name="Pluck loop"]', { timeout: 30000 });
    await page.evaluate(() => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify({ op: 'guideStop' }) }));
    await page.waitForTimeout(800);

    // Tempo of a track
    await page.click('.ltrow[data-name="Drums"] .ltname');
    await page.selectOption('#anaTarget', 'track');
    await page.selectOption('#anaRange', 'whole');
    await catchOp('tempo', 'detectTempo', () => page.click('#anaTempoBtn'));
    await page.waitForSelector('#aList .tempobars', { timeout: 30000 });
    out.seen.tempo = await page.evaluate(() => { const r = document.querySelector('#aList .tempobars').closest('.reftempo'); return [r.querySelector('b').textContent, r.querySelector('.tempobars').textContent]; });
    await measure(['#anaTempoBtn']);
    await shot('tempo');

    // Reference: range, repeats with stems, To MIDI, Match and Tune
    await page.fill('#refStart', '0'); await page.keyboard.press('Tab');
    await page.fill('#refEnd', '4'); await page.keyboard.press('Tab');
    await page.waitForTimeout(300);
    await page.evaluate(() => { refEntry().stemFiles = { drums: '/x/drums.wav', bass: '/x/bass.wav' }; });
    await page.click('#refPartMenu');
    await catchOp('repeats', 'findRepeats', () => page.click('#refRepeatsBtn'));
    out.seen.repeats = await page.evaluate(() => (document.querySelector('#aList .refhints li') || {}).textContent);

    await page.click('#refMakeMenu');
    await page.selectOption('#refMidiMode', 'bass');
    await page.selectOption('#refMidiInto', 'Keys');
    await page.fill('#refMidiLo', 'E1');
    await page.fill('#refMidiHi', '55');
    await measure(['#refMidiLo', '#refMidiHi', '#refMidiInto']);
    await shot('to-midi');
    await catchOp('toMidi', 'addMidiFromAudio', () => page.click('#refMidiBtn'));
    // No room on that track: the way in the UI, not the op's parameter
    const answer = STUB.addMidiFromAudio;
    STUB.addMidiFromAudio = { ok: false, error: "overlaps 'x' (0.0-4.0 s) on Keys.1 — delete/trim it first, or newLane: true for a new lane (a take; it mutes the other lanes)" };
    await page.click('#refMakeMenu');
    await page.click('#refMidiBtn');
    await page.waitForFunction(() => /overlaps/.test(document.querySelector('#status').textContent), null, { timeout: 10000 });
    out.seen.toMidiOverlap = await page.evaluate(() => document.querySelector('#status').textContent);
    STUB.addMidiFromAudio = answer;
    await page.click('#refMakeMenu');
    await page.fill('#refMidiLo', 'H9');
    let k = log.length;
    await page.click('#refNotesBtn');
    await page.waitForTimeout(400);
    out.seen.badNote = [log.slice(k).filter(x => x.op === 'audioToMidi').length, await page.evaluate(() => document.querySelector('#statusbar').textContent)];
    await page.click('#refMakeMenu');
    await page.fill('#refMidiLo', '');
    await catchOp('notesOnly', 'audioToMidi', () => page.click('#refNotesBtn'));

    await page.click('.ltrow[data-name="Keys"] .ltname');
    await page.click('#refSoundMenu');
    await page.fill('#matchCandidates', '30');
    await page.selectOption('#matchRole', 'pad');
    await page.fill('#tuneSeconds', '240');
    await page.fill('#tuneParams', 'Filter Cutoff, Amp Attack');
    await measure(['#refSoundMenu', '#matchCandidates', '#matchRole', '#tuneSeconds', '#tuneParams']);
    await shot('match-tune');
    await page.keyboard.press('Escape');
    await catchOp('match', 'matchSound', () => page.click('#refMatchBtn'));
    await catchOp('tune', 'tuneSound', () => page.click('#refTuneBtn'));

    // Phase of the LFO on the volume of Keys
    const ph = '.autorow[data-name="Keys"] .lfophase';
    if (!await page.locator(ph).count()) await page.click('.ltrow[data-name="Keys"] .autobtn');
    await see(ph);
    await measure([ph]);
    out.seen.lane = await page.evaluate(() => { const l = document.querySelector('.autorow[data-name="Keys"] .ltlabel'); return l.scrollWidth - l.clientWidth; });
    await catchOp('phase', 'setModifier', () => enter(ph, '0.75'));
    await shot('phase');

    // Sampler: name, pan, root, length; filter of the search
    if (!await page.locator('#processStrip').isVisible()) await page.locator('.docktab[data-tab="routing"]').first().click();
    await page.locator('.chain[data-name="Drums"] .slot[data-name="Kit"] .sname').first().click();
    await page.waitForSelector('#sampleQuery', { timeout: 15000 });
    const opt = n => `.sampleopts[data-name="${n}"] `;
    await page.locator('.samplerow[data-name="kick"] button[title^="Gain"]').click();
    await page.waitForSelector(opt('kick') + 'input[name="pan"]');
    for (const [key, v] of [['pan', '-0.5'], ['root', '40'], ['length', '0.12']])
      await catchOp('sample_' + key, 'setSamples', () => enter(opt('kick') + `input[name="${key}"]`, v), x => !!x.update);
    await catchOp('sample_name', 'setSamples', () => enter(opt('kick') + 'input[name="name"]', 'thud'), x => !!x.update);
    await page.waitForSelector(opt('thud') + 'input[name="name"]', { timeout: 10000 });
    await see(opt('thud') + 'input[name="name"]');
    await shot('sample');
    await page.fill('#sampleQuery', 'house kick');
    await catchOp('findSamples', 'findSamples', () => page.selectOption('.samplefilter [data-filter="shot"]', 'one'), x => x.oneShot !== undefined);
    await catchOp('findSamplesKind', 'findSamples', () => page.selectOption('.samplefilter [data-filter="category"]', 'kick'), x => !!x.category);
    await see('.samplefilter');
    await measure(['.samplefilter [data-filter="shot"]', '.samplefilter [data-filter="category"]']);
    await shot('sample-filter');

    // The same filter in the global search on samples (works without a sampler)
    await page.keyboard.press('Control+k');
    await page.click('#paletteScopes button[data-scope="sample"]');
    await page.fill('#paletteInput', 'open hat');
    await catchOp('paletteFilter', 'search', () => page.selectOption('#paletteScopes [data-filter="category"]', 'hihat'), x => x.filter && x.filter.category === 'hihat');
    await measure(['#paletteScopes [data-filter="shot"]', '#paletteScopes [data-filter="category"]']);
    await shot('search-samples');
    await page.selectOption('#paletteScopes [data-filter="shot"]', '');
    await page.selectOption('#paletteScopes [data-filter="category"]', '');
    await page.keyboard.press('Escape');
    await page.waitForFunction(() => !document.querySelector('#paletteDlg').open);

    // Presets of every plugin in the card of the 4OSC on Keys
    await page.evaluate(() => { const t = lastState.trackList.find(x => x.name === 'Keys'); return toggleParams(t.routes[0].id); });
    await page.waitForSelector('.presetbar .pall', { timeout: 15000 });
    await catchOp('presetsAll', 'findPresets', () => page.click('.presetbar .pall'), x => x.plugin === undefined);
    await page.fill('.presetbar input[type=search]', 'warm');
    await page.waitForTimeout(900);
    // a fresh instance still reads its plugin list
    await page.waitForFunction(() => document.querySelector('.presetbar .pclass').length > 1, null, { timeout: 10000 }).catch(() => {});
    const cls = await page.evaluate(() => [...document.querySelector('.presetbar .pclass').options].map(o => o.value));
    out.seen.classes = cls;
    if (cls.length > 1) {   // no preset catalog without an installed plugin
      const want = cls.includes('pad') ? 'pad' : cls[1];
      await catchOp('presetsClass', 'findPresets', () => page.selectOption('.presetbar .pclass', want), x => !!x.class);
      // under load the old list is still there when the request is out: wait for the answer
      await page.waitForFunction(c => { const o = [...document.querySelector('.presetbar select:not(.pclass)').options]; return o.length && o.every(x => x.textContent.endsWith(' · ' + c)); }, want, { timeout: 20000 });
      out.seen.preset = await page.evaluate(() => { const o = document.querySelector('.presetbar select:not(.pclass)').selectedOptions[0]; return o ? o.textContent : ''; });
    }
    await see('.presetbar');
    await measure(['.presetbar .pall', '.presetbar .pclass']);
    await shot('presets');
    if (cls.length > 1) await catchOp('presetLoad', 'pickInstrument', () => page.locator('.presetbar button', { hasText: /^Load$/ }).click());

    // Clip settings: warp markers as a list, mode
    await see('.clip[data-name="Pluck loop"]');
    const c = await page.locator('.clip[data-name="Pluck loop"]').boundingBox();
    await page.mouse.dblclick(c.x + c.width / 3, c.y + c.height / 2);
    await page.click('#aeProps');
    const wl = '.clippop textarea.warplist';
    await page.waitForSelector(wl);
    await page.fill(wl, 'nonsense');
    k = log.length;
    await page.locator('.clippop button.primary').click();
    await page.waitForTimeout(300);
    out.seen.badWarp = [log.slice(k).filter(x => x.op === 'warpClip').length, await page.locator(wl).isVisible()];
    await page.fill(wl, '0 = 0');
    await page.locator(wl).focus();
    await page.keyboard.press('End');
    await page.keyboard.press('Enter');
    await page.keyboard.type('2 = 5');
    await page.locator('.clippop select[title^="How warped"]').selectOption('melodic');
    await see(wl);
    await shot('warp-list');
    await catchOp('warp', 'warpClip', () => page.locator('.clippop button.primary').click());
    await page.waitForFunction(() => { const t = lastState.trackList.flatMap(x => x.clips).find(x => x.name === 'Pluck loop'); return t && t.warp; }, null, { timeout: 15000 }).catch(() => {});
    await page.waitForTimeout(500);
    // Opened again without a change: Apply sends no warpClip
    await page.click('#aeProps');
    await page.waitForSelector(wl);
    out.seen.warpList = await page.inputValue(wl);
    k = log.length;
    await page.locator('.clippop button.primary').click();
    await page.waitForTimeout(500);
    out.seen.warpAgain = log.slice(k).filter(x => x.op === 'warpClip').length;

    // Recipe: notes and chosen plugins
    await page.click('.ltrow[data-name="Keys"] .ltname');
    await page.waitForTimeout(500);
    await page.keyboard.press('Escape');   // the window of the track
    await page.evaluate(() => showComponent('recipes'));
    await page.click('#recipeSaveBtn');
    await page.waitForSelector('.recipepop');
    await page.locator('.recipepop textarea[title^="Notes"]').fill('kick 117 Hz');
    await page.locator('.recipepop select').nth(1).selectOption('modules');
    await page.locator('.recipepop .rpmods input').first().check();
    await shot('recipe');
    out.seen.recipeFrom = await page.evaluate(() => [...document.querySelectorAll('.recipepop select')[1].options].map(o => o.textContent));
    out.seen.recipePop = await page.evaluate(() => { const r = document.querySelector('.recipepop').getBoundingClientRect(); return r.top >= 0 && r.bottom <= innerHeight + 1; });
    await catchOp('recipe', 'saveRecipe', () => page.locator('.recipepop button.primary').click());
    await page.keyboard.press('Escape');

    // New MIDI clip behind the end of the song
    await page.click('.ltrow[data-name="Keys"] .ltname');
    await page.evaluate(() => { closeClipEdit(); showComponent('notes'); prOpen = true; drawPianoRoll(); });
    await page.waitForSelector('#prStart', { state: 'visible' });
    await enter('#prStart', 'bar 7');
    out.seen.start = await page.inputValue('#prStart');
    await measure(['#prStart']);
    const g = await page.locator('#prWrap').boundingBox();
    await page.mouse.click(g.x + 80, g.y + 30);
    await page.waitForTimeout(200);
    await shot('start');
    await catchOp('midiClip', 'addMidiClip', () => page.click('#prAddBtn'));
    await page.waitForTimeout(1200);
    out.seen.startAfter = await page.inputValue('#prStart');
    out.seen.sections = await page.evaluate(() => lastState.sections.map(x => ({ name: x.name, start: x.start })));

    // New MIDI clip on the first beat of a section whose start is no whole
    // microsecond (4 bars at 104 BPM = 9.2307692… s)
    await page.evaluate(async () => { await api('updateSection', { name: 'Section 1', bpm: 104 }); await refresh(); });
    await page.waitForFunction(() => lastState.sections[1].start > 9, null, { timeout: 10000 });
    out.seen.border = await page.evaluate(() => { const x = lastState.sections[1]; return { name: x.name, start: x.start }; });
    await page.evaluate(() => { closeClipEdit(); prOpen = true; drawPianoRoll(); });
    await page.waitForSelector('#prStart', { state: 'visible' });
    await enter('#prStart', out.seen.border.name + ' 1.1');
    await page.mouse.click(g.x + 80, g.y + 30);
    await page.waitForTimeout(200);
    await catchOp('borderClip', 'addMidiClip', () => page.click('#prAddBtn'));
    await page.waitForFunction(() => prStartAt === null, null, { timeout: 10000 });
    out.seen.borderStatus = await page.evaluate(() => document.querySelector('#status').textContent);

    // The same place again is taken: refused with the way in the UI
    await page.waitForTimeout(800);
    await page.evaluate(() => { closeClipEdit(); prOpen = true; drawPianoRoll(); });
    await enter('#prStart', out.seen.border.name + ' 1.1');
    await page.mouse.click(g.x + 80, g.y + 30);
    await page.waitForTimeout(200);
    await catchOp('overlapClip', 'addMidiClip', () => page.click('#prAddBtn'));
    await page.waitForFunction(() => /overlaps/.test(document.querySelector('#status').textContent), null, { timeout: 10000 });
    out.seen.overlapStatus = await page.evaluate(() => document.querySelector('#status').textContent);

    if (shots) {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(700);
      await shot('phone');
    }
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
