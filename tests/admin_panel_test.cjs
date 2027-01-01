// Optional browser smoke test. Run with Node and Playwright installed locally.
const assert = require('node:assert/strict');
const { chromium } = require('playwright');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { pathToFileURL } = require('node:url');

async function run() {
  const html = execFileSync('python3', [path.join(__dirname, '../tools/admin/preview.py')]);
  const folder = fs.mkdtempSync(path.join(os.tmpdir(), 'admin-preview-'));
  const preview = path.join(folder, 'preview.html');
  fs.writeFileSync(preview, html);
  const browser = await chromium.launch({executablePath: process.env.ADMIN_CHROMIUM});
  try {
    const page = await browser.newPage({ viewport: { width: 360, height: 800 }, offline: true });
    const errors = [];
    page.on('pageerror', error => errors.push(error.message));
    page.on('request', request => {
      if (request.url().startsWith('http')) errors.push(request.url());
    });
    await page.goto(pathToFileURL(preview).href);
    assert.equal(await page.locator('#state').textContent(), 'Aktiv');
    assert.equal(await page.locator('#events li').count(), 11);
    if (process.env.ADMIN_SCREENSHOT) {
      await page.setViewportSize({width: 1050, height: 900});
      await page.screenshot({path: process.env.ADMIN_SCREENSHOT, fullPage: true});
      await page.setViewportSize({width: 360, height: 800});
    }
    for (const [file, state] of [['error', 'Fel'], ['unknown', 'Okänd'],
                                 ['disconnected', 'Frånkopplad'], ['connecting', 'Ansluter']]) {
      await page.selectOption('#fixture', file);
      assert.equal(await page.locator('#state').textContent(), state);
      assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), true);
    }
    await page.selectOption('#fixture', 'incompatible');
    assert.equal(await page.locator('#report').isVisible(), false);
    assert.match(await page.locator('#message').textContent(), /version/i);
    await page.goto(pathToFileURL(path.join(__dirname, '../tools/admin/index.html')).href);
    await page.setInputFiles('#file', path.join(__dirname, 'fixtures/admin/active.json'));
    await page.locator('#report').waitFor();
    assert.equal(await page.locator('#state').textContent(), 'Aktiv');
    await page.setInputFiles('#file', {
      name: 'invalid-types.json', mimeType: 'application/json',
      buffer: Buffer.from(JSON.stringify({
        api_version: 1, capabilities: [3], status: {state: 'active'}, events: []
      }))
    });
    await page.locator('#report').waitFor({state: 'hidden', timeout: 2000});
    assert.equal(await page.locator('#message').textContent(), 'Ogiltig rapport.');
    await page.setInputFiles('#file', {
      name: 'invalid.json', mimeType: 'application/json', buffer: Buffer.from('{bad}')
    });
    await page.getByText('Det gick inte att läsa rapporten.', {exact: false}).waitFor();
    assert.deepEqual(errors, []);
  } finally {
    await browser.close();
    fs.unlinkSync(preview);
    fs.rmdirSync(folder);
  }
}
run().catch(error => { console.error(error); process.exitCode = 1; });
