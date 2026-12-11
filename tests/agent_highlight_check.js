// An agent's guide with places in the Flow UI (agent_highlight_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) whose test project agent-highlight is open
// and whose guide is the agent's answer to "Where do I set the sidechain?"
// (place sidechain). Follows the highlight: Routing tab, Complex, matrix;
// then closes the Routing panel — the box offers "Show Routing" — and shows
// it again; then a guide with the place mixer-fader of Bass; then one step
// per click: the + of Bass with Compressor marked on top of its list, the
// cell Kick drum -> Duck, a Ctrl-click there ends the guide.
//   node tests/agent_highlight_check.js --port <port> [--shot <dir>] [--phone]
// Output: one JSON line {hi: [...], missing, showBtn, afterShow, mixer: [...], clicks: [...], choice, finished, phone, errors, debug (on an error: what is lit)}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');
const phone = args.includes('--phone');

// What is lit: a short name for the element with the class guideHi
const lit = () => {
  const el = document.querySelector('.guideHi');
  if (!el) return '';
  if (el.matches('.docktab')) return 'tab:' + el.dataset.tab;
  if (el.matches('.rmodes button')) return 'mode:' + el.dataset.mode;
  if (el.matches('.rmatrix')) return 'matrix';
  if (el.matches('.chainadd')) return 'add:' + el.closest('.chain').dataset.name;
  if (el.matches('.rcell')) return 'cell:' + el.dataset.fromName + '>' + el.dataset.toName;
  if (el.closest('.mxstrip')) return 'fader:' + el.closest('.mxstrip').dataset.name;
  return el.id || el.className;
};

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], hi: [], mixer: [], clicks: [] };
  let page = null;
  try {
    page = await browser.newPage(phone ? { viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true }
                                             : { viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('#audioBtn', { state: 'attached', timeout: 30000 });   // the phone folds it into ⋯
    await page.waitForFunction(() => document.querySelector('#guideBox').style.display !== 'none', null, { timeout: 10000 });
    out.title = await page.textContent('#guideTitle');
    const wait = async (want) => {
      try {
        await page.waitForFunction(w => {
          const el = document.querySelector('.guideHi');
          return el && el.matches(w);
        }, want, { timeout: 5000 });
      } catch (e) { /* recorded below as what is lit instead */ }
      return page.evaluate(lit);
    };

    if (phone) {
      // The phone shows only the main column: the box says where the control is
      await page.waitForTimeout(800);
      out.phone = { missing: await page.textContent('#guideMissing'), text: await page.textContent('#guideText'),
                    showBtn: await page.isVisible('#guideShowBtn') ? await page.textContent('#guideShowBtn') : '' };
      if (shot) await page.screenshot({ path: shot + '/agent-daw-agent-highlight-phone.png' });
      return;
    }

    // Another tab in front of Routing (the default view opens Routing)
    await page.click('.docktab[data-tab="agent"]');
    // 1. The Routing tab (the agent's place names only the steps inside it)
    out.hi.push(await wait('.docktab[data-tab="routing"]'));
    out.missing1 = await page.textContent('#guideMissing');
    if (shot) await page.screenshot({ path: shot + '/agent-daw-agent-highlight-1-tab.png' });
    await page.click('.docktab[data-tab="routing"]');
    // 2. Complex, 3. the matrix
    out.hi.push(await wait('.rmodes button[data-mode="complex"]'));
    out.missing2 = await page.textContent('#guideMissing');
    if (shot) await page.screenshot({ path: shot + '/agent-daw-agent-highlight-2-complex.png' });
    await page.click('.rmodes button[data-mode="complex"]');
    out.hi.push(await wait('.rmatrix'));
    out.missing3 = await page.isVisible('#guideMissing');
    if (shot) await page.screenshot({ path: shot + '/agent-daw-agent-highlight-3-matrix.png' });

    // The view drops the Routing panel: the box says so and offers to show it
    await page.evaluate(() => closeComponent('routing'));
    await page.waitForFunction(() => getComputedStyle(document.querySelector('#guideShowBtn')).display !== 'none', null, { timeout: 5000 });
    out.missing = await page.textContent('#guideMissing');
    out.showBtn = await page.textContent('#guideShowBtn');
    out.litClosed = await page.evaluate(lit);
    if (shot) await page.screenshot({ path: shot + '/agent-daw-agent-highlight-4-closed.png' });
    await page.click('#guideShowBtn');
    out.afterShow = await wait('.rmatrix');
    out.showBtnAfter = await page.isVisible('#guideShowBtn');

    // A place with a track: the fader of Bass in the Mixer
    const r = await page.evaluate(() => api('guideStart', { title: 'Where: mixer-fader',
      steps: [{ place: 'mixer-fader', track: 'Bass', text: 'This is the fader of Bass.' }] }, false));
    out.started = !!r.ok;
    await page.evaluate(() => refresh());
    out.mixer.push(await wait('.docktab[data-tab="mixer"]'));
    await page.click('.docktab[data-tab="mixer"]');
    out.mixer.push(await wait('.mxstrip[data-name="Bass"] .mxfader input'));
    out.mixerText = await page.textContent('#guideText');
    if (shot) await page.screenshot({ path: shot + '/agent-daw-agent-highlight-5-fader.png' });

    // One step per click: the + of Bass's chain, Compressor marked in its list
    // (the routing still shows Complex from above), then the matrix cell
    await page.evaluate(() => api('guideStart', { title: 'Sidechain: Kick ducks Bass', steps: [
      { place: 'track-add-plugin', track: 'Bass', choose: 'Compressor', text: 'Add a Compressor to Bass.' },
      { place: 'sidechain-cell', from: 'Kick drum', plugin: 'Duck', text: 'Ctrl- or Alt-click this cell.' }] }, false));
    await page.evaluate(() => refresh());
    out.clicks.push(await wait('.docktab[data-tab="routing"]'));
    await page.click('.docktab[data-tab="routing"]');
    out.clicks.push(await wait('.rmodes button[data-mode="simple"]'));
    await page.click('.rmodes button[data-mode="simple"]');
    out.clicks.push(await wait('.chainadd'));
    await page.waitForFunction(() => { const el = document.querySelector('.guideHi'); return el && el.querySelector('.guideOpt'); }, null, { timeout: 40000 });
    out.choice = await page.evaluate(() => {
      const g = document.querySelector('.guideHi optgroup');
      return { label: g.label, opts: [...g.children].map(o => o.textContent), first: g.previousElementSibling.value === '' };
    });
    if (shot) await page.screenshot({ path: shot + '/agent-daw-agent-highlight-6-add.png' });
    // The user picks the marked entry
    await page.evaluate(() => {
      const sel = document.querySelector('.guideHi');
      sel.value = sel.querySelector('.guideOpt').value;
      sel.dispatchEvent(new Event('change'));
    });
    out.clicks.push(await wait('.rmodes button[data-mode="complex"]'));
    await page.click('.rmodes button[data-mode="complex"]');
    out.clicks.push(await wait('.rcell'));
    if (shot) await page.screenshot({ path: shot + '/agent-daw-agent-highlight-7-cell.png' });
    await page.click('.rcell.guideHi', { modifiers: ['Control'] });
    try {
      await page.waitForFunction(() => document.querySelector('#guideStep').textContent === 'finished', null, { timeout: 5000 });
    } catch (e) { /* recorded below */ }
    out.finished = await page.textContent('#guideStep');
    out.sidechains = await page.evaluate(async () => ((await api('routing', {}, false)).sidechains || []).length);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
    out.debug = await page.evaluate(() => { const el = document.querySelector('.guideHi'); return { tag: el && el.tagName, n: el && el.options && el.options.length, gc: el && el.dataset.guideChoose, cat: pluginCatalog === null ? 'null' : pluginCatalog.length, choose: guide && guide.choose, status: $('#status') && $('#status').textContent }; }).catch(x => String(x));
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();
