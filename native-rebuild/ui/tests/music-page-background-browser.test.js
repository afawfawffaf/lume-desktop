import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile, mkdir, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {createRequire} from 'node:module';
import {homedir} from 'node:os';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {MUSIC_VISUALIZERS} from '../music-visualizer.js';
import {DEFAULT_MUSIC_PREFERENCES} from '../music-preference-values.js';

test('desktop music page exposes the selected background through every lyric style',
  {skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:180000},async()=>{
  const ui=fileURLToPath(new URL('..',import.meta.url));
  const runtime=path.join(homedir(),'.cache/codex-runtimes/codex-primary-runtime/dependencies/node/node_modules');
  const require=createRequire(import.meta.url),{chromium}=require(process.env.LUME_PLAYWRIGHT_DIR||path.join(runtime,'playwright'));
  const {PNG}=require(process.env.LUME_PNGJS_DIR||path.join(runtime,'pngjs'));
  const picture=new PNG({width:64,height:64});
  for(let i=0;i<picture.data.length;i+=4)picture.data.set([20,200,150,255],i);
  const bytes=PNG.sync.write(picture);
  const videoBytes=await readFile(new URL('./fixtures/music-background.webm',import.meta.url));
  const evidence=path.resolve(ui,`../../build-artifacts/native-rebuild/music-page-background-${Date.now()}`);
  await mkdir(evidence,{recursive:true});
  const server=createServer(async(req,res)=>{
    const pathname=new URL(req.url,'http://localhost').pathname;
    if(pathname==='/favicon.ico')return res.writeHead(204).end();
    if(pathname.endsWith('/media.png'))return res.writeHead(200,{'Content-Type':'image/png','Access-Control-Allow-Origin':'*'}).end(bytes);
    if(pathname.endsWith('/media.webm'))return res.writeHead(200,{'Content-Type':'video/webm','Access-Control-Allow-Origin':'*'}).end(videoBytes);
    const file=path.resolve(ui,'.'+pathname);
    if(!file.startsWith(ui))return res.writeHead(403).end();
    try{res.setHeader('Content-Type',({'.html':'text/html','.js':'text/javascript','.css':'text/css','.webp':'image/webp'})[path.extname(file)]||'application/octet-stream');res.end(await readFile(file));}
    catch{res.writeHead(404).end();}
  });
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  let browser;
  const report=[];
  try{
    browser=await chromium.launch({headless:true,channel:'msedge'});
    const page=await browser.newPage({viewport:{width:700,height:440}}),errors=[];
    page.on('pageerror',error=>errors.push(error.message));
    await page.route('https://lume-music.local/**',route=>route.fulfill({status:200,headers:{'content-type':'image/png','access-control-allow-origin':'*'},body:bytes}));
    await page.addInitScript(()=>{
      const listeners=new Set();
      window.blockedMedia=[];
      document.addEventListener('securitypolicyviolation',event=>{if(/^(img|media)-src$/.test(event.effectiveDirective))blockedMedia.push(event.blockedURI);});
      window.harness={commands:[],receive:message=>listeners.forEach(listener=>listener({data:{version:1,
        ...(message.type==='music-background-state'?{request:0,status:'ready',error:''}:{}),...message}}))};
      window.chrome={webview:{addEventListener:(_,listener)=>listeners.add(listener),postMessage:message=>{
        harness.commands.push(message);
        if(message.type==='music-page-window'&&['desktop-fullscreen','restore-card'].includes(message.action))queueMicrotask(()=>harness.receive({type:'music-page-window-state',fullscreen:message.action==='desktop-fullscreen'}));
        if(message.scope==='music-background'&&message.action==='catalog')queueMicrotask(()=>harness.receive({type:'music-background-catalog',request:message.request,status:'ready',error:'',total:1,selectedId:'',items:[{id:'local-forest',name:'本地壁纸测试',type:'image',thumbnailUrl:`${location.origin}/${'a'.repeat(64)}/media.png`}]}));
        if(message.scope==='music-background'&&message.action==='select')queueMicrotask(()=>harness.receive({type:'music-background-state',request:message.request,revision:message.revision+1,media:{id:'local-forest',name:'本地壁纸测试',kind:'image',mimeType:'image/png',url:`${location.origin}/${'a'.repeat(64)}/media.png`}}));
      }}};
    });
    await page.goto(`http://127.0.0.1:${server.address().port}/music-page.html`);
    await page.waitForFunction(()=>harness.commands.some(command=>command.action==='ready'));
    await page.evaluate(url=>{
      harness.receive({type:'music-background-state',revision:1,media:{id:'background-fixture',name:'Fixture',kind:'image',mimeType:'image/png',url}});
      harness.receive({type:'music-state',current:{id:'fixture',title:'背景测试',artist:'Lume',album:'',artwork:''},timeline:{position:13,duration:60},playing:false});
      harness.receive({type:'music-lyrics',trackId:'fixture',lines:Array.from({length:10},(_,i)=>({startTime:i*6,endTime:i*6+6,fullText:'风穿过了山谷',words:[],translation:''}))});
    },`http://127.0.0.1:${server.address().port}/${'a'.repeat(64)}/media.png`);
    await page.waitForFunction(()=>{
      const canvas=document.querySelector('.MusicPageBackdrop');
      return canvas?.getContext('2d').getImageData(10,10,1,1).data[1]>100;
    });
    for(const {id:mode} of MUSIC_VISUALIZERS){
      await page.evaluate(preferences=>harness.receive({type:'music-preferences-state',revision:2,preferences}),{...DEFAULT_MUSIC_PREFERENCES,mode});
      await page.waitForFunction(mode=>{const stage=document.querySelector('[data-music-page-stage]');return stage?.dataset.visualizerMode===mode&&stage.dataset.visualizerState==='ready';},mode);
      const frame=mode==='gallery'||mode==='3d'||mode==='lumiere'?null:page.frames().find(frame=>frame.url().endsWith('#'+mode));
      if(frame)await frame.waitForSelector('#reference-stage[data-reference-state="ready"]');
      await page.waitForTimeout(650);
      const shot=await page.screenshot({path:path.join(evidence,`${mode}.png`)});
      const png=PNG.sync.read(shot);let visible=0;
      for(let i=0;i<png.data.length;i+=4)if(png.data[i+1]>70&&png.data[i+1]>png.data[i]*2&&png.data[i+2]>png.data[i]*2)visible++;
      report.push({mode,backgroundRatio:visible/(png.width*png.height)});
      await page.evaluate(()=>{document.body.style.background='#bd406e';harness.receive({type:'music-background-state',revision:3,media:null});});
      await page.waitForTimeout(180);
      const transparent=PNG.sync.read(await page.screenshot({path:path.join(evidence,`${mode}-desktop.png`)}));
      let desktop=0;
      for(let i=0;i<transparent.data.length;i+=4)if(transparent.data[i]>70&&transparent.data[i]>transparent.data[i+1]*1.6&&transparent.data[i+2]>40)desktop++;
      assert.ok(desktop>transparent.width*transparent.height*0.15,`${mode}: desktop is covered with no background selected`);
      await page.evaluate(url=>{document.body.style.background='transparent';harness.receive({type:'music-background-state',revision:4,media:{id:'background-fixture',name:'Fixture',kind:'image',mimeType:'image/png',url}});},`http://127.0.0.1:${server.address().port}/${'a'.repeat(64)}/media.png`);
      await page.waitForFunction(()=>document.querySelector('.MusicPageBackdrop')?.getContext('2d').getImageData(10,10,1,1).data[1]>100);
    }
    await writeFile(path.join(evidence,'report.json'),JSON.stringify(report,null,2));
    for(const result of report)assert.ok(result.backgroundRatio>0.15,`${result.mode}: background covered (${result.backgroundRatio})`);
    // A paused renderer must update immediately when media is replaced or cleared.
    await page.evaluate(()=>harness.receive({type:'music-background-state',revision:2,media:{id:'background-fixture',name:'Virtual host image',kind:'image',mimeType:'image/png',url:'https://lume-music.local/background-fixture.png'}}));
    await page.waitForTimeout(600);
    assert.deepEqual(await page.evaluate(()=>blockedMedia),[]);
    await page.evaluate(()=>harness.receive({type:'music-background-state',revision:3,media:null}));
    assert.equal(await page.locator('.MusicPageBackdrop').count(),0);
    await page.evaluate(url=>harness.receive({type:'music-background-state',revision:4,media:{id:'background-video',name:'Video fixture',kind:'video',mimeType:'video/webm',url}}),`http://127.0.0.1:${server.address().port}/${'b'.repeat(64)}/media.webm`);
    await page.waitForFunction(()=>document.querySelector('.MusicPageBackdrop')?.getContext('2d').getImageData(10,10,1,1).data[1]>100);
    await page.waitForTimeout(500);
    const videoShot=PNG.sync.read(await page.screenshot({path:path.join(evidence,'tempera-video.png')}));
    let videoVisible=0;
    for(let i=0;i<videoShot.data.length;i+=4)if(videoShot.data[i+1]>35&&videoShot.data[i+1]>videoShot.data[i]*2&&videoShot.data[i+2]>videoShot.data[i]*2)videoVisible++;
    assert.ok(videoVisible>videoShot.width*videoShot.height*0.15,'video background remains visible after clearing and replacing an image');
    assert.deepEqual(await page.evaluate(()=>blockedMedia),[]);
    assert.deepEqual(errors,[]);
    assert.equal(await page.locator('.MusicPageClose').count(),0);
    await page.locator('#music-page').click({button:'right',position:{x:200,y:100}});
    await page.getByRole('menuitem',{name:'关闭卡片',exact:true}).click();
    assert.ok(await page.evaluate(()=>harness.commands.some(command=>command.type==='music-page-window'&&command.action==='close')));
    await page.evaluate(()=>harness.receive({type:'music-background-state',revision:5,media:null}));
    assert.equal(await page.locator('.MusicPageBackdrop').count(),0);
    await page.locator('#music-page').click({button:'right',position:{x:200,y:100}});
    await page.locator('[data-music-card-menu-toggle="background"]').click();
    await page.getByRole('menuitem',{name:'Lume 本地壁纸',exact:true}).click();
    await page.getByRole('button',{name:'使用壁纸：本地壁纸测试',exact:true}).click();
    await page.waitForFunction(()=>!document.querySelector('dialog')&&!!document.querySelector('.MusicPageBackdrop'));
    assert.ok(await page.evaluate(()=>harness.commands.some(command=>command.scope==='music-background'&&command.action==='select'&&command.id==='local-forest')));
    await page.locator('#music-page').click({button:'right',position:{x:200,y:100}});
    await page.getByRole('menuitem',{name:'全屏桌面歌词',exact:true}).click();
    await page.waitForFunction(()=>document.querySelector('#music-page').classList.contains('is-desktop-fullscreen'));
    assert.equal(await page.locator('.MusicPageBackdrop').count(),0,'fullscreen transparently uses desktop without clearing saved background');
    const commandsBefore=await page.evaluate(()=>harness.commands.length);
    await page.locator('#music-page').dblclick({position:{x:200,y:100}});
    assert.equal(await page.evaluate(()=>harness.commands.length),commandsBefore,'fullscreen never starts dragging or closes on double click');
    await page.keyboard.press('Escape');
    await page.waitForSelector('.MusicPageBackdrop');
    assert.equal(await page.locator('#music-page.is-desktop-fullscreen').count(),0);
    await page.locator('#music-page').click({button:'right',position:{x:200,y:100}});
    await page.getByRole('menuitem',{name:'全屏桌面歌词',exact:true}).click();
    await page.locator('#music-page').click({button:'right',position:{x:200,y:100}});
    await page.getByRole('menuitem',{name:'还原为卡片',exact:true}).click();
    await page.waitForSelector('.MusicPageBackdrop');
  }finally{await browser?.close();await new Promise(resolve=>server.close(resolve));}
});
