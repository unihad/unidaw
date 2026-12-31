// Drum Kit from the instrument list of the Flow UI (drum_kit_pick_flow in
// run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) with a MIDI track "Keys" in the project:
// + MIDI and Drum Kit makes a new track, Replace… in the track window of Keys
// and Drum Kit takes the place of its instrument.
//   node tests/drum_kit_pick_check.js --port <port> [--width w --height h]
// Output: one JSON line {add, replace, errors} with the commands sent
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: +arg('width', 1366), height: +arg('height', 768) } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const pick = async op => {
      const row = page.locator('#swatchPop .instrlist button').filter({ hasText: /^Drum Kit$/ }).first();
      await row.waitFor({ timeout: 30000 });
      const reply = page.waitForResponse(r => r.url().endsWith('/command')
        && JSON.parse(r.request().postData() || '{}').op === op, { timeout: 30000 });
      await row.click();
      const r = await reply;
      return { sent: JSON.parse(r.request().postData()), reply: await r.json() };
    };

    await page.goto(`http://127.0.0.1:${port}/ui`);
    const head = '.ltrow[data-name="Keys"]:not(.lanerow) .ltlabel';
    await page.waitForSelector(head, { timeout: 30000 });
    await page.waitForTimeout(800);

    await page.click('#addMidiBtn');
    out.add = await pick('createTrack');
    await page.waitForTimeout(800);

    await page.click(head);
    await page.click('#trackWinInstr');
    out.replace = await pick('pickInstrument');
  } catch (e) {
    out.errors.push(String(e));
  }
  console.log(JSON.stringify(out));
  await browser.close();
})();
