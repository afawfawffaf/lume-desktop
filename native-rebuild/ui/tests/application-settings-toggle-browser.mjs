// Minimal probe: does the dynamic-wallpaper switch actually render, reflect the
// host value, and send the right command when clicked? Runs the real index.html
// and app.js with only the native bridge replaced.
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';
import fs from 'node:fs';
import path from 'node:path';
import http from 'node:http';

const {chromium} = createRequire(import.meta.url)(path.resolve(process.argv[2]));
const ui = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

function installNativeFixture(initialSettings) {
  const listeners = new Set(), commands = [];
  let settings = {version:1, type:'app-settings-state', revision:1, language:'zh-CN',
    balancedMode:true, autostart:false, busy:false, error:'',
    update:{status:'idle', version:'', progress:0}, ...initialSettings};
  const account = {version:1, type:'account-state', revision:1, status:'signed-out', busy:false,
    error:'', profile:null};
  const island = {version:1, type:'dynamicIsland-state', enabled:false, running:false, locked:true,
    expanded:false, focusing:false, finished:false, remaining:0, hideFullscreen:true, topmost:false,
    hover:false, autoHide:true, size:'standard', material:'none', shape:'capsule', leftWidget:0,
    rightWidget:0, loadStatus:'loaded', error:'', result:'snapshot', saved:false};
  const wallpaper = {version:1, type:'wallpaper-state', revision:1, status:'idle', error:'',
    loadStatus:'fresh', playerAvailable:true, catalogStatus:'ready', catalogError:'', likedIds:[],
    catalog:[], library:[], displays:[], download:{id:'',status:'idle',received:0,total:0,error:''},
    pauseFullscreen:false};
  const receive = message => listeners.forEach(l => l({data: message}));
  window.harness = {commands, receive,
    navigate: section => receive({version:1, type:'navigate', page:'applicationSettings', section}),
    settingsSnapshot(fields={}) { settings={...settings,...fields,revision:settings.revision+1}; receive(settings); },
    accountSnapshot(fields={}) { receive({...account,...fields,revision:account.revision+1}); }};
  window.chrome = {webview:{
    addEventListener(type, l) { if(type==='message') listeners.add(l); },
    removeEventListener(type, l) { if(type==='message') listeners.delete(l); },
    postMessage(command) {
      commands.push(command);
      if(command==='v1|ready') queueMicrotask(()=>{receive(settings);receive(wallpaper);receive(island);});
      if(command?.scope==='app-settings' && command.action==='snapshot') queueMicrotask(()=>receive(settings));
      if(command?.scope==='account' && command.action==='snapshot') queueMicrotask(()=>receive(account));
      // Echo a save back the way the host would confirm it.
      if(command?.scope==='app-settings' && command.action==='dynamicWallpaper') {
        settings = {...settings, dynamicWallpaper: command.value, revision: settings.revision+1};
        queueMicrotask(()=>receive(settings));
      }
    },
  }};
}

const server = http.createServer((req, res) => {
  const route = new URL(req.url, 'http://localhost').pathname;
  const relative = route === '/' ? 'index.html' : decodeURIComponent(route).replace(/^\/+/, '');
  const file = path.join(ui, relative);
  if (!fs.existsSync(file) || !fs.statSync(file).isFile()) {
    res.writeHead(404).end(); return;
  }
  res.setHeader('Content-Type', ({'.css':'text/css','.js':'text/javascript',
    '.html':'text/html;charset=utf-8'})[path.extname(file)] || 'application/octet-stream');
  res.end(fs.readFileSync(file));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));

const report = [];
const check = (ok, label) => { report.push(`${ok ? 'PASS' : 'FAIL'}: ${label}`); if (!ok) throw new Error(label); };

let browser;
try {
  browser = await chromium.launch({headless: true, channel: 'msedge'});
  const base = `http://127.0.0.1:${server.address().port}/`;

  // Case 1: a fresh host reports the switch off.
  for (const hostValue of [false, true]) {
    const page = await browser.newPage({viewport:{width:1280,height:800}});
    page.setDefaultTimeout(8000);
    await page.addInitScript(installNativeFixture, {dynamicWallpaper: hostValue});
    await page.goto(base);
    await page.waitForFunction(() => harness.commands.includes('v1|ready'));
    await page.locator('[data-titlebar-settings]').click();
    await page.locator('button[data-settings-section="general"]').click();
    await page.waitForSelector('[data-settings-panel="general"]:not([hidden])');
    // The page refuses to save until it has applied a host snapshot.
    await page.waitForFunction(() =>
      document.querySelector('[data-setting="balancedMode"]')
        ?.getAttribute('aria-checked') !== null);

    const toggle = page.locator('[data-setting="dynamicWallpaper"]');
    const count = await toggle.count();
    check(count === 1, `the switch renders exactly once (host=${hostValue})`);
    check(await toggle.isVisible(), `the switch is visible (host=${hostValue})`);
    check(await toggle.isChecked() === hostValue,
      `the switch reflects the host value (host=${hostValue}, shown=${await toggle.isChecked()})`);

    const label = await page.locator('[data-settings-panel="general"] [data-settings-text="dynamicWallpaper"]').first().textContent();
    check(label.trim().length > 0, `the switch has a visible label: "${label.trim()}"`);
    const description = await page.locator('[data-settings-text="dynamicWallpaperDescription"]').first().textContent();
    check(description.includes('Wallpaper Engine'),
      'the description tells the user it conflicts with wallpaper tools');

    // Click to the opposite value and confirm the command the host receives.
    await toggle.click();
    const sent = await page.evaluate(() => harness.commands.filter(c =>
      c?.scope === 'app-settings' && c.action === 'dynamicWallpaper'));
    check(sent.length === 1, `clicking sends exactly one command (got ${sent.length})`);
    check(sent[0].value === !hostValue,
      `the command carries the new value (sent=${sent[0].value}, host=${hostValue})`);

    await page.close();
  }
} catch (error) {
  report.push('FAIL: ' + (error && error.message ? error.message : String(error)));
  report.push('STACK: ' + (error && error.stack ? String(error.stack).split('\n').slice(0,4).join(' | ') : ''));
} finally {
  if (browser) await browser.close();
  server.close();
}
const failed = report.filter(line => line.startsWith("FAIL"));
for (const line of report) console.log(line);
if (failed.length) {
  console.error(`settings-toggle-browser: ${failed.length} failure(s)`);
  process.exit(1);
}
console.log("settings-toggle-browser: all checks passed");
