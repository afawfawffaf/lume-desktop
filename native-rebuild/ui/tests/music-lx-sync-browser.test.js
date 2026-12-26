import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile,mkdir} from 'node:fs/promises';
import {createServer} from 'node:http';
import {createRequire} from 'node:module';
import {homedir} from 'node:os';
import path from 'node:path';
import {fileURLToPath} from 'node:url';

test('LX picker repeats, selects lyric-only mode, and reports partial results safely',
  {skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:60000},async()=>{
  const ui=fileURLToPath(new URL('..',import.meta.url));
  const runtime=path.join(homedir(),'.cache/codex-runtimes/codex-primary-runtime/dependencies/node/node_modules');
  const require=createRequire(import.meta.url),{chromium}=require(process.env.LUME_PLAYWRIGHT_DIR||path.join(runtime,'playwright'));
  const server=createServer(async(req,res)=>{
    const pathname=new URL(req.url,'http://localhost').pathname;
    if(pathname==='/')return res.writeHead(200,{'Content-Type':'text/html'}).end('<!doctype html><html style="color-scheme:dark"><head><meta charset="utf-8"><link rel="stylesheet" href="/reference.css"><link rel="stylesheet" href="/app.css"><link rel="stylesheet" href="/settings-frame.css"><link rel="stylesheet" href="/music.css"></head><body style="margin:0;background:#111"><main id="content"></main></body></html>');
    const file=path.resolve(ui,'.'+pathname);
    if(!file.startsWith(ui))return res.writeHead(403).end();
    try{const bytes=await readFile(file);res.writeHead(200,{'Content-Type':({'.js':'text/javascript','.css':'text/css','.webp':'image/webp','.png':'image/png','.svg':'image/svg+xml'})[path.extname(file)]||'application/octet-stream'}).end(bytes);}catch{res.writeHead(404).end();}
  });
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  let browser;
  try{
    browser=await chromium.launch({headless:true,channel:'msedge'});
    const page=await browser.newPage({viewport:{width:1100,height:900}});
    await page.goto(`http://127.0.0.1:${server.address().port}/`);
    await page.evaluate(async()=>{
      const {mountMusicView}=await import('/music-view.js');
      const {createMusicLibrary}=await import('/music-library.js');
      window.commands=[];window.notices=[];window.rev=0;
      const projection=()=>({localTracks:[],localTotal:0,localLoaded:true,localError:controller.state.error,localSync:controller.state.sync,
        localSyncing:controller.state.sync?.active===true,lxLists:controller.state.lists});
      window.controller=createMusicLibrary({send:(action,fields)=>{commands.push({action,...fields});return true;},
        onChange:()=>window.owner?.updateLibrary(projection())});
      window.owner=mountMusicView(document.querySelector('#content'),{localLibrary:controller,library:projection(),
        onNotice:text=>notices.push(text),
        createBackground:()=>({update(){},dispose(){}}),createEffects:()=>({update(){},dispose(){}})});
      window.publish=fields=>controller.receive({version:1,type:'music-library-state',revision:++rev,
        loaded:true,error:'',total:0,offset:0,limit:100,tracks:[],...fields});
      window.lists={lists:[{id:'default',name:'默认列表',songs:2}]};
    });
    const button=page.locator('[data-music-action="sync-lx-lyrics"]');
    for(let attempt=0;attempt<2;attempt++){
      await button.click();
      assert.equal(await page.evaluate(()=>commands.at(-1).action),'list-lists');
      assert.equal(await page.evaluate(()=>publish({lists})),true);
      const dialog=page.getByRole('dialog');
      await dialog.waitFor({state:'visible'});
      assert.equal(await dialog.locator('input[type="checkbox"]').count(),0);
      assert.equal(await dialog.locator('h2').innerText(),'同步 LX 歌词');
      assert.equal(await dialog.locator('button[type="submit"]').innerText(),'只同步歌词');
      await dialog.locator('button[type="submit"]').click();
      assert.deepEqual(await page.evaluate(()=>commands.at(-1)),{action:'sync-lx-lyrics',id:'default'});
      await page.evaluate(()=>publish({sync:{active:true,stage:'lyrics',done:1,total:2}}));
      assert.equal(await button.isDisabled(),true);
      await page.evaluate(()=>publish({sync:{active:false,stage:'lyrics',done:2,total:2,error:'',result:{ok:0,fail:0,skip:2,noid:0,converted:0,
        lyrics:{saved:1,present:0,missing:1,failed:0,skipped:0},details:[{title:'<img src=x onerror=alert(1)>',reason:'lyric-missing'}]}}}));
      assert.equal(await button.isDisabled(),false);
      assert.match(await page.locator('.MusicLxSyncReport').innerText(),/歌词新增 1 首/);
      assert.equal(await page.locator('.MusicLxSyncReport img').count(),0);
      assert.match(await page.evaluate(()=>notices.at(-1)),/未找到 1 首/);
    }
    await page.locator('.MusicLxSyncReport summary').click();
    const evidence=path.resolve(ui,'../../build-artifacts/lx-sync-verification');await mkdir(evidence,{recursive:true});
    await page.screenshot({path:path.join(evidence,'lyrics-sync-results.png'),fullPage:true});
    await button.click();
    await page.evaluate(()=>publish({error:'invalid-lx-db'}));
    assert.equal(await page.getByRole('dialog').count(),0,'a failed list refresh must not reopen stale playlists');
    await page.locator('[data-music-action="sync-lx"]').click();
    await page.evaluate(()=>publish({lists}));
    const download=page.getByRole('dialog');
    assert.equal(await download.locator('h2').innerText(),'下载 LX 歌单音频');
    assert.equal(await download.locator('button[type="submit"]').innerText(),'开始下载音频');
    await download.locator('button[type="submit"]').click();
    assert.deepEqual(await page.evaluate(()=>commands.at(-1)),{action:'sync-lx-list',id:'default',quality:'auto',checkLibrary:true});
    await page.locator('[data-music-action="choose-lx-folder"]').click();
    assert.deepEqual(await page.evaluate(()=>commands.at(-1)),{action:'choose-lx-folder'});
    await page.evaluate(()=>owner.dispose());
  }finally{await browser?.close();await new Promise(resolve=>server.close(resolve));}
});
