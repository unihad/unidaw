// The search leads to the settings (settings_search_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "global-search" open, at 1366 x 768 and
// phone size side by side: the words of each device or function give its
// settings command as the first hit, Enter opens the settings at its rows.
//   node tests/settings_search_check.js --port <port> [--shots <dir>]
// Output: one JSON line {desktop: {<words>: {...}}, phone: {...}, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), shots = arg('shots');

const CASES = [['mackie', 'mackieRows'], ['push 2', 'push2Rows'], ['osc', 'oscRows'], ['mtc', 'midiSyncRows'], ['midi clock', 'midiSyncRows'],
               ['midi sync', 'midiSyncRows'], ['ableton link', 'linkRows']];
// Ops of the settings that only read when they come without parameters
const SETTINGS = ['audioSettings', 'oscSettings', 'midiSync', 'midiChase', 'abletonLink', 'push2', 'mackie', 'uiTodoSettings', 'midiLearn'];

async function walk (browser, name, viewport, errors) {
  const out = {};
  const page = await browser.newPage({ viewport });
  page.on('pageerror', e => errors.push(name + ': ' + e));
  let changes = [];
  page.on('request', rq => {
    if (!rq.url().endsWith('/command')) return;
    const { op, ...params } = JSON.parse(rq.postData() || '{}');
    if (op === 'push2' && params.display) return;   // the picture of its display, read-only
    if (SETTINGS.includes(op) && Object.keys(params).length) changes.push({ op, ...params });
  });
  await page.goto(`http://127.0.0.1:${port}/ui`);
  await page.waitForSelector('.ltrow[data-name="Pad"]', { timeout: 30000 });

  // Types the words, waits for the hits of the op search too, presses Enter; the first hit
  const enter = async (words) => {
    changes = [];
    await page.keyboard.press('Control+k');
    await page.waitForFunction(() => document.activeElement && document.activeElement.id === 'paletteInput', null, { timeout: 10000 });
    await page.keyboard.type(words);
    await page.waitForFunction(() => /hits/.test(document.querySelector('#paletteFoot').textContent), null, { timeout: 20000 });
    const first = await page.evaluate(() => document.querySelector('#paletteList .phit.active').dataset.title);
    await page.keyboard.press('Enter');
    return first;
  };

  for (const [words, host] of CASES) {
    const first = await enter(words);
    const focus = await page.waitForFunction(id => {
      const h = document.getElementById(id);
      return h && h.contains(document.activeElement);
    }, host, { timeout: 10000 }).then(() => true, () => false);
    await page.waitForTimeout(300);   // whatever takes the focus or the place away again
    out[words] = await page.evaluate(([id, first, focus]) => {
      const pop = document.querySelector('.audiopop'), h = document.getElementById(id);
      const search = !!document.querySelector('#paletteDlg').open;
      if (!pop || !h) return { first, dialog: false, search };
      const p = pop.getBoundingClientRect(), head = pop.querySelector('.pophead').getBoundingClientRect();
      const t = (h.querySelector('h4') || h.closest('.setsec').querySelector('h3')).getBoundingClientRect();
      return { first, dialog: true, search, heading: t.top >= head.bottom - 1 && t.bottom <= Math.min(p.bottom, innerHeight),
               focus: focus && h.contains(document.activeElement), field: document.activeElement.name || document.activeElement.id,
               at: [t.top, head.bottom, p.bottom] };
    }, [host, first, focus]);
    out[words].changes = changes;
    if (shots) await page.screenshot({ path: `${shots}/settings-search-${name}-${words.replace(/ /g, '-')}.png` });
    await page.keyboard.press('Escape');
    await page.waitForFunction(() => !document.querySelector('.audiopop'), null, { timeout: 5000 });
  }

  await page.click('.ltrow[data-name="Pad"] .ltname');
  await page.keyboard.press('Escape');   // closes the track window
  const first = await enter('midi learn');
  const button = await page.waitForSelector('.autorow[data-name="Pad"] .learnbtn', { timeout: 10000 }).then(() => true, () => false);
  out['midi learn'] = { first, button, changes };
  if (shots) await page.screenshot({ path: `${shots}/settings-search-${name}-midi-learn.png` });
  await page.close();
  return out;
}

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    await Promise.all([['desktop', { width: 1366, height: 768 }], ['phone', { width: 390, height: 844 }]].map(async ([name, size]) => {
      out[name] = await walk(browser, name, size, out.errors).catch(e => { out.errors.push(name + ': ' + String(e).split('\n')[0]); });
    }));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
