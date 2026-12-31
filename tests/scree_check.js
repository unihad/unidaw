// The sample row of the granular synth Scree in the module card (scree_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) with the test project "scree-synth", opens
// the card of Cloud, clicks Selected clip without a clip, then with the clip
// Phrase take, takes the sample out with × and loads a file with File….
//   node tests/scree_check.js --port <port> --file <wav> [--width <px> --height <px>] [--shot <png>]
// Output: one JSON line {empty, hint, clip, source, cleared, file, visible, wide, picker, sent, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), shot = arg('shot'), wav = arg('file');
const width = +arg('width', 1366), height = +arg('height', 768);

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width, height } });
    page.on('pageerror', e => out.errors.push(String(e)));
    page.setDefaultTimeout(15000);
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'setPluginFile') sent.push(body);
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => typeof showComponent === 'function' && lastState && lastState.ok);
    await page.evaluate(() => { selectedClip = null; showComponent('routing'); });
    await page.click('.chain[data-name="Pad"] .slot[data-name="Cloud"] .sname');
    await page.waitForSelector('#grainClip');
    const name = () => page.textContent('#grainName');
    const named = (text) => page.waitForFunction(t => (document.querySelector('#grainName') || {}).textContent?.startsWith(t), text);
    out.empty = await name();
    await page.click('#grainClip');
    out.hint = await page.waitForFunction(() => /click an audio clip/.test(document.body.innerText)).then(() => true);

    await page.evaluate(() => { selectedClip = { track: lastState.trackList.find(t => t.name === 'Phrase').index, name: 'Phrase take' }; });
    await page.click('#grainClip');
    const loaded = () => page.waitForFunction(() => !(document.querySelector('#grainName') || { textContent: 'None' }).textContent.startsWith('None'));
    await loaded();
    out.clip = await name();
    const source = () => page.evaluate(() => openParams.get(lastState.routing.plugins.find(p => p.name === 'Cloud' || p.label === 'Cloud').id).find(x => x.name === 'Source').text);
    out.source = await source();
    await page.waitForTimeout(500);   // the card may draw once more (state poll)
    await page.evaluate(() => document.querySelector('#grainClip').scrollIntoView({ block: 'center' }));
    out.visible = await page.evaluate(() => ['#grainName', '#grainFile', '#grainClip', '#grainClear'].every(id => {
      const r = document.querySelector(id).getBoundingClientRect();
      return r.width > 0 && r.left >= 0 && r.right <= innerWidth + 1 && r.top >= 0 && r.bottom <= innerHeight + 1;
    }));
    out.wide = await page.evaluate(() => { const b = document.querySelector('.grainbox'); return b.scrollWidth > b.clientWidth + 1; });
    out.picker = await page.isVisible('.grainbox input[type=file]');   // only its button shows
    if (shot) await page.screenshot({ path: shot });

    await page.click('#grainClear');
    await named('None');
    out.cleared = await source();
    await page.setInputFiles('.grainbox input[type=file]', wav);
    await loaded();
    out.file = await name();
    out.sent = sent.map(({ op, plugin, ...rest }) => rest);
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
    console.log(JSON.stringify(out));
  }
})();
