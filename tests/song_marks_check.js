// Song marks for the agent (song_marks_flow in run_tests.py). Opens the UI of
// a running unidaw instance in headless Chromium (playwright, NODE_PATH) with
// the stub "claude" in PATH and the test project song-marks open: the band of
// sm1 in the Marks row; a click on Chorus and + Mark make a mark that covers
// the Chorus and open its card; note, Keys and Save store them; Give to agent
// opens the Agent tab with the mark as the subject; Send passes it as context
// and the stub answers about the mark; Delete removes it, Undo in the status
// line brings it back.
//   node tests/song_marks_check.js --port <port> [--shot <png>] [--phone-shot <png>]
// Output: one JSON line {bands, sm1Text, popOpen, newBand, savedBand, subject,
//   agentOpen, sentContext, answer, subjectAfter, deleted, undone, phoneFits, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const shot = arg('shot');
const phoneShot = arg('phone-shot');

const bands = (page) => page.$$eval('#songMarkLane .smband', els => els.map(e => e.dataset.id).sort());
const band = (page, id) => `#songMarkLane .smband[data-id="${id}"]`;

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector(band(page, 'sm1'), { timeout: 30000 });
    await page.waitForTimeout(600);
    out.bands = await bands(page);
    out.sm1Text = await page.$eval(band(page, 'sm1'), e => e.textContent);

    // Chorus, + Mark: the new band covers the Chorus, its card opens
    await page.click('.section[data-name="Chorus"]');
    await page.waitForFunction(() => selectedSection === 'Chorus', null, { timeout: 3000 });
    await page.click('#songMarkBtn');
    await page.waitForSelector('#smNote', { state: 'visible', timeout: 5000 });
    out.popOpen = true;
    const geo = await page.evaluate(() => {
      const b = document.querySelector('#songMarkLane .smband[data-id="sm2"]').getBoundingClientRect();
      const c = document.querySelector('.section[data-name="Chorus"]').getBoundingClientRect();
      return { dl: Math.abs(b.left - c.left), dr: Math.abs(b.right - c.right) };
    });
    out.newBand = geo.dl <= 2 && geo.dr <= 2;

    // Note, Keys, Save
    await page.fill('#smNote', 'Keys too loud here');
    await page.check('.smpop .smtracks label[data-name="Keys"] input');
    await page.click('#smSaveBtn');
    await page.waitForFunction(() => !document.querySelector('#swatchPop')
      && /Keys too loud here/.test((document.querySelector('#songMarkLane .smband[data-id="sm2"]') || {}).textContent || ''), null, { timeout: 5000 });
    out.savedBand = await page.$eval(band(page, 'sm2'), e => e.textContent);

    // Give to agent: the Agent tab with the subject above the input
    await page.click(band(page, 'sm2'));
    await page.waitForSelector('#smAgentBtn', { state: 'visible', timeout: 5000 });
    await page.click('#smAgentBtn');
    await page.waitForSelector('#agentSubject:not([hidden])', { timeout: 5000 });
    out.subject = await page.$eval('#agentSubject span', e => e.textContent);
    await page.waitForFunction(() => agentState && agentState.agent.running && !document.querySelector('#agentInput').disabled, null, { timeout: 15000 });
    out.agentOpen = await page.$eval('#agentInput', e => e.getBoundingClientRect().height > 0);
    if (shot) await page.screenshot({ path: shot });

    // Send: the message carries the mark, the stub answers about it
    // (the chat keeps the earlier steps of this instance: count the answers)
    const answers = () => page.$$eval('#agentLog .amsg', els => els.filter(e => e.textContent.startsWith('About sm2')).length);
    const before = await answers();
    await page.fill('#agentInput', 'What should I change here?');
    await page.click('#agentSendBtn');
    await page.waitForFunction((n) => [...document.querySelectorAll('#agentLog .amsg')].filter(e => e.textContent.startsWith('About sm2')).length > n,
                               before, { timeout: 20000 });
    const last = (await page.$$('#agentLog .amsg.user')).pop();
    out.sentContext = await last.$eval('.actx', e => e.textContent).catch(() => '');
    out.answer = await page.$$eval('#agentLog .amsg', els => (els.map(e => e.textContent).filter(t => t.startsWith('About sm2')).pop() || ''));
    out.subjectAfter = await page.$eval('#agentSubject', e => e.hidden);

    // Delete, then Undo in the status line
    await page.click(band(page, 'sm2'));
    await page.waitForSelector('#smDelBtn', { state: 'visible', timeout: 5000 });
    await page.click('#smDelBtn');
    await page.waitForFunction(() => !document.querySelector('#songMarkLane .smband[data-id="sm2"]'), null, { timeout: 5000 });
    out.deleted = true;
    await page.click('#status button');
    await page.waitForSelector(band(page, 'sm2'), { timeout: 5000 });
    out.undone = true;

    if (phoneShot) {
      const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, deviceScaleFactor: 2 });
      phone.on('pageerror', e => out.errors.push(String(e)));
      await phone.goto(`http://127.0.0.1:${port}/ui`);
      await phone.waitForSelector('#songMarkLane .smband[data-id="sm2"]', { timeout: 30000 });
      await phone.waitForTimeout(600);
      await phone.click('#songMarkLane .smband[data-id="sm1"]');
      await phone.waitForSelector('#smAgentBtn', { state: 'visible', timeout: 5000 });
      out.phoneFits = await phone.evaluate(() => {
        const r = document.querySelector('#swatchPop').getBoundingClientRect();
        return r.left >= 0 && r.right <= innerWidth && r.bottom <= innerHeight;
      });
      await phone.screenshot({ path: phoneShot });
    }
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
