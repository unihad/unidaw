// The Agent tab of the Flow UI (agent_cli_flow in run_tests.py). Opens the UI
// of a running unidaw instance in headless Chromium (playwright, NODE_PATH)
// whose agent CLI already runs, opens the tab Agent, sends a message with
// Enter and waits until its tool call shows a mark and the turn has ended.
// With --md a second message follows (the stub answers "stub: <message>"):
// md = the tags of that answer and its text, so Markdown shows formatted.
// With --table a message with Markdown tables follows: table = the cells of the
// tables in that answer, its other blocks, and per window width (desktop,
// phone) whether the chat stays as wide as its panel and which table scrolls.
// With --track <message> --name <track> a last message (the agent creates the
// track <track>) goes with Enter, then "draft" is typed into the field at once:
// follow = does the timeline row of the track appear while the focus stays in
// the field, and do the typed text and the caret survive the redraw.
//   node tests/agent_chat_check.js --port <port> --text <message> [--md <message>] [--table <message>] [--track <message> --name <track>] [--shot <png>]
// Output: one JSON line {button, info, before, clis, cli, cliDisabled, lines, sent, inputAfter, sendDisabled, md, table, follow, errors}
const { chromium } = require('playwright');

const args = process.argv.slice(2);
const arg = (name, dflt) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : dflt; };
const port = arg('port');
const text = arg('text');
const shot = arg('shot');
const md = arg('md');

