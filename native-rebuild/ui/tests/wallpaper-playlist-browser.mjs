import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';
import fs from 'node:fs';
import path from 'node:path';
import http from 'node:http';
const {chromium}=createRequire(import.meta.url)(path.resolve(process.argv[2]));
const ui=path.resolve(path.dirname(fileURLToPath(import.meta.url)),'..');

function fixture(){
  const commands=[],listeners=new Set();
  const library=Array.from({length:10},(_,i)=>({id:"we-"+(i+1),title:"示例壁纸 "+(i+1),
    kind:"video",thumbnail:"",url:"",bytes:1024,workshop:true,workshopType:"video",official:false,missing:false}));
  const playlist={name:"白天",items:library.slice(0,9).map(item=>item.id),delay:30,
    durations:{"we-1":4},index:0,enabled:true,order:"sorted",switchAt:Date.now()+240000,remainingMs:240000};
  const state={version:1,type:"wallpaper-state",revision:1,status:"idle",error:"",loadStatus:"fresh",
    playerAvailable:true,catalogStatus:"ready",catalogError:"",catalog:[],library,displays:[],
    download:{id:"",status:"idle",received:0,total:0,error:""},pauseFullscreen:false,playlist,
    playlistSaved:[{name:"白天",count:9,delay:30,order:"sorted",keys:[18,73]}]};
  const publish=()=>listeners.forEach(listener=>listener({data:structuredClone({...state,revision:++state.revision})}));
  window.harness={commands,playlist,publish};
  window.chrome={webview:{
    addEventListener(type,listener){if(type==="message")listeners.add(listener);},
    removeEventListener(type,listener){listeners.delete(listener);},
    postMessage(command){commands.push(command);if(command==="v1|ready")queueMicrotask(publish);}
  }};
}
const server=http.createServer((req,res)=>{
  const route=new URL(req.url,'http://localhost').pathname;
  const file=path.resolve(ui,'.'+(route==='/'?'/index.html':route));
  if(!file.startsWith(ui+path.sep) || !fs.existsSync(file) || !fs.statSync(file).isFile()) {res.writeHead(404).end();return;}
  res.setHeader('Content-Type',({'.css':'text/css','.js':'text/javascript','.html':'text/html;charset=utf-8','.svg':'image/svg+xml','.png':'image/png',
    '.webp':'image/webp','.ttf':'font/ttf','.otf':'font/otf'})[path.extname(file)] || 'application/octet-stream');
  res.end(fs.readFileSync(file));
});
await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));

