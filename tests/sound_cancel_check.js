// Cancel of Match and Tune in the Flow UI (sound_cancel_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with a 4OSC on the MIDI track Bass and a reference song. Match and
// Tune start by a click, show the render count and Cancel in the status line,
// and Cancel ends the job: no error colour, no card. At 1366 x 768 and phone
// size; at 1366 x 768 also two Tune jobs at once (each one can be cancelled)
// and a Match that runs to its end.
//   node tests/sound_cancel_check.js --port <port> --end <seconds> [--shot <dir>]
// Output: one JSON line {desktop: {match, tune}, phone: {match, tune}: {text, inside, background, stopping, said, err, hidden, cards}, two, again, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port'), end = arg('end'), shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };

  const open = async (size, extra) => {
    const page = await (await browser.newContext({ viewport: size, ...extra })).newPage();
    page.setDefaultTimeout(60000);
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForFunction(() => tree && lastState && lastState.ok);
    // The page selects the track, the section (its notes are played, none have
    // to be heard in the reference) and the range, the buttons get real clicks
    await page.evaluate(to => {
      selectedMidiTrack = lastState.trackList.find(t => t.name === 'Bass').index;
      selectedSection = lastState.sections[0].name;
      showComponent('reference');
      document.getElementById('refStart').value = '0';
      document.getElementById('refEnd').value = to;
      setRefField();
    }, end);
    await page.waitForFunction(() => !document.getElementById('refMatchBtn').disabled && refRange().end > 0);
    return page;
  };

  const start = (page, id) => page.locator('#' + id).click();
  const running = (page, n) => page.waitForFunction(k => soundJobs.length === k && soundJobs[0].steps > 0
    && /render \d/.test(document.getElementById('busyText').textContent)
    && !document.getElementById('busyStop').classList.contains('hide'), n, { polling: 50 });

  const cancel = async (page, name, id) => {
    await start(page, id);
    await running(page, 1);
    await page.evaluate(() => pollProgress());
    const r = await page.evaluate(() => {
      const b = document.getElementById('busyStop').getBoundingClientRect();
      return { text: document.getElementById('busyText').textContent,
               background: !document.getElementById('bgLoad').classList.contains('hide'),
               inside: b.width > 0 && b.left >= 0 && b.right <= innerWidth && b.top >= 0 && b.bottom <= innerHeight && document.documentElement.scrollWidth <= innerWidth };
    });
    if (shot) await page.screenshot({ path: path.join(shot, `agent-daw-sound-cancel-${name}.png`) });
    // The state right after the click, before unidaw answers
    await page.evaluate(() => document.getElementById('busyStop').addEventListener('click', () => {
      window.stopping = [document.getElementById('busyText').textContent, document.getElementById('busyStop').disabled];
    }, { once: true }));
    await page.click('#busyStop');
    await page.waitForFunction(() => !soundJobs.length, null, { polling: 50 });
    await page.waitForTimeout(150);
    return { ...r, ...await page.evaluate(() => ({ stopping: window.stopping, said: document.querySelector('#status .msg').textContent, err: !!sayErr,
      hidden: document.getElementById('busyStop').classList.contains('hide') || document.getElementById('busy').classList.contains('hide'),
      cards: document.querySelectorAll('#aList .res[data-op="matchSound"], #aList .res[data-op="tuneSound"]').length })) };
  };
  const both = async (page, size) => ({ match: await cancel(page, 'match-' + size, 'refMatchBtn'), tune: await cancel(page, 'tune-' + size, 'refTuneBtn') });

  try {
    const page = await open({ width: 1366, height: 768 }, {});
    out.desktop = await both(page, 'desktop');

    // A second Tune while the first one runs (up to 30 renders, long enough):
    // Cancel ends one after the other
    await start(page, 'refTuneBtn');
    await running(page, 1);
    await start(page, 'refTuneBtn');
    await running(page, 2);
    await page.click('#busyStop');
    await running(page, 1);
    await page.waitForFunction(() => !document.getElementById('busyStop').disabled, null, { polling: 50 });
    await page.click('#busyStop');
    await page.waitForFunction(() => !soundJobs.length, null, { polling: 50 });
    out.two = await page.evaluate(() => [document.querySelector('#status .msg').textContent, !!sayErr]);

    // Without Cancel the result arrives
    await page.evaluate(() => { document.getElementById('matchCandidates').value = '1'; });
    await start(page, 'refMatchBtn');
    await page.waitForSelector('#aList .res[data-op="matchSound"]');
    out.again = await page.evaluate(() => [document.querySelectorAll('#aList .res[data-op="matchSound"]').length, soundJobs.length]);
    await page.context().close();

    const phone = await open({ width: 390, height: 844 }, { isMobile: true, hasTouch: true });
    out.phone = await both(phone, 'phone');
  } catch (e) {
    out.errors.push(String(e).split('\n').slice(0, 3).join(' '));
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