(async () => {
  const browser = await chromium.launch();
  const out = { errors: [] };
  try {
    const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
    page.on('pageerror', e => out.errors.push(String(e)));
    const sent = [];
    page.on('request', rq => {
      if (!rq.url().endsWith('/command')) return;
      let body = {};
      try { body = JSON.parse(rq.postData() || '{}'); } catch (e) {}
      if (body.op === 'agentSend') sent.push(body);
    });

    await page.goto(`http://127.0.0.1:${port}/ui`);
    await page.waitForSelector('#audioBtn', { timeout: 30000 });
    await page.waitForTimeout(800);
    await page.click('.docktab[data-tab="agent"]');
    await page.waitForFunction(() => document.querySelector('#agentStartBtn').textContent === 'Stop', null, { timeout: 5000 });
    out.button = await page.textContent('#agentStartBtn');
    out.info = await page.textContent('#agentInfo');
    out.before = await page.$$eval('#agentLog .amsg', els => els.length);
    out.clis = await page.$$eval('#agentCli option', els => els.map(o => [o.value, o.textContent]));
    out.cli = await page.inputValue('#agentCli');
    out.cliDisabled = await page.isDisabled('#agentCli');

    await page.fill('#agentInput', text);
    await page.press('#agentInput', 'Enter');
    // the turn has ended: the last line is the answer after a tool line with a mark
    await page.waitForFunction(n => {
      const els = [...document.querySelectorAll('#agentLog .amsg')].slice(n);
      return els.some(e => e.classList.contains('tool') && e.querySelector('.ok, .bad'))
        && !agentState.agent.busy;
    }, out.before, { timeout: 15000 });
    out.lines = await page.$$eval('#agentLog .amsg', (els, n) => els.slice(n).map(e => ({ cls: e.className, text: e.textContent })), out.before);
    out.sent = sent;
    out.inputAfter = await page.inputValue('#agentInput');
    out.sendDisabled = await page.isDisabled('#agentSendBtn');
    if (md) {
      const n = await page.$$eval('#agentLog .amsg', els => els.length);
      await page.fill('#agentInput', md);
      await page.press('#agentInput', 'Enter');
      await page.waitForFunction(n => [...document.querySelectorAll('#agentLog .amsg')].slice(n).some(e => e.className === 'amsg '),
        n, { timeout: 15000 });
      out.md = await page.$$eval('#agentLog .amsg', (els, n) => {
        const a = els.slice(n).find(e => e.className === 'amsg ');
        return { tags: [...a.querySelectorAll('*')].map(x => x.tagName.toLowerCase()), text: a.textContent,
                 strong: [...a.querySelectorAll('strong')].map(x => x.textContent),
                 em: [...a.querySelectorAll('em')].map(x => x.textContent),
                 li: [...a.querySelectorAll('li')].map(x => x.textContent),
                 code: [...a.querySelectorAll('code')].map(x => x.textContent),
                 pre: [...a.querySelectorAll('pre')].map(x => x.textContent),
                 injected: !!document.querySelector('#agentLog img, #agentLog script, #agentLog b') };
      }, n);
    }
    const table = arg('table');
    if (table) {
      const n = await page.$$eval('#agentLog .amsg', els => els.length);
      await page.fill('#agentInput', table);
      await page.press('#agentInput', 'Enter');
      await page.waitForFunction(n => [...document.querySelectorAll('#agentLog .amsg')].slice(n).some(e => e.className === 'amsg ')
        && !agentState.agent.busy, n, { timeout: 15000 });
      out.table = await page.$$eval('#agentLog .amsg', (els, n) => {
        const a = els.slice(n).find(e => e.className === 'amsg ');
        a.id = 'tableAnswer';
        return { blocks: [...a.children].map(x => x.className || x.tagName.toLowerCase()),
                 texts: [...a.children].filter(x => !x.className).map(x => x.textContent),
                 rows: [...a.querySelectorAll('table')].map(t => [...t.rows].map(r => [...r.cells].map(c => c.textContent))),
                 heads: [...a.querySelectorAll('th')].map(x => x.textContent),
                 align: [...a.querySelectorAll('table')[0].rows[1].cells].map(c => getComputedStyle(c).textAlign),
                 strong: [...a.querySelectorAll('td strong')].map(x => x.textContent),
                 code: [...a.querySelectorAll('td code')].map(x => x.textContent),
                 injected: !!a.querySelector('img, script, b') };
      }, n);
      out.table.sizes = {};
      for (const [name, width, height] of [['desktop', 1400, 900], ['phone', 390, 844]]) {
        await page.setViewportSize({ width, height });
        await page.waitForTimeout(500);
        await page.$eval('#tableAnswer', a => a.scrollIntoView({ block: 'start' }));
        out.table.sizes[name] = await page.evaluate(() => {
          const log = document.querySelector('#agentLog'), a = document.querySelector('#tableAnswer');
          const cells = [...a.querySelectorAll('th, td')].filter(c => c.textContent);
          // a word broken inside gives its text node more line boxes than words
          const broken = cells.filter(c => {
            const r = document.createRange(); r.selectNodeContents(c);
            const tops = new Set([...r.getClientRects()].map(q => Math.round(q.bottom)));
            return !/\s|-/.test(c.textContent) && tops.size > 1;
          }).map(c => c.textContent);
          return { shown: a.clientWidth > 0, logFits: log.scrollWidth <= log.clientWidth && document.documentElement.scrollWidth <= innerWidth,
                   answerFits: a.getBoundingClientRect().right <= log.getBoundingClientRect().right + 1,
                   scrolls: [...a.querySelectorAll('.mdtable')].map(b => b.scrollWidth > b.clientWidth), broken };
        });
        if (arg('tableshot')) {   // without the shade of the guide; the second one at the wide table
          await page.evaluate(() => api('guideStop'));
          await page.waitForFunction(() => document.querySelector('#guideBox').style.display === 'none', null, { timeout: 5000 });
          await page.screenshot({ path: arg('tableshot') + '-' + name + '.png' });
          await page.$$eval('#tableAnswer .mdtable', b => b[1].scrollIntoView({ block: 'center' }));
          await page.screenshot({ path: arg('tableshot') + '-wide-' + name + '.png' });
        }
      }
      await page.setViewportSize({ width: 1400, height: 900 });
      await page.waitForTimeout(300);
    }
    const track = arg('track');
    const name = arg('name');
    if (track) {
      const row = '#linearTracks .ltrow[data-name="' + name + '"]';
      out.follow = { rowBefore: !!(await page.$(row)) };
      await page.fill('#agentInput', track);
      await page.press('#agentInput', 'Enter');
      // the message is sent once the field is empty; the agent waits 1 s
      // before it creates the track, so the redraw comes while "draft" stands
      await page.waitForFunction(() => document.querySelector('#agentInput').value === '', null, { timeout: 5000 });
      await page.keyboard.type('draft');
      let seen = true;
      try { await page.waitForSelector(row, { timeout: 8000 }); } catch (e) { seen = false; }
      out.follow.row = seen;
      Object.assign(out.follow, await page.evaluate(() => {
        const a = document.activeElement;
        return { focus: a && a.id, value: a && a.value, caret: a && a.selectionStart };
      }));
    }
    if (shot) await page.screenshot({ path: shot });
  } catch (e) {
    out.errors.push(String(e).split('\n')[0]);
  } finally {
    await browser.close();
  }
  console.log(JSON.stringify(out));
})();
