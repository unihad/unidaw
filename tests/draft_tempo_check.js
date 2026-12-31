// Notes of a new clip stay on their beat when its start moves to another tempo
// (draft_tempo_flow in run_tests.py). Opens the UI of a running unidaw instance
// in headless Chromium (playwright, NODE_PATH) with a song open that has the
// MIDI track "Keys", "Section 1" (120 BPM) and "Outro" (90 BPM). Every case
// draws notes on beat 0, 1 and 2 with the mouse, then changes the target:
// Start field, there and back, with a length, another selected section, a new
// tempo of the section.
//   node tests/draft_tempo_check.js --port <port> [--width 1366 --height 768] [--shot <png>]
// Output: one JSON line; cases: { columns (of the notes in the roll before
// Add), sent (params of addMidiClip), beats, lengths, section }, and errors
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const opt = (k, d) => args.includes('--' + k) ? args[args.indexOf('--' + k) + 1] : d;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [], cases: {} };
  try {
    const ctx = await browser.newContext({ viewport: { width: +opt('width', 1366), height: +opt('height', 768) } });
    await ctx.addInitScript(() => { try { localStorage.clear(); localStorage.setItem('dawd.clipBarHint', '1'); } catch (e) {} });
    const page = await ctx.newPage();
    page.on('pageerror', e => out.errors.push(String(e)));
    let sent = null;
    page.on('request', r => {
      if (!r.url().endsWith('/command')) return;
      const b = JSON.parse(r.postData() || '{}');
      if (b.op === 'addMidiClip') sent = b;
    });
    await page.goto(`http://127.0.0.1:${opt('port')}/ui`);
    await page.waitForFunction(() => typeof lastState !== 'undefined' && lastState && lastState.ok
      && lastState.sections.length === 2, null, { timeout: 30000 });
    await page.waitForSelector('.ltrow[data-name="Keys"]', { timeout: 10000 });

    const enter = async (sel, text) => { await page.fill(sel, text); await page.press(sel, 'Enter'); };
    const draw = async name => {
      await page.evaluate(() => {
        selectedMidiTrack = lastState.trackList.find(t => t.name === 'Keys').index;
        selectedSection = 'Section 1';
        cursorPos = null;
        closeClipEdit();
        showComponent('notes');
        prOpen = true;
        drawPianoRoll();
      });
      await page.waitForSelector('#prStart', { state: 'visible' });
      await page.fill('#prName', name);
      for (const beat of [0, 1, 2]) {
        const p = await page.evaluate(b => {
          const g = $('#prGrid').getBoundingClientRect(), w = $('#prWrap').getBoundingClientRect();
          return { x: g.left + (4 * b + 0.4) * prColW, y: w.top + 30 };
        }, beat);
        await page.mouse.click(p.x, p.y);
        await page.waitForTimeout(100);
      }
    };
    const add = async name => {
      const columns = await page.evaluate(() => prNotes.map(n => Math.round(n.start / prStep * 1000) / 1000));
      if (name === 'Start' && opt('shot')) await page.screenshot({ path: opt('shot') });
      sent = null;
      await page.evaluate(() => document.getElementById('prAddBtn').click());
      await page.waitForFunction(() => !prNotes.length, null, { timeout: 10000 });
      const d = await page.evaluate(n => api('clipNotes', { track: 'Keys', name: n }), name);
      const r3 = v => Math.round(v * 1000) / 1000;
      out.cases[name] = { columns, section: sent && sent.section, length: sent && sent.length,
                          beats: (d.notes || []).map(n => r3(n.beat)), lengths: (d.notes || []).map(n => r3(n.beats)) };
      await page.evaluate(() => refresh());
      await page.waitForTimeout(700);
    };

    await draw('Start');
    await enter('#prStart', 'Outro 1.1');
    await add('Start');

    await draw('Back');
    await enter('#prStart', 'Outro 2.1');
    await enter('#prStart', 'Section 1 2.1');
    await enter('#prStart', 'Outro 2.1');
    await add('Back');

    // One bar long at 120 BPM: still one bar at 90 BPM
    await draw('Length');
    await enter('#prLen', '2');
    await enter('#prStart', 'Outro 3.1');
    await add('Length');

    // Another selected section, without a redraw of the roll in between
    await draw('Selected');
    await page.evaluate(() => { selectedSection = 'Outro'; cursorPos = lastState.sections[1].start + 8; });
    await add('Selected');

    // The section itself gets another tempo while the notes are drawn
    await draw('Tempo');
    await page.evaluate(async () => { await api('updateSection', { name: 'Section 1', bpm: 100 }); await refresh(); });
    await page.waitForFunction(() => lastState.sections[0].bpm === 100, null, { timeout: 10000 });
    await page.waitForTimeout(700);
    await add('Tempo');
  } catch (e) {
    out.errors.push(String(e));
  }
  await browser.close();
  console.log(JSON.stringify(out));
})();
