import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile,mkdir} from 'node:fs/promises';
import {createServer} from 'node:http';
import {createRequire} from 'node:module';
import {homedir} from 'node:os';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {initialState} from '../state.js';
import {MUSIC_COMPONENTS,musicComponentControls,createMusicComponentControls} from '../music-component-controls.js';

test('music component switches use independent native state and saving guards',()=>{
  const original=initialState(),before=JSON.stringify(original),sent=[];
  const controller=createMusicComponentControls({send:(...args)=>{sent.push(args);return true;}});
  controller.toggle('dock');
  const controls=musicComponentControls(controller.state);
  // 本 fork 在列表末尾加了 music（桌面音乐卡片自身也可独立控制），
  // 这里跟着 MUSIC_COMPONENTS 走，避免以后再加组件又要改一遍。
  assert.equal(controls.length,MUSIC_COMPONENTS.length);
  assert.deepEqual(controls.find(item=>item.id==='dock'),{id:'dock',label:'Dock 栏',enabled:true,pending:true,error:''});
  assert.deepEqual(sent,[['setVisible',{id:'dock',value:false}]]);
  assert.equal(JSON.stringify(original),before);
});

test('music settings route only independent visibility commands and preserve controls on rollback',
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
      const {initialState}=await import('/state.js');
      const {initialMusicState}=await import('/music.js');
      const {MUSIC_COMPONENTS,musicComponentControls,createMusicComponentControls}=await import('/music-component-controls.js');
      window.fixture=initialState();window.commands=[];
      window.resolverCommands=[];
      window.originalState=JSON.stringify(fixture);
      window.controller=createMusicComponentControls({send:(...args)=>{commands.push(args);return true;},onChange:()=>owner?.updateDesktopControls()});
      window.owner=mountMusicView(document.querySelector('#content'),{snapshot:initialMusicState(),viewState:{screen:'desktop'},
        desktopControls:{state:{enabled:true,pending:false},setEnabled(){}},getComponentControls:()=>musicComponentControls(controller.state),
        onComponentToggle:id=>controller.toggle(id),
        localLibrary:{state:{lxResolver:''},setLxResolver:value=>{resolverCommands.push(value);return true;}},
        createBackground:()=>({update(){},dispose(){}}),createEffects:()=>({update(){},dispose(){}})});
    });
    await page.locator('[data-music-lx-resolver]').fill('https://resolver.example/{src}?id={id}&level={level}');
    await page.locator('[data-music-action="save-lx-resolver"]').click();
    assert.deepEqual(await page.evaluate(()=>resolverCommands),['https://resolver.example/{src}?id={id}&level={level}']);
    for(const item of MUSIC_COMPONENTS){
      const button=page.locator(`[data-music-component-toggle="${item.id}"]`);
      await button.click();
      assert.equal(await button.getAttribute('aria-checked'),'true','wait for native confirmation');
      assert.equal(await button.isDisabled(),true,'guard while native save is pending');
      assert.deepEqual(await page.evaluate(()=>commands.at(-1)),['setVisible',{id:item.id,value:false}]);
      await page.evaluate(id=>controller.receive({version:1,type:'music-components-state',components:{...controller.state.components,[id]:false},error:''}),item.id);
      assert.equal(await button.getAttribute('aria-checked'),'false');
      await button.click();
      assert.deepEqual(await page.evaluate(()=>commands.at(-1)),['setVisible',{id:item.id,value:true}]);
      await page.evaluate(()=>controller.receive({version:1,type:'music-components-state',components:{...controller.state.components},error:'save'}));
      assert.equal(await button.getAttribute('aria-checked'),'false','failed native write retains confirmed preference');
    }
    assert.equal(await page.evaluate(()=>JSON.stringify(fixture)===originalState),true,'all original component settings are untouched');
    const evidence=path.resolve(ui,'../../build-artifacts/music-component-settings');await mkdir(evidence,{recursive:true});
    await page.evaluate(()=>{document.querySelector('.settings-body').scrollTop=0;});
    await page.screenshot({path:path.join(evidence,'settings.png'),fullPage:true});
    await page.evaluate(()=>owner.dispose());
  }finally{await browser?.close();await new Promise(resolve=>server.close(resolve));}
});
