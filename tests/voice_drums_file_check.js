// Voice and Drums from a rendered file in the Flow UI (voice_drums_file_flow
// in run_tests.py). Opens the UI of a running unidaw instance in headless
// Chromium (playwright, NODE_PATH) with the test project "voice-drums-file"
// open: File… asks for the path (suggestion: the exports folder of the
// project), the button shows the file, Voice sends compareVoice with that
// file and no track; Drums reference chosen, File… with drums.wav, Drums
// sends compareDrums with the file; File… emptied gives the track back (no
// track selected: Voice sends nothing and says what to do); then the phone size.
//   node tests/voice_drums_file_check.js --port <port> --dir <project dir> [--shot <dir>]
// Output: one JSON line {suggested, button1, voiceOps, voiceParams, voiceRow,
// button2, drumsOps, drumsParams, drumsRow, button3, noTrackOps, noTrackSay,
// phone, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const dir = arg('dir').replace(/\/$/, '');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const url = `http://127.0.0.1:${port}/ui`;
  const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                'listAutomatable', 'guideStatus', 'guideState', 'clipPeaks', 'listReferences', 'listUiComments', 'listMixSnapshots',
                'agentStatus', 'listViews', 'getView', 'songGoal', 'listDecisions'];
  const answers = [];   // the next prompt answers
  const prompts = [];   // default values of the prompts

  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { if (!sessionStorage.getItem('seeded')) { sessionStorage.setItem('seeded', '1'); localStorage.clear(); } } catch (e) {} });
    const page = await ctx.newPage();
    const sent = [];
    page.on('pageerror', e => out.errors.push(String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body);
    });
    page.on('dialog', d => {
      if (d.type() !== 'prompt') return d.accept();
      prompts.push(d.defaultValue());
      const a = answers.shift();
      return d.accept(typeof a === 'function' ? a(d.defaultValue()) : (a || ''));
    });
    const button = () => page.evaluate(() => { const b = document.getElementById('refOwnFileBtn'); return [b.textContent, b.classList.contains('on')]; });
    const waitResult = (op) => page.waitForFunction(o => !!document.querySelector(`#aList .res[data-op="${o}"]`), op, { timeout: 120000 });

    await page.goto(url);
    await page.waitForSelector('.clip', { timeout: 30000 });
    if (!await page.isVisible('#refPick')) {
      await page.click('#layoutBtn');
      await page.click('[data-add="reference"]');
    }
    await page.waitForSelector('#refOwnFileBtn', { state: 'visible', timeout: 10000 });
    await page.waitForFunction(() => /Lead reference/.test(document.querySelector('#refPick').selectedOptions[0]?.textContent || ''), null, { timeout: 10000 });
    await page.waitForFunction(() => !document.getElementById('refVoiceBtn').disabled, null, { timeout: 10000 });

    // File… with the suggestion + lead.wav
    answers.push(d => d + 'lead.wav');
    let k = sent.length;
    await page.click('#refOwnFileBtn');
    await page.waitForFunction(() => /lead\.wav/.test(document.getElementById('refOwnFileBtn').textContent), null, { timeout: 5000 });
    out.suggested = prompts[0];
    out.button1 = await button();
    out.fileOps = sent.slice(k).map(b => b.op);
    if (shot) await page.locator('#refOwnFileBtn').evaluate(e => e.scrollIntoView({ block: 'center' }));
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-voice-drums-file-button.png') });

    // Voice: compareVoice with the file, no track
    k = sent.length;
    await page.click('#refVoiceBtn');
    await waitResult('compareVoice');
    out.voiceOps = sent.slice(k).map(b => b.op);
    const v = sent.slice(k).find(b => b.op === 'compareVoice') || {};
    out.voiceParams = { file: v.file, track: v.track, section: v.section, reference: (v.reference || {}).file };
    out.voiceRow = await page.evaluate(() => document.querySelector('#aList .res[data-op="compareVoice"] .rh b').textContent);
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-voice-drums-file-desktop.png') });

    // Drums reference, File… with drums.wav, Drums
    const drumsRef = await page.evaluate(() => [...document.querySelectorAll('#refPick option')].find(o => o.textContent.startsWith('Drums reference')).value);
    await page.selectOption('#refPick', drumsRef);
    await page.waitForFunction(() => !document.getElementById('refDrumsBtn').disabled, null, { timeout: 10000 });
    answers.push(d => d.replace(/lead\.wav$/, 'drums.wav'));
    await page.click('#refOwnFileBtn');
    await page.waitForFunction(() => /drums\.wav/.test(document.getElementById('refOwnFileBtn').textContent), null, { timeout: 5000 });
    out.button2 = await button();
    k = sent.length;
    await page.click('#refDrumsBtn');
    await waitResult('compareDrums');
    out.drumsOps = sent.slice(k).map(b => b.op);
    const d = sent.slice(k).find(b => b.op === 'compareDrums') || {};
    out.drumsParams = { file: d.file, track: d.track, section: d.section, reference: (d.reference || {}).file };
    out.drumsRow = await page.evaluate(() => document.querySelector('#aList .res[data-op="compareDrums"] .rh b').textContent);

    // File… emptied: the track again — none selected, Voice says so and sends nothing
    answers.push(() => '');
    await page.click('#refOwnFileBtn');
    await page.waitForFunction(() => document.getElementById('refOwnFileBtn').textContent === 'File…', null, { timeout: 5000 });
    out.button3 = await button();
    k = sent.length;
    await page.click('#refVoiceBtn');
    await page.waitForTimeout(500);
    out.noTrackOps = sent.slice(k).map(b => b.op);
    out.noTrackSay = await page.evaluate(() => document.querySelector('#status .msg').textContent);
    await ctx.close();

    // Phone: the button row fits the window
    const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    const pp = await pctx.newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await pp.goto(url);
    await pp.waitForSelector('#layoutBtn', { timeout: 30000 });
    await pp.waitForTimeout(800);
    await pp.evaluate(() => showComponent('reference'));
    await pp.waitForSelector('#refOwnFileBtn', { state: 'visible', timeout: 10000 });
    await pp.evaluate(() => document.getElementById('refOwnFileBtn').scrollIntoView({ block: 'center' }));
    await pp.waitForTimeout(300);
    out.phone = await pp.evaluate(() => {
      const els = ['refVoiceBtn', 'refDrumsBtn', 'refOwnFileBtn'].map(id => document.getElementById(id));
      return { inside: els.every(el => { const r = el.getBoundingClientRect(); return r.width > 0 && r.left >= 0 && r.right <= innerWidth; }),
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shot) await pp.screenshot({ path: path.join(shot, 'agent-daw-voice-drums-file-phone.png') });
    await pctx.close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