const errors=[];
const browser=await chromium.launch({headless:true,channel:"msedge"});
try {
  const page=await browser.newPage({viewport:{width:1280,height:720}});
  page.setDefaultTimeout(4000);
  page.on("pageerror",e=>{errors.push(e.message);console.error(e.message);});
  await page.addInitScript(fixture);
  await page.goto(`http://127.0.0.1:${server.address().port}/`);
  await page.waitForFunction(()=>harness.commands.includes("v1|ready"));
  await page.locator('[data-view="wallpaperLocal"]').first().click();
  const click=key=>page.locator(`[data-wallpaper-action="${key}"]`).first().click();
  const last=()=>page.evaluate(()=>harness.commands.filter(c=>c.scope==="wallpaper").at(-1));
  const strip=page.locator("[data-playlist-strip]");
  assert.equal(await strip.isVisible(),false);
  assert.ok((await page.locator(".playlist-bar").boundingBox()).height<60);
  if(process.argv[3])await page.locator(".playlist-bar").screenshot({path:path.join(process.argv[3],"bar-collapsed.png")});
  const before=await page.locator("[data-playlist-countdown]").innerText();
  await page.waitForFunction(value=>document.querySelector("[data-playlist-countdown]").innerText!==value,before);
  for(const key of ["playlistNext","playlistPrevious","playlistPlay"]){
    await click(key);
    assert.equal((await last()).action,key==="playlistPlay"?"playlistEnabled":key);
  }
  await click("playlistPanel");
  assert.equal(await strip.isVisible(),true);
  await click("playlistDuration");
  await page.locator("#wallpaper-playlist-duration").fill("7");
  await click("playlistDialogConfirm");
  assert.equal((await last()).value,7);
  await click("playlistDuration");
  await click("playlistDurationReset");
  assert.equal((await last()).value,0);
  const field=key=>page.locator("#wallpaper-playlist-"+key);
  await click("playlistConfigToggle");
  const dialog=page.locator(".playlist-config");
  if(process.argv[3])await dialog.screenshot({path:path.join(process.argv[3],"playlist-config.png")});
  const prior=await last();
  await field("minutes").fill("0");
  await click("playlistDialogConfirm");
  assert.equal(await dialog.isVisible(),true);
  await field("hours").fill("24");
  await field("minutes").fill("1");
  await click("playlistDialogConfirm");
  assert.equal(await dialog.isVisible(),true);
  await page.locator('[data-minutes="120"]').click();
  assert.equal(await field("hours").inputValue(),"2");
  await click("playlistDialogCancel");
  assert.deepEqual(await last(),prior);
  await click("playlistConfigToggle");
  assert.equal(await field("minutes").inputValue(),"30");
  const chooser=key=>page.locator("#wallpaper-playlist-"+key+" + [data-settings-choice-trigger]");
  await chooser("mode").click();
  await page.locator('[data-settings-choice-value="daily"]').click();
  await chooser("order").click();
  await page.locator('[data-settings-choice-value="shuffle"]').click();
  assert.equal(await field("minutes").isVisible(),false);
  assert.equal((await chooser("time").boundingBox()).x,(await chooser("mode").boundingBox()).x);
  await chooser("time").click();
  await page.locator('[data-settings-choice-hour="21"]').click();
  await page.locator('[data-settings-choice-minute="35"]').click();
  await page.locator("[data-settings-choice-apply]").click();
  await page.evaluate(()=>harness.publish());
  assert.equal(await field("time").inputValue(),"21:35");
  if(process.argv[3])await dialog.screenshot({path:path.join(process.argv[3],"playlist-daily.png")});
  await click("playlistDialogConfirm");
  assert.deepEqual(await last(),{version:1,scope:"wallpaper",action:"playlistConfig",name:"白天",
    mode:"daily",time:"21:35",delay:30,order:"shuffle",enabled:true});
  await click("playlistConfigToggle");
  await chooser("mode").click();
  await page.locator('[data-settings-choice-value="daily"]').click();
  await click("playlistDefaults");
  assert.equal(await chooser("mode").innerText(),"按时间间隔");
  assert.equal(await field("hours").isVisible(),true);
  assert.equal(await field("enabled").isChecked(),false);
  await field("hours").fill("24");
  await click("playlistDialogConfirm");
  assert.equal((await last()).delay,1440);
  await click("playlistSave");
  assert.equal(await page.locator("#wallpaper-playlist-keys").inputValue(),"Alt+I");
  await click("playlistDialogConfirm");
  assert.equal((await last()).keys,"18,73");
  await click("playlistNew");
  const name=page.locator("#wallpaper-playlist-name");
  await name.fill("白天");
  await click("playlistDialogConfirm");
  assert.equal(await name.isVisible(),true);
  await name.fill("夜间");
  await click("playlistDialogConfirm");
  assert.equal((await last()).name,"夜间");
  await page.evaluate(()=>{Object.assign(harness.playlist,{enabled:false,switchAt:0,remainingMs:93000});harness.publish();});
  assert.equal(await page.locator("[data-playlist-countdown]").innerText(),"01:33");
  await click("playlistPlay");
  assert.equal((await last()).value,true);
  await page.evaluate(()=>{Object.assign(harness.playlist,{enabled:true,switchAt:Date.now()+93000});harness.publish();});
  for(const width of [720,960,1280]){
    await page.setViewportSize({width,height:720});
    await page.waitForTimeout(200);
    const bar=await page.locator(".playlist-bar").boundingBox();
    if(process.argv[3])await page.locator(".playlist-bar").screenshot({path:path.join(process.argv[3],`bar-${width}.png`)});
    assert.ok(bar.x>=0&&bar.x+bar.width<=width+1&&bar.y+bar.height<=721,JSON.stringify(bar));
  }
  const drag=async(source,right)=>{
    const a=await page.locator(source).boundingBox(),b=await page.locator('[data-playlist-item="we-2"]').boundingBox();
    await page.mouse.move(a.x+a.width/2,a.y+a.height/2);
    await page.mouse.down();
    await page.mouse.move(b.x+b.width*(right ? .8 : .2),b.y+b.height/2,{steps:10});
    assert.equal(await page.locator(".playlist-drop-target").count(),1);
    await page.mouse.up();
    assert.equal(await page.locator(".playlist-drag-ghost").count(),0);
    return last();
  };
  const drop=await drag('[data-playlist-item="we-1"]',true);
  assert.equal(drop.action,"playlistMove");assert.equal(drop.index,1);
  await page.locator('[data-playlist-drag="we-10"]').scrollIntoViewIfNeeded();
  const insert=await drag('[data-playlist-drag="we-10"]',false);
  assert.equal(insert.action,"playlistInsert");assert.equal(insert.index,1);
  await page.waitForTimeout(100);
  await click("playlistPanel");
  assert.equal(await strip.isVisible(),false);
  const source=page.locator('[data-playlist-drag="we-1"]');
  await source.scrollIntoViewIfNeeded();
  const box=await source.boundingBox();
  await page.mouse.move(box.x+35,box.y+25);
  await page.mouse.down();
  await page.mouse.move(box.x+50,box.y+40);
  assert.ok(await strip.isVisible(),"dragging from grid temporarily expands the playlist");
  const tile=await page.locator('[data-playlist-item="we-3"]').boundingBox();
  await page.mouse.move(tile.x+80,tile.y+25);
  await page.mouse.up();
  assert.equal((await last()).index,2);
  assert.equal(await strip.isVisible(),false);
  assert.deepEqual(errors,[]);
  console.log("Playlist controls, dialogs, countdown, drag and layout passed");
}finally{
  await browser.close();
  server.close();
}
