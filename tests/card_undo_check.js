// The open module card follows undo and redo (card_undo_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH). The card stays open the whole time; every part is changed with
// its own control, then Ctrl+Z and Ctrl+Shift+Z:
//   --part sampler: Slice in the card of Slicer (test project sampler-slice)
//   --part synth: a cable and a route pulled, a value typed in All parameters,
//     the same undone from outside, a module that undo takes away and redo
//     brings back (test project trellis-synth)
//   --part grain: Selected clip in the card of Cloud (test project scree-synth)
//   --part swap: only the Undo button (test project pergola-synth)
// Then the same kinds of change with auto-branch off: each one turns the Undo
// button on, a click on it takes the change back and turns it off
//   node tests/card_undo_check.js --port <port> --part <part> [--width <px> --height <px>] [--shots <dir>]
// Output: one JSON line {<name>: {before, changed, undone, redone}, buttons: {<name>: {before, changed, undone}}, errors};
// each state is {card, song}: what the card shows and what the daemon has
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), part = arg('part'), shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], buttons: {} };
  try {
    const page = await browser.newPage({ viewport: { width: +arg('width', 1366), height: +arg('height', 768) } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.setDefaultTimeout(15000);
    const cmd = body => page.evaluate(b => fetch('/command', { method: 'POST', headers: { 'Content-Type': 'application/json', ...AUTH }, body: JSON.stringify(b) }).then(r => r.json()), body);
    const key = async keys => {
      await page.evaluate(() => document.activeElement && document.activeElement.blur());
      await page.keyboard.press(keys);
    };
    const open = async (track, module) => {
      await page.click(`.chain[data-name="${track}"] .slot[data-name="${module}"] .sname`);
      await page.waitForSelector('.plugcard');
    };
    // card(): text of the card, song(): the same from the daemon. After every
    // step the card has 5 s to show what the song has
    const walk = async (name, card, song, change, { undo = () => key('Control+z'), redo = () => key('Control+Shift+z') } = {}) => {
      const state = async () => {
        const want = await song();
        for (let i = 0; i < 50 && await card() !== want; i++) await page.waitForTimeout(100);
        return { card: await card(), song: want };
      };
      const step = async (fn) => {   // the op has to arrive before the song is asked
        const from = (await cmd({ op: 'position' })).version;
        await fn();
        for (let i = 0; i < 100 && (await cmd({ op: 'position' })).version === from; i++) await page.waitForTimeout(100);
        return state();
      };
      out[name] = { before: await state() };
      out[name].changed = await step(change);
      const shot = async (state) => { if (shots) await page.screenshot({ path: `${shots}/${name}-${state}-${arg('width', 1366)}.png` }); };
      await shot('changed');
      out[name].undone = await step(undo);
      await shot('undone');
      out[name].redone = await step(redo);
      await step(undo);
    };

    // true = the Undo button is on. It has 5 s to follow the song
    const button = async (name, change) => {
      const on = async (want) => {
        const now = () => page.evaluate(() => !document.querySelector('#undoBtn').disabled);
        for (let i = 0; i < 50 && await now() !== want; i++) await page.waitForTimeout(100);
        return now();
      };
      await cmd({ op: 'treeSettings', autoBranch: false });   // a new auto node would load the state anyway
      while ((await cmd({ op: 'state', only: ['undo'] })).undo.canUndo) await cmd({ op: 'undo' });
      const b = out.buttons[name] = { before: await on(false) };
      await change();
      b.changed = await on(true);
      if (shots) await page.screenshot({ path: `${shots}/button-${name}-${arg('width', 1366)}.png` });
      b.song = (await cmd({ op: 'state', only: ['undo'] })).undo.canUndo;
      await page.evaluate(() => document.querySelector('#undoBtn').click());   // (in ⋯ on the phone)
      b.undone = await on(false);
    };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof showComponent === 'function' && lastState && lastState.ok);
    await cmd({ op: 'guideStop' });
    await page.evaluate(() => showComponent('routing'));

    if (part === 'sampler') {
      await open('Slices', 'Slicer');
      await page.waitForSelector('#sliceGo');
      await walk('slices',
        () => page.evaluate(() => [...document.querySelectorAll('.plugcard .samplerow[data-name]')].map(r => r.dataset.name).join('|')),
        async () => (await cmd({ op: 'listSamples', plugin: 'Slicer' })).samples.map(x => x.name).join('|'),
        () => page.click('#sliceGo'));
      await button('slices', () => page.click('#sliceGo'));
      // the slices belong to the song now, not to its history
      await page.click('#sliceGo');
      await page.waitForSelector('.plugcard .samplerow[data-name]');
      const { projectDir } = await cmd({ op: 'treeState' });
      await cmd({ op: 'treeClose' });
      await cmd({ op: 'treeOpen', dir: projectDir });
      await page.reload();
      await page.waitForFunction(() => typeof showComponent === 'function' && lastState && lastState.ok);
      await page.evaluate(() => showComponent('routing'));
      await open('Slices', 'Slicer');
      await button('mute', () => page.click('.plugcard .samplerow[data-name] .smute >> nth=0'));
      await button('remove', () => page.click('.plugcard .samplerow[data-name] [title="Remove this sample"] >> nth=0'));
    }

    if (part === 'synth') {
      await open('Bass', 'Patch bass');
      await page.waitForSelector('#cableAdd');
      const params = () => cmd({ op: 'listParameters', plugin: 'Patch bass', limit: 200 });
      const cables = () => page.evaluate(() => [...document.querySelectorAll('.plugcard [data-cable]')].map(r => r.dataset.cable).join('|'));
      const songCables = async () => (await params()).patch.cables.map(c => c.from + '>' + c.to).join('|');
      const pull = () => page.click('[data-cable="Osc 2>Ladder"] .modx');
      await walk('cables', cables, songCables, pull);
      await walk('outside', cables, songCables, pull, { undo: () => cmd({ op: 'undo' }), redo: () => cmd({ op: 'redo' }) });
      await walk('routes',
        () => page.evaluate(() => [...document.querySelectorAll('.plugcard [data-route]')].map(r => r.dataset.route).join('|')),
        async () => (await params()).modulation.routes.map(r => r.source + '>' + r.target).join('|'),
        () => page.click('[data-route="env1>Ladder Cutoff"] .modx'));

      await page.click('#dvAll');
      await page.fill('.paramsearch input', 'ladder cutoff');   // the search stays across the reload
      await page.waitForFunction(() => document.querySelectorAll('.plugcard label.param .pval').length === 1);
      await walk('list',
        () => page.evaluate(() => [...document.querySelectorAll('.plugcard label.param .pval')].map(x => x.value).join('|')),
        async () => (await params()).parameters.find(x => x.name === 'Ladder Cutoff').text,
        async () => {
          await page.fill('.plugcard label.param .pval', '300');
          await page.press('.plugcard label.param .pval', 'Enter');
        });
      out.search = await page.inputValue('.paramsearch input');

      await page.click('.plugcard .cardx');
      const added = await cmd({ op: 'addPlugin', name: 'Low Pass', track: 'Bass' });
      await page.waitForFunction(id => lastState.routing.plugins.some(p => p.id === id), added.id);
      await page.evaluate(id => toggleParams(id), added.id);
      const cards = () => page.locator('.plugcard').count();
      const frequency = () => page.evaluate(() => document.querySelectorAll('.plugcard .dvel').length);
      await page.waitForSelector('.plugcard .dvel');
      out.module = { open: await cards(), controls: await frequency() };
      await key('Control+z');
      await page.waitForFunction(() => !document.querySelector('.plugcard'));
      out.module.gone = await cards();
      await page.waitForTimeout(500);   // the card asks for the module that is gone
      await key('Control+Shift+z');
      await page.waitForSelector('.plugcard .dvel', { timeout: 5000 });
      out.module.back = await frequency();

      await page.click('.plugcard .cardx');
      out.preset = (await cmd({ op: 'savePreset', plugin: 'Patch bass', name: 'Undo button bass' })).path;   // the test deletes it
      await open('Bass', 'Patch bass');
      await page.waitForSelector('#cableAdd');
      await button('cable', pull);
      await button('route', () => page.click('[data-route="env1>Ladder Cutoff"] .modx'));
      await button('preset', async () => {
        const list = '.plugcard .presetbar .plist';
        await page.waitForFunction(q => [...document.querySelectorAll(q + ' option')].some(o => o.textContent.includes('Undo button bass')), list);
        await page.selectOption(list, await page.evaluate(q => [...document.querySelectorAll(q + ' option')].find(o => o.textContent.includes('Undo button bass')).value, list));
        await page.click('.plugcard .presetbar button:text-is("Load")');
      });
    }

    if (part === 'swap') {
      await open('Bass', 'Patch bass');
      await page.waitForSelector('#swapGo');
      await button('swap', () => page.click('#swapGo'));
    }

    if (part === 'grain') {
      await open('Pad', 'Cloud');
      await page.waitForSelector('#grainName');
      const clip = (await cmd({ op: 'state' })).trackList.find(t => t.name === 'Phrase');
      const pick = () => page.evaluate(c => { selectedClip = c; }, { track: clip.index, name: clip.clips[0].name });
      await walk('grain',
        () => page.evaluate(() => document.querySelector('#grainName').title),
        async () => ((await cmd({ op: 'listParameters', plugin: 'Cloud', limit: 1 })).sample || { file: '' }).file,
        async () => {
          await pick();
          await page.click(await page.isVisible('#grainClear') ? '#grainClear' : '#grainClip');
        });
      await button('file', async () => { await pick(); await page.click('#grainClip'); });
    }
  } catch (e) {
    out.errors.push(String(e).split('\n').slice(0, 3).join(' '));
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();
