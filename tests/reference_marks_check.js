// Marks in reference songs in the Flow UI (reference_marks_flow in run_tests.py).
// Opens the UI of a running unidaw instance in headless Chromium (playwright,
// NODE_PATH) with the test project "reference-marks" open: the mark of the
// project in the Reference panel, the part Intro and Mark (prompt with a note),
// a click on the drop mark sets the range, ▶ plays that range, ✎ changes its note, Agent opens the
// Agent tab with the mark as subject and the next message carries it as
// context (agentStart/agentSend answered here — no agent CLI runs), × and Undo
// in the status line, a reload, Remove and Undo of the reference keep its
// marks; then the phone size.
//   node tests/reference_marks_check.js --port <port> [--shot <dir>]
// Output: one JSON line {marks0, markOps, marks1, useOps, range, useOn, listen,
// noteOps, noted, agentShown, subject, sentText, sentContext, subjectAfter,
// delOps, marks2, undoButton, undoOps, marks3, reloaded, refUndoOps, refBack,
// phone, errors}
const { chromium } = require('playwright');
const path = require('path');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  const url = `http://127.0.0.1:${port}/ui`;
  const POLL = ['position', 'levels', 'inputLevel', 'interfaceMeters', 'interfaceState', 'captureStatus', 'progress', 'state', 'treeState',
                'listAutomatable', 'guideStatus', 'guideState', 'clipPeaks', 'listReferences', 'listUiComments', 'listMixSnapshots',
                'agentStatus', 'listViews', 'getView'];
  const answers = [];   // the next prompt answers

  const watch = (page, sent, tag) => {
    page.on('pageerror', e => out.errors.push(tag + String(e)));
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (!POLL.includes(body.op)) sent.push(body.op);
    });
  };
  const openPanel = async (page) => {
    if (await page.isVisible('#refPick')) return;
    await page.click('#layoutBtn');
    await page.click('[data-add="reference"]');
    await page.waitForSelector('#refPick', { state: 'visible', timeout: 10000 });
  };
  // [id, label, note] per mark row
  const marks = (page) => page.evaluate(() => [...document.querySelectorAll('#refMarks .refmark')].map(r =>
    [r.dataset.id, r.querySelector('.refmark-use').textContent, r.querySelector('.refmark-text').textContent]));
  const waitMarks = (page, n) => page.waitForFunction(k => document.querySelectorAll('#refMarks .refmark').length === k, n, { timeout: 10000 });
  const waitNote = (page, id, note) => page.waitForFunction(([i, t]) => {
    const r = document.querySelector(`#refMarks .refmark[data-id="${i}"] .refmark-text`);
    return r && r.textContent === t;
  }, [id, note], { timeout: 10000 });

  try {
    const ctx = await browser.newContext({ viewport: { width: 1366, height: 768 } });
    await ctx.addInitScript(() => { try { if (!sessionStorage.getItem('seeded')) { sessionStorage.setItem('seeded', '1'); localStorage.clear(); } } catch (e) {} });
    const page = await ctx.newPage();
    const sent = [];
    watch(page, sent, '');
    page.on('dialog', d => d.type() === 'prompt' ? d.accept(answers.shift() || '') : d.accept());
    // No agent CLI in the test: start and send are answered here
    await page.route('**/command', async (route) => {
      let body = {};
      try { body = JSON.parse(route.request().postData() || '{}'); } catch (e) {}
      if (body.op === 'agentStart') return route.fulfill({ contentType: 'application/json', body: JSON.stringify({ ok: true }) });
      if (body.op === 'agentSend') {
        out.sentText = body.text;
        out.sentContext = body.context;
        return route.fulfill({ contentType: 'application/json', body: JSON.stringify({ ok: true, since: 0, turn: 1 }) });
      }
      return route.continue();
    });

    await page.goto(url);
    await page.waitForSelector('.clip', { timeout: 30000 });
    await openPanel(page);
    await waitMarks(page, 1);
    out.marks0 = await marks(page);

    // The part Intro is the range, Mark saves it with a note
    await page.click('#refParts [data-part="Intro"]');
    answers.push('Keep the intro soft');
    let k = sent.length;
    await page.click('#refMarkBtn');
    await waitMarks(page, 2);
    out.markOps = sent.slice(k).filter(o => o !== 'updateReference');
    out.marks1 = await marks(page);

    // A click on the drop mark: source and range, no op
    k = sent.length;
    await page.click('#refMarks [data-id="m2"] .refmark-use');
    await page.waitForFunction(() => document.querySelector('#refStart').value === '8', null, { timeout: 5000 });
    out.useOps = sent.slice(k);
    out.range = await page.evaluate(() => [document.querySelector('#refStart').value, document.querySelector('#refEnd').value]);
    out.useOn = await page.evaluate(() => [...document.querySelectorAll('#refMarks .refmark-use.on')].map(b => b.closest('.refmark').dataset.id));

    // ▶ plays the range from its start and stops at its end
    out.listen = {};
    const listenAt = async () => {
      await page.click('#refListen');
      await page.waitForFunction(() => refAudio && !refAudio.paused && !refAudio.seeking && refAudio.readyState > 2, null, { timeout: 10000 });
      await page.waitForTimeout(500);
      return page.evaluate(() => refAudio.currentTime);
    };
    out.listen.mark = await listenAt();
    await page.click('#refListen');
    await page.click('#refParts [data-part="Drop"]');
    out.listen.part = await listenAt();
    await page.evaluate(() => { refAudio.currentTime = 15.5; });
    await page.waitForFunction(() => refAudio === null, null, { timeout: 5000 });
    out.listen.button = await page.textContent('#refListen');
    await page.click('#refMarks [data-id="m2"] .refmark-use');

    // ✎ changes the note
    answers.push('Less bright');
    k = sent.length;
    await page.click('#refMarks [data-id="m2"] .refmark-note');
    await waitNote(page, 'm2', 'Less bright');
    out.noteOps = sent.slice(k);
    out.noted = (await marks(page)).find(x => x[0] === 'm2')[2];
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-reference-marks-desktop.png') });

    // Agent: the Agent tab with the subject; the next message carries the mark
    await page.click('#refMarks [data-id="m2"] .refmark-agent');
    await page.waitForSelector('#agentSubject:not([hidden])', { timeout: 10000 });
    out.agentShown = await page.evaluate(() => shown('agent'));
    out.subject = await page.textContent('#agentSubject span');
    if (shot) await page.screenshot({ path: path.join(shot, 'agent-daw-reference-marks-agent.png') });
    await page.evaluate(() => { document.querySelector('#agentInput').value = 'Make my drop like this'; return agentSend(); });
    out.subjectAfter = await page.evaluate(() => document.querySelector('#agentSubject').hidden);

    // × deletes, Undo in the status line brings it back with its id
    await openPanel(page);
    k = sent.length;
    await page.click('#refMarks [data-id="m3"] .refmark-del');
    await waitMarks(page, 1);
    out.delOps = sent.slice(k);
    out.marks2 = await marks(page);
    out.undoButton = !!await page.$('#status .toastbtn');
    k = sent.length;
    await page.click('#status .toastbtn', { timeout: 5000 });
    await waitMarks(page, 2);
    out.undoOps = sent.slice(k);
    out.marks3 = await marks(page);

    // A reload: the marks come from the project
    await page.reload();
    await page.waitForSelector('.clip', { timeout: 30000 });
    await openPanel(page);
    await waitMarks(page, 2);
    out.reloaded = await marks(page);

    // Remove the reference and Undo: it comes back with its marks and their ids
    k = sent.length;
    await page.click('#refRemove');
    await waitMarks(page, 0);
    await page.click('#status .toastbtn', { timeout: 5000 });
    await waitMarks(page, 2);
    out.refUndoOps = sent.slice(k);
    out.refBack = await marks(page);
    await ctx.close();

    // Phone: Mark and the mark rows fit the window
    const pctx = await browser.newContext({ viewport: { width: 390, height: 844 }, isMobile: true, hasTouch: true });
    const pp = await pctx.newPage();
    pp.on('pageerror', e => out.errors.push('phone: ' + String(e)));
    await pp.goto(url);
    await pp.waitForSelector('#layoutBtn', { timeout: 30000 });
    await pp.waitForTimeout(800);
    await pp.evaluate(() => showComponent('reference'));
    await pp.waitForSelector('#refPick', { state: 'visible', timeout: 10000 });
    await waitMarks(pp, 2);
    await pp.evaluate(() => document.querySelector('#refMarks').scrollIntoView({ block: 'center' }));
    await pp.waitForTimeout(300);
    out.phone = await pp.evaluate(() => {
      const els = [document.getElementById('refMarkBtn'), ...document.querySelectorAll('#refMarks button')];
      return { inside: els.every(el => { const r = el.getBoundingClientRect(); return r.width > 0 && r.left >= 0 && r.right <= innerWidth; }),
               scrollX: document.documentElement.scrollWidth > innerWidth };
    });
    if (shot) await pp.screenshot({ path: path.join(shot, 'agent-daw-reference-marks-phone.png') });
    await pctx.close();
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
