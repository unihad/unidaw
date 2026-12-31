// A/B of the song tree is heard (ab_compare_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH), turns A/B on, prepares two nodes by a click in the tree and
// measures what the page really plays (AnalyserNode behind the <audio>
// elements): ▶ runs the time, the louder and the quieter node differ, Space
// pauses and plays A/B without a play op for the song, ▶ stops a song that
// plays, a render that does not load is said in the status line, and without
// A/B Space plays the song again. The place stays: a switch, a node that has
// to render first, pause and the position bar never go back to the start; a
// file written again under the same name is heard anew.
//   node tests/ab_compare_check.js --port <port> --loud <node> --quiet <node> [--shots <folder>]
// Output: one JSON line
const { chromium } = require('playwright');
const fs = require('fs'), os = require('os'), path = require('path');

const args = process.argv.slice(2);
const arg = (name) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : undefined; };
const port = arg('port'), loud = arg('loud'), quiet = arg('quiet'), shots = arg('shots');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const plays = [];   // play ops of the song
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'play') plays.push(body.on);
    });
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector(`.node[data-node="${loud}"]`, { timeout: 30000 });
    await page.waitForTimeout(800);

    const active = (id) => page.waitForFunction(i => compareActive === i && compareAudio.has(i), +id, { timeout: 30000 });
    const node = (id) => page.locator(`.node[data-node="${id}"]`).click({ position: { x: 4, y: 4 } });
    const time = () => page.evaluate(() => compareMaster().currentTime);
    const paused = () => page.evaluate(() => [...compareAudio.values()].map(a => a.paused));
    // Loudness of everything A/B plays, over half a second
    const level = () => page.evaluate(async () => {
      window.abCtx = window.abCtx || new AudioContext();
      await abCtx.resume();
      window.abAn = window.abAn || abCtx.createAnalyser();
      abAn.fftSize = 8192;
      for (const a of compareAudio.values())
        if (!a.tapped) { a.tapped = true; abCtx.createMediaElementSource(a).connect(abAn); }
      await new Promise(r => setTimeout(r, 500));
      const b = new Float32Array(abAn.fftSize);
      abAn.getFloatTimeDomainData(b);
      return Math.sqrt(b.reduce((s, x) => s + x * x, 0) / b.length);
    });

    await page.click('#abBtn');
    await active(quiet);   // the current node
    await node(loud);
    await active(loud);
    await page.click('#abPlay');
    await page.waitForTimeout(700);
    out.time = await time();
    out.shown = await page.textContent('#abTime');
    out.loud = await level();
    await node(quiet);
    await active(quiet);
    out.quiet = await level();
    await page.keyboard.press('2');
    await active(loud);
    out.loudAgain = await level();
    if (shots) {
      await page.screenshot({ path: shots + '/agent-daw-ab-compare-desktop.png' });
      await page.setViewportSize({ width: 390, height: 844 });
      await page.waitForTimeout(500);
      await page.screenshot({ path: shots + '/agent-daw-ab-compare-phone.png' });
      await page.setViewportSize({ width: 1366, height: 768 });
      await page.waitForTimeout(500);
    }

    // The place stays: position bar, switch while playing, pause, play again
    const near = async (want, tol = 0.6) => { const t = await time(); return [+t.toFixed(2), +want.toFixed(2), Math.abs(t - want) < tol]; };
    const settled = () => page.waitForFunction(() => [...compareAudio.values()].every(a => !a.seeking), null, { timeout: 5000 });
    out.place = {};
    await page.evaluate(() => { const p = document.querySelector('#abPos'); p.value = 500; p.dispatchEvent(new Event('input', { bubbles: true })); });
    await settled();
    out.place.bar = await near(await page.evaluate(() => compareMaster().duration / 2));
    let before = await time();
    await page.keyboard.press('1');
    await active(quiet);
    await settled();
    out.place.switched = await near(before);
    out.place.together = await page.evaluate(() => { const t = [...compareAudio.values()].map(a => a.currentTime); return Math.max(...t) - Math.min(...t); });
    before = await time();
    await page.click('#abPlay');
    await settled();
    out.place.paused = await near(before);
    await page.keyboard.press('2');   // while paused
    await active(loud);
    await settled();
    out.place.switchedPaused = await near(before);
    await page.click('#abPlay');
    await settled();
    out.place.playedOn = await near(before);
    // A node that renders first (2 s here): the other one plays on meanwhile
    await page.evaluate(id => { compareAudio.get(id).pause(); compareAudio.delete(id); }, +quiet);
    await page.route('**/command', async route => {
      if ((route.request().postData() || '').includes('"renderNode"')) await new Promise(r => setTimeout(r, 2000));
      return route.continue();
    });
    await node(quiet);
    await page.waitForTimeout(1500);
    before = await time();
    await active(quiet);
    await settled();
    out.place.rendered = await near(before + 0.6, 1);
    await page.unroute('**/command');
    await node(loud);
    await active(loud);

    // Space belongs to A/B
    await page.keyboard.press('Space');
    await page.waitForTimeout(300);
    out.spacePaused = await paused();
    await page.keyboard.press('Space');
    await page.waitForTimeout(300);
    out.spacePlaying = await paused();
    out.playsInAB = plays.slice();
    await page.keyboard.press('Space');
    await page.waitForTimeout(300);

    // The song plays: ▶ of A/B stops it
    await page.click('#playBtn');
    await page.waitForFunction(() => playOn, null, { timeout: 10000 });
    await page.click('#abPlay');
    await page.waitForFunction(() => !playOn && !compareMaster().paused, null, { timeout: 10000 });
    out.playsSong = plays.slice();

    // A render that does not load is an error, not silence
    await page.click('#abBtn');
    await page.route('**/audio?*', r => r.fulfill({ contentType: 'application/json', body: '{"ok": false}' }));
    await page.click('#abBtn');
    await page.waitForFunction(() => document.body.innerText.includes('cannot play the render'), null, { timeout: 30000 });
    out.broken = await page.evaluate(() => compareAudio.size);
    await page.click('#abBtn');

    await page.unroute('**/audio?*');
    // The same file name with new content (export, preview): not the old audio
    const file = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'dawd-rewrite-')), 'same.wav');
    const wav = (seconds) => {
      const b = Buffer.alloc(44 + seconds * 88200);
      b.write('RIFF', 0); b.writeUInt32LE(b.length - 8, 4); b.write('WAVEfmt ', 8); b.writeUInt32LE(16, 16);
      b.writeUInt16LE(1, 20); b.writeUInt16LE(1, 22); b.writeUInt32LE(44100, 24); b.writeUInt32LE(88200, 28);
      b.writeUInt16LE(2, 32); b.writeUInt16LE(16, 34); b.write('data', 36); b.writeUInt32LE(b.length - 44, 40);
      fs.writeFileSync(file, b);
    };
    out.rewritten = [];
    for (const seconds of [2, 5]) {
      wav(seconds);
      out.rewritten.push(await page.evaluate(async f => {
        const a = new Audio(audioUrl(f));
        await new Promise((res, rej) => { a.oncanplaythrough = res; a.onerror = () => rej(new Error('rewritten file does not load')); a.load(); });
        return a.duration;
      }, file));
    }

    // Without A/B Space plays the song
    plays.length = 0;
    await page.keyboard.press('Space');
    await page.waitForFunction(() => playOn, null, { timeout: 10000 });
    await page.keyboard.press('Space');
    await page.waitForFunction(() => !playOn, null, { timeout: 10000 });
    out.playsAfter = plays.slice();
  } catch (e) { out.errors.push(String(e)); }
  await browser.close();
  console.log(JSON.stringify(out));
})();
