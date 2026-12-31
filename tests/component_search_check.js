// Search in components (component_search_flow in run_tests.py). Opens the UI
// of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// with the test project "component-search" open; the preset "Warm Component
// Keys", the recipe "Component search keys" and a sample library with
// "snare-brush soft" are there. Every component search goes through the op
// search with its scope and shows the hits the global search shows for it:
// song tree (⌕ → nodes, Enter continues there), new MIDI track (Search
// instruments… is a field: typing narrows the list and starts no shortcut,
// Enter takes the first hit; ⌕ next to it → only instruments), + Add plugin…
// (⌕ Search plugins…, Enter adds the module), the chip All leaves the
// component, presets of a module, sampler library, recipe catalogue (and ⌕
// next to it opens the palette with the same words and their scope).
//   node tests/component_search_check.js --port <port> [--shots <dir>]
// Output: one JSON line {steps: {...}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { steps: {}, errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                  'listAutomatable', 'guideStatus', 'guideState', 'search', 'routing', 'listViews', 'getView', 'clipPeaks', 'clipNotes',
                  'liveAnalyzer', 'agentStatus', 'push2', 'recipeInfo', 'listPlugins', 'listParameters', 'listSamples', 'pluginInfo',
                  'findPresets', 'findRecipes', 'findSamples', 'sampleLibraries', 'pluginSettings', 'listModifiers'];
    const searches = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'search') searches.push(body);
      if (['findPresets', 'findRecipes', 'findSamples'].includes(body.op) && body.query) out.ownSearch = (out.ownSearch || []).concat(body.op);
      if (!POLL.includes(body.op)) sent.push(body);
    });
    const isOpen = () => page.evaluate(() => !!document.querySelector('#paletteDlg').open);
    const palette = () => page.evaluate(() => ({
      label: document.querySelector('#paletteDlg').label,
      scope: (document.querySelector('#paletteScopes button.on') || {}).dataset?.scope,
      query: document.querySelector('#paletteInput').value,
      // without the last hit "Ask the agent" (a request in words, not a hit of the search)
      hits: [...document.querySelectorAll('#paletteList .phit:not([data-kind="agent"])')].map(r => r.dataset.kind + ':' + r.dataset.title),
    }));
    // What the global search finds with this scope (and the component's params)
    const global = (params) => page.evaluate(async (p) => {
      const r = await api('search', p, false);
      return (r.groups || []).flatMap(g => g.hits.map(h => g.kind + ':' + h.title));
    }, params);
    // Type into the open palette, wait for a hit, Enter on it; ops sent by it
    const typeAndPick = async (words, kind, title, params, wait = 1200, shot) => {
      await page.waitForFunction(() => document.activeElement && document.activeElement.id === 'paletteInput', null, { timeout: 5000 });
      await page.keyboard.type(words);
      const sel = '#paletteList .phit[data-kind="' + kind + '"][data-title="' + title + '"]';
      await page.waitForSelector(sel, { timeout: 15000 });
      await page.waitForTimeout(300);
      const p = await palette();
      const g = await global({ query: words, limit: 20, ...params });
      const idx = await page.evaluate(s => [...document.querySelectorAll('#paletteList .phit')].indexOf(document.querySelector(s)), sel);
      for (let i = 0; i < idx; i++) await page.keyboard.press('ArrowDown');
      if (shot) await page.screenshot({ path: shot });
      const k = sent.length;
      await page.keyboard.press('Enter');
      await page.waitForTimeout(wait);
      return { ...p, same: JSON.stringify(p.hits) === JSON.stringify(g), global: g, ops: sent.slice(k), open: await isOpen() };
    };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('.ltrow[data-name="Keys"]', { timeout: 30000 });
    await page.waitForTimeout(800);

    // 1. Song tree: ⌕ searches the nodes, Enter continues at First idea
    await page.click('#treeSearchBtn');
    await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
    out.steps.tree = await typeAndPick('first', 'node', 'First idea', { scope: ['node'] }, 2500, shots && shots + '/desktop-tree.png');
    out.steps.tree.current = await page.evaluate(() => tree && (tree.nodes.find(n => n.id === tree.current) || {}).label);

    // 2a. New MIDI track: the open list takes the typing (R = record, L = loop, F = follow
    // are shortcuts of the page) — the hits of the search in the list, Enter takes the first
    const listed = () => page.evaluate(() => [...document.querySelectorAll('#swatchPop .instrlist button')].map(b => b.textContent));
    const openList = async () => {
      await page.click('#addMidiBtn');
      await page.waitForSelector('#swatchPop .instrlist button:not([disabled])', { timeout: 60000 });
    };
    const flags = () => page.evaluate(() => JSON.stringify([followPlay, playOn, !!(lastState.loop || {}).looping]));
    const inst = { scope: ['plugin'], filter: { class: 'instrument' }, limit: 50 };
    const field = out.steps.instrumentField = {};
    await openList();
    field.focus = await page.evaluate(() => document.activeElement.id);
    field.all = await listed();
    const box0 = await page.locator('#instrQuery').boundingBox();
    const flags0 = await flags(), sent0 = sent.length;
    await page.keyboard.type('trellis', { delay: 40 });
    await page.waitForFunction(() => document.querySelectorAll('#swatchPop .instrlist button').length === 1, null, { timeout: 15000 });
    field.typed = { value: await page.inputValue('#instrQuery'), list: await listed(), global: await global({ query: 'trellis', ...inst }) };
    const box1 = await page.locator('#instrQuery').boundingBox();
    field.still = Math.abs(box0.x - box1.x) < 1 && Math.abs(box0.y - box1.y) < 1;
    if (shots) await page.screenshot({ path: shots + '/desktop-instrument-field.png' });
    // Words nothing has, then the empty field: the whole list again
    await page.fill('#instrQuery', 'zzqx');
    await page.waitForSelector('#swatchPop .instrlist .dim', { timeout: 15000 });
    field.none = await page.evaluate(() => document.querySelector('#swatchPop .instrlist').textContent);
    await page.fill('#instrQuery', '');
    await page.waitForFunction(n => document.querySelectorAll('#swatchPop .instrlist button').length === n, field.all.length, { timeout: 15000 });
    // The focus on the page (click on the title) or on a row: typing still goes into the field
    await page.click('#swatchPop > span');
    const blurred = await page.evaluate(() => document.activeElement.id !== 'instrQuery');
    await page.keyboard.type('rl');
    field.page = { blurred, value: await page.inputValue('#instrQuery') };
    await page.fill('#instrQuery', '');
    await page.waitForFunction(n => document.querySelectorAll('#swatchPop .instrlist button').length === n, field.all.length, { timeout: 15000 });
    await page.keyboard.press('ArrowDown');
    const onRow = await page.evaluate(() => document.activeElement.matches('.instrlist button'));
    await page.keyboard.type('f');
    field.row = { onRow, value: await page.inputValue('#instrQuery') };
    field.quiet = { ops: sent.slice(sent0).map(o => o.op), flags: (await flags()) === flags0 };
    await page.keyboard.press('Escape');
    field.closed = await page.evaluate(() => !document.querySelector('#swatchPop'));
    // Enter right after the last letter takes the hit of these words
    await openList();
    const sent1 = sent.length;
    await page.keyboard.type('trellis');
    await page.keyboard.press('Enter');
    await page.waitForFunction(() => !document.querySelector('#swatchPop'), null, { timeout: 15000 });
    await page.waitForTimeout(2000);
    field.ops = sent.slice(sent1);
    // The list of an existing track: Esc closes it and leaves the track window open
    await page.click('.ltrow[data-name="Keys"]:not(.lanerow) .ltlabel');
    await page.click('#trackWinInstr');
    await page.waitForSelector('#instrQuery', { timeout: 5000 });
    if (shots) await page.screenshot({ path: shots + '/desktop-instrument-replace.png' });
    await page.keyboard.press('Escape');
    field.trackWin = await page.evaluate(() => !document.querySelector('#swatchPop') && !!document.querySelector('#trackWin'));
    await page.keyboard.press('Escape');

    // 2b. ⌕ next to the field: the palette, only instruments, Enter creates the track
    await page.click('#addMidiBtn');
    await page.waitForSelector('#instrSearchBtn', { timeout: 5000 });
    await page.click('#instrSearchBtn');
    await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
    out.steps.instrument = await typeAndPick('4osc', 'plugin', '4OSC', { scope: ['plugin'], filter: { class: 'instrument' } }, 2000,
                                           shots && shots + '/desktop-instrument.png');
    out.steps.instrument.classes = searches.length ? searches[searches.length - 1].filter : null;

    // 3. + Add plugin…: ⌕ Search plugins…, Enter adds Delay as a module
    await page.evaluate(() => showComponent('routing'));
    await page.waitForSelector('#addPluginSel', { state: 'visible', timeout: 10000 });
    await page.selectOption('#addPluginSel', 'search');
    await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
    out.steps.plugin = await typeAndPick('delay', 'plugin', 'Delay', { scope: ['plugin'] }, 2000);
    out.steps.plugin.pickerReset = await page.evaluate(() => document.querySelector('#addPluginSel').value);

    // 4. The chip All leaves the component: global search with the same words
    await page.selectOption('#addPluginSel', 'search');
    await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
    await page.keyboard.type('keys');
    await page.waitForSelector('#paletteList .phit[data-kind="plugin"], #paletteFoot', { timeout: 10000 });
    await page.click('#paletteScopes button[data-scope="all"]');
    await page.waitForSelector('#paletteList .phit[data-kind="track"][data-title="Keys"]', { timeout: 15000 });
    await page.waitForTimeout(300);
    out.steps.all = await palette();
    await page.keyboard.press('Escape');
    await page.waitForTimeout(300);

    // 5. Presets of the module Keys Synth: the list is what the search finds for this module
    const keysSynth = await page.evaluate(() => ((lastState.routing || {}).plugins || []).find(p => p.label === 'Keys Synth').id);
    await page.evaluate(id => toggleParams(id), keysSynth);
    const pq = '.plugcard .presetbar input[type="search"]';
    await page.waitForSelector(pq, { timeout: 10000 });
    await page.fill(pq, 'warm component');
    await page.waitForFunction(() => [...document.querySelectorAll('.plugcard .presetbar select:not(.pclass) option')].some(o => o.textContent.includes('Warm Component Keys')),
                               null, { timeout: 10000 });
    const presetList = await page.evaluate(() => [...document.querySelectorAll('.plugcard .presetbar select:not(.pclass) option')].map(o => 'preset:' + JSON.parse(o.value).name));
    const presetGlobal = await global({ query: 'warm component', scope: ['preset'], plugin: keysSynth, limit: 50 });
    const k = sent.length;
    await page.click('.plugcard .presetbar button:text-is("Load")');
    await page.waitForTimeout(1200);
    out.steps.preset = { list: presetList, global: presetGlobal, same: JSON.stringify(presetList) === JSON.stringify(presetGlobal),
                         ops: sent.slice(k).map(o => o.op), search: searches.filter(s => s.scope === 'preset').slice(-1)[0] };
    // ⌕ next to the field: the palette with the same words, narrowed to presets of this module
    await page.click('.plugcard .presetbar button.icon');
    await page.waitForSelector('#paletteList .phit[data-kind="preset"][data-title="Warm Component Keys"]', { timeout: 15000 });
    await page.waitForTimeout(300);
    out.steps.preset.palette = await palette();
    out.steps.preset.paletteSearch = searches.filter(s => Array.isArray(s.scope) && s.scope[0] === 'preset').slice(-1)[0];
    await page.keyboard.press('Escape');
    await page.waitForTimeout(300);
    // The list shows the preset name whole, docked at 1366x768 and on the phone
    const listSize = async name => {
      const box = page.locator('.plugcard .presetbar select:not(.pclass)');
      await box.scrollIntoViewIfNeeded();
      if (shots) await page.screenshot({ path: shots + '/' + name + '-preset-list.png' });
      return box.evaluate(sel => {
        const cs = getComputedStyle(sel), g = document.createElement('canvas').getContext('2d');
        g.font = cs.font;
        const r = sel.getBoundingClientRect(), bar = sel.closest('.presetbar').getBoundingClientRect();
        // room for the text: without padding and the arrow (up to 20 px, drawn inside the content box)
        const room = sel.clientWidth - parseFloat(cs.paddingLeft) - parseFloat(cs.paddingRight) - 20;
        return { w: Math.round(r.width), bar: Math.round(bar.width), room: Math.round(room), text: sel.selectedOptions[0].textContent,
                 need: Math.ceil(g.measureText(sel.selectedOptions[0].textContent).width), inside: r.left >= 0 && r.right <= innerWidth + 0.5 };
      });
    };
    out.steps.presetList = { desktop: await listSize('desktop') };
    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(800);
    out.steps.presetList.phone = await listSize('phone');
    await page.setViewportSize({ width: 1366, height: 768 });
    await page.waitForTimeout(800);
    await page.evaluate(id => toggleParams(id), keysSynth);

    // 6. Sampler library: the hits are what the search finds as samples
    out.at = 'sample';
    const added = await page.evaluate(async () => await api('addPlugin', { name: 'Sampler', format: 'builtin', uid: 'sampler', label: 'Search Sampler' }));
    out.sampler = added;
    const smp = added.id;
    await page.evaluate(() => refresh());
    await page.waitForFunction(id => ((lastState.routing || {}).plugins || []).some(p => p.id === id), smp, { timeout: 10000 });
    await page.evaluate(id => toggleParams(id), smp);
    const sq = '.plugcard .samplerbox .samplesearch:not(.presetbar) input:not([type="number"])';
    await page.waitForSelector(sq, { timeout: 10000 });
    await page.fill(sq, 'snare brush');
    await page.keyboard.press('Enter');
    await page.waitForSelector('.plugcard .samplerbox .samplerow .sname', { timeout: 10000 });
    await page.waitForTimeout(400);
    const sampleList = await page.evaluate(() => [...document.querySelectorAll('.plugcard .samplerbox .samplerow .sname')].map(e => 'sample:' + e.textContent));
    const sampleGlobal = await global({ query: 'snare brush', scope: ['sample'], limit: 12 });
    out.steps.sample = { list: sampleList, global: sampleGlobal, same: JSON.stringify(sampleList) === JSON.stringify(sampleGlobal) };
    await page.click('.plugcard .samplerbox .samplesearch:not(.presetbar) button.icon');
    await page.waitForSelector('#paletteList .phit[data-kind="sample"]', { timeout: 15000 });
    await page.waitForTimeout(300);
    out.steps.sample.palette = await palette();
    await page.keyboard.press('Escape');
    await page.waitForTimeout(300);
    await page.evaluate(id => toggleParams(id), smp);

    out.at = 'recipe';
    // 7. Recipes: the list is what the search finds as recipes; ⌕ opens the palette with the same words
    await page.evaluate(() => showComponent('recipes'));
    await page.waitForSelector('#recipeQuery', { state: 'visible', timeout: 10000 });
    await page.fill('#recipeQuery', 'component search');
    // The unfiltered list may already hold the recipe (and others), so a hit
    // alone does not show the filtered list: wait until the rows are the
    // global search's hits (the search runs 350 ms after typing, later under
    // load); on timeout the rows as they are, and `same` fails
    const recipeGlobal = await global({ query: 'component search', scope: ['recipe'], limit: 50, filter: {} });
    const recipeRows = () => [...document.querySelectorAll('#recipeList .rrow b')].map(b => 'recipe:' + b.textContent.slice(2));
    await page.waitForFunction(want => JSON.stringify([...document.querySelectorAll('#recipeList .rrow b')].map(b => 'recipe:' + b.textContent.slice(2))) === want,
                               JSON.stringify(recipeGlobal), { timeout: 15000 }).catch(() => {});
    const recipeList = await page.evaluate(recipeRows);
    if (shots) await page.screenshot({ path: shots + '/desktop-recipes.png' });
    await page.click('#recipeSearchBtn');
    await page.waitForSelector('#paletteList .phit[data-kind="recipe"][data-title="Component search keys"]', { timeout: 15000 });
    await page.waitForTimeout(300);
    if (shots) await page.screenshot({ path: shots + '/desktop-recipes-search.png' });
    out.steps.recipe = { list: recipeList, global: recipeGlobal, same: JSON.stringify(recipeList) === JSON.stringify(recipeGlobal),
                         info: await page.evaluate(() => $('#recipeInfo').textContent), palette: await palette() };
    await page.keyboard.press('Escape');
    await page.waitForTimeout(300);

    // 8. Phone: the song tree search opens and fits
    await page.setViewportSize({ width: 390, height: 844 });
    await page.waitForTimeout(800);
    await page.evaluate(() => openPalette('node', { title: 'Song tree' }));
    await page.waitForFunction(() => document.querySelector('#paletteDlg').open, null, { timeout: 5000 });
    await page.keyboard.type('keys');
    await page.waitForSelector('#paletteList .phit[data-kind="node"]', { timeout: 15000 });
    await page.waitForTimeout(400);
    out.steps.phone = await page.evaluate(() => {
      const box = el => el.getBoundingClientRect();
      const inside = b => b.left >= 0 && b.right <= innerWidth + 0.5 && b.top >= 0 && b.bottom <= innerHeight + 0.5;
      return { input: inside(box(document.querySelector('#paletteInput'))), hit: inside(box(document.querySelector('#paletteList .phit'))),
               label: document.querySelector('#paletteDlg').label };
    });
    if (shots) await page.screenshot({ path: shots + '/phone-tree.png' });
    await page.keyboard.press('Escape');
    await page.waitForFunction(() => !document.querySelector('#paletteDlg').open, null, { timeout: 5000 });

    // 9. Touch screen, phone size: the instrument list opens without the keyboard
    // (no focus in the field), after a tap the field narrows it, a tap takes the hit
    out.at = 'touch';
    const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, hasTouch: true, isMobile: true });
    phone.on('pageerror', e => out.errors.push('touch: ' + String(e)));
    const tapped = [];
    phone.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      const body = JSON.parse(rq.postData() || '{}');
      if (body.op === 'createTrack') tapped.push(body.instrument);
    });
    await phone.goto(`http://127.0.0.1:${port}/ui`);
    await phone.waitForSelector('.ltrow[data-name="Keys"]', { timeout: 30000 });
    await phone.waitForTimeout(800);
    await phone.tap('#addMidiBtn');
    await phone.waitForSelector('#swatchPop .instrlist button:not([disabled])', { timeout: 60000 });
    const touch = out.steps.touch = { focus: await phone.evaluate(() => document.activeElement.id) };
    if (shots) await phone.screenshot({ path: shots + '/phone-instrument-open.png' });
    await phone.tap('#instrQuery');
    await phone.keyboard.type('trellis');
    await phone.waitForFunction(() => document.querySelectorAll('#swatchPop .instrlist button').length === 1, null, { timeout: 15000 });
    touch.inside = await phone.evaluate(() => {
      const b = document.querySelector('#swatchPop').getBoundingClientRect();
      return b.left >= 0 && b.right <= innerWidth + 0.5 && b.top >= 0 && b.bottom <= innerHeight + 0.5;
    });
    if (shots) await phone.screenshot({ path: shots + '/phone-instrument-field.png' });
    await phone.tap('#swatchPop .instrlist button');
    await phone.waitForTimeout(1500);
    touch.ops = tapped;
  } catch (e) {
    out.errors.push((out.at || '') + ': ' + String(e).split('\n')[0]);
    if (shots) await browser.contexts()[0].pages()[0].screenshot({ path: shots + '/error.png' }).catch(() => {});
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
