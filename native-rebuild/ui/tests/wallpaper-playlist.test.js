import test from "node:test";
import assert from "node:assert/strict";
import {createBridge, validHostMessage} from "../bridge.js";
import {initialState, reduce} from "../state.js";
import {library} from "../pages.js";
import * as model from "../wallpapers.js";
import {setLanguage} from "../localization.js";

const display = {id:"1",name:"主显示器",width:1920,height:1080,primary:true,wallpaperId:"",state:"stopped",
  autoPaused:false,fit:"cover",volume:0,error:""};
const workshopItem = (fields = {}) => ({id:"we-1214148605",title:"Animated Forest Snow",kind:"video",workshop:true,
  workshopType:"video",thumbnail:"",url:"",bytes:1024,official:false,missing:false,...fields});
const message = (fields = {}) => ({version:1,type:"wallpaper-state",revision:0,status:"idle",error:"",
  loadStatus:"fresh",playerAvailable:true,catalogStatus:"ready",catalogError:"",catalog:[],library:[],displays:[display],
  download:{id:"",status:"idle",received:0,total:0,error:""},pauseFullscreen:false,...fields});
const playlist = (fields = {}) => ({enabled:false,delay:60,order:"sorted",name:"Lume",items:[],index:-1,...fields});
const saved = (fields = {}) => ({name:"1",count:2,delay:30,order:"random",keys:[18,79],...fields});

test("playlist bridge state and commands are strictly validated", () => {
  assert.equal(validHostMessage(message({playlist:playlist({enabled:true,items:["we-1214148605"],index:0})})),true);
  assert.equal(validHostMessage(message({playlist:playlist({enabled:true,items:["library-1"],index:0})})),true);
  assert.equal(validHostMessage(message({playlistSaved:[saved(),saved({name:"2",keys:[]})]})),true);
  for (const value of [
    playlist({delay:0}),playlist({delay:1441}),playlist({delay:1.5}),playlist({order:"invalid"}),
    playlist({items:["../x"]}),playlist({items:["we-1","we-1"]}),playlist({items:Array.from({length:65},(_,i)=>`we-${i+1}`)}),
    playlist({index:-2}),playlist({index:1,items:["we-1"]}),playlist({name:1}),playlist({enabled:"yes"}),
  ]) assert.equal(validHostMessage(message({playlist:value})),false,JSON.stringify(value));
  for (const value of [
    [saved({name:""})],[saved({count:-1})],[saved({delay:0})],[saved({order:"invalid"})],
    [saved({keys:[0]})],[saved({keys:[256]})],[saved({keys:[1,2,3,4,5]})],[saved({extra:1})],
    Array.from({length:129},(_,i)=>saved({name:`p${i}`})),
  ]) assert.equal(validHostMessage(message({playlistSaved:value})),false,JSON.stringify(value));
  const posted=[];
  const bridge=createBridge({postMessage:value=>posted.push(value)});
  assert.equal(bridge.wallpaper("playlistAdd",{id:"we-1214148605"}),true);
  assert.equal(bridge.wallpaper("playlistRemove",{id:"we-1214148605"}),true);
  assert.equal(bridge.wallpaper("playlistMove",{id:"we-1214148605",index:3}),true);
  assert.equal(bridge.wallpaper("playlistClear"),true);
  assert.equal(bridge.wallpaper("playlistDelay",{value:1}),true);
  assert.equal(bridge.wallpaper("playlistOrder",{value:"random"}),true);
  assert.equal(bridge.wallpaper("playlistEnabled",{value:true}),true);
  assert.equal(bridge.wallpaper("playlistSaved"),true);
  assert.equal(bridge.wallpaper("playlistLoad",{name:"1"}),true);
  assert.equal(bridge.wallpaper("playlistSave",{name:"1",keys:"18,79"}),true);
  assert.equal(bridge.wallpaper("playlistDelete",{name:"1"}),true);
  assert.deepEqual(posted.map(value=>value.action),["playlistAdd","playlistRemove","playlistMove","playlistClear",
    "playlistDelay","playlistOrder","playlistEnabled","playlistSaved","playlistLoad","playlistSave","playlistDelete"]);
  assert.equal(bridge.wallpaper("playlistAdd",{id:"library-1"}),true);
  assert.equal(bridge.wallpaper("playlistAdd",{id:"bad id"}),false);
  assert.equal(bridge.wallpaper("playlistMove",{id:"we-1",index:64}),false);
  assert.equal(bridge.wallpaper("playlistDelay",{value:0}),false);
  assert.equal(bridge.wallpaper("playlistOrder",{value:"shuffle"}),false);
  assert.equal(bridge.wallpaper("playlistEnabled",{value:"true"}),false);
  assert.equal(bridge.wallpaper("playlistLoad"),false);
  assert.equal(bridge.wallpaper("playlistSave",{name:"1"}),false);
  assert.equal(bridge.wallpaper("playlistDelete",{name:""}),false);
  assert.equal(bridge.wallpaper("playlistClear",{id:"we-1"}),false);
});

test("playlist state, selection and dialogs reduce locally", () => {
  let state=reduce(initialState(),{type:"host",message:message({
    playlist:playlist({enabled:true,items:["we-1214148605"],index:0}),
    playlistSaved:[saved()]})});
  assert.deepEqual(state.wallpaper.playlist.items,["we-1214148605"]);
  assert.deepEqual(state.wallpaper.playlistSaved,[saved()]);
  state=reduce(state,{type:"host",message:message({revision:1})});
  assert.deepEqual(state.wallpaper.playlist.items,["we-1214148605"]);
  state=reduce(state,{type:"wallpaper-playlist-select",id:"we-1214148605"});
  assert.equal(state.wallpaperPlaylistSelected,"we-1214148605");
  state=reduce(state,{type:"wallpaper-playlist-dialog",dialog:{mode:"config",selected:"",name:"",keys:""}});
  assert.equal(state.wallpaperPlaylistDialog.mode,"config");
  state=reduce(state,{type:"wallpaper-playlist-dialog-update",fields:{selected:"1",name:"1",keys:"Ctrl+O"}});
  assert.equal(state.wallpaperPlaylistDialog.name,"1");
  assert.equal(state.wallpaperPlaylistDialog.keys,"Ctrl+O");
  state=reduce(state,{type:"wallpaper-playlist-dialog",dialog:null});
  assert.equal(state.wallpaperPlaylistDialog,null);
  state=reduce(state,{type:"host",message:message({revision:2,playlist:playlist({items:[]})})});
  assert.equal(state.wallpaperPlaylistSelected,"");
});

test("playlist bar shows ordered thumbnails, selection and remove button", () => {
  let state=reduce(initialState(),{type:"host",message:message({
    workshop:{skipped:3,enabled:true},
    playlist:playlist({enabled:true,delay:5,order:"sorted",items:["we-2","we-1214148605"],index:1}),
    library:[workshopItem(),workshopItem({id:"we-2",title:"Gaze",workshopType:"scene",bytes:0,url:""})]})});
  state=reduce(state,{type:"navigate",view:"wallpaperLocal"});
  state=reduce(state,{type:"wallpaper-playlist-select",id:"we-2"});
  let html=library(state);
  assert.match(html,/data-playlist-strip/);
  assert.match(html,/播放列表 \(2\)<\/span>/);
  const order=[...html.matchAll(/data-playlist-item="([^"]+)"/g)].map(match=>match[1]);
  assert.deepEqual(order,["we-2","we-1214148605"]);
  assert.match(html,/data-wallpaper-action="playlistToggle" data-id="we-2" aria-pressed="true"/);
  assert.match(html,/class="playlist-thumb-wrap selected" data-playlist-item="we-2"/);
  assert.match(html,/class="playlist-thumb-wrap current" data-playlist-item="we-1214148605"/);
  assert.match(html,/data-wallpaper-action="playlistSelect" data-id="we-2" aria-pressed="true"/);
  assert.match(html,/data-wallpaper-action="playlistRemoveSelected" class="playlist-remove-selected" title="[^"]*"/);
  assert.doesNotMatch(html,/playlistRemoveSelected[^>]* disabled/);
  assert.doesNotMatch(html,/data-wallpaper-action="playlistAddVisible"/);
  assert.match(html,/轮播中 · 每 5 分钟/);
  state=reduce(state,{type:"wallpaper-playlist-select",id:""});
  html=library(state);
  assert.match(html,/data-wallpaper-action="playlistRemoveSelected"[^>]*disabled/);
});

test("load, save and config dialogs render in the library", () => {
  let state=reduce(initialState(),{type:"host",message:message({
    workshop:{skipped:3,enabled:true},
    playlist:playlist({enabled:true,delay:65,order:"random",name:"1",items:["we-1214148605"],index:0}),
    playlistSaved:[saved({name:"1",count:21,delay:60,order:"random",keys:[18,79]}),saved({name:"2",count:7,keys:[]})],
    library:[workshopItem()]})});
  state=reduce(state,{type:"navigate",view:"wallpaperLocal"});
  state=reduce(state,{type:"wallpaper-playlist-dialog",dialog:{mode:"load",selected:"1",name:"",keys:""}});
  let html=library(state);
  assert.match(html,/data-wallpaper-playlist-dialog/);
  assert.match(html,/打开播放列表/);
  assert.match(html,/data-wallpaper-action="playlistDialogSelect" data-name="1"/);
  assert.match(html,/Alt\+O/);
  assert.match(html,/data-wallpaper-action="playlistDialogDelete"/);
  assert.match(html,/data-wallpaper-action="playlistDialogConfirm"/);
  assert.match(html,/data-wallpaper-action="playlistDialogCancel"/);
  state=reduce(state,{type:"wallpaper-playlist-dialog",dialog:{mode:"save",selected:"",name:"3",keys:"Alt+P"}});
  html=library(state);
  assert.match(html,/保存播放列表/);
  assert.match(html,/id="wallpaper-playlist-name" value="3"/);
  assert.match(html,/id="wallpaper-playlist-keys" value="Alt\+P"/);
  assert.doesNotMatch(html,/data-wallpaper-action="playlistDialogDelete"/);
  state=reduce(state,{type:"wallpaper-playlist-dialog",dialog:{mode:"config",selected:"",name:"",keys:""}});
  html=library(state);
  assert.match(html,/播放列表设置/);
  assert.match(html,/id="wallpaper-playlist-enabled" checked/);
  assert.match(html,/id="wallpaper-playlist-hours" min="0" max="24" step="1" value="1"/);
  assert.match(html,/id="wallpaper-playlist-minutes" min="0" max="59" step="1" value="5"/);
  assert.match(html,/value="random" selected/);
});

test("playlist errors are localized", () => {
  const previous=setLanguage("zh-CN");
  try {
    assert.match(model.wallpaperError("WALLPAPER_PLAYLIST_LIMIT"),/最多 64 张/);
    assert.match(model.wallpaperError("WALLPAPER_SAVED_PLAYLIST_MISSING"),/Lume 中找不到这个播放列表/);
    setLanguage("en");
    assert.match(model.wallpaperError("WALLPAPER_PLAYLIST_LIMIT"),/Up to 64/);
  } finally {setLanguage(previous);}
});

test("清理 only removes missing or invalid playlist entries", () => {
  const library=[
    workshopItem({id:"we-1"}),
    workshopItem({id:"we-2",missing:true}),
    {id:"library-1",title:"My video",kind:"video",thumbnail:"",url:"https://lume-wallpaper.local/library-1.mp4",
      bytes:1024,missing:false,official:false},
  ];
  assert.deepEqual(model.playlistInvalidIds(["we-1","we-2","we-3"], library),["we-2","we-3"]);
  assert.deepEqual(model.playlistInvalidIds(["we-1","library-1"], library),[]);
  assert.deepEqual(model.playlistInvalidIds(["we-1"], library),[]);
  assert.deepEqual(model.playlistInvalidIds(["we-1"], []),[]);
  assert.deepEqual(model.playlistInvalidIds([], library),[]);
});

test("downloaded local wallpapers can be added to the playlist", () => {
  let state=reduce(initialState(),{type:"host",message:message({
    workshop:{skipped:0,enabled:true},
    library:[{id:"library-1",title:"My video",kind:"video",thumbnail:"",url:"https://lume-wallpaper.local/library-1.mp4",
      bytes:1024,missing:false,official:true}],
    catalog:[{id:"official-1",title:"Official video",kind:"video",thumbnail:"",url:"https://lume-wallpaper.local/official-1.mp4",
      width:1920,height:1080,bytes:2048,libraryId:""}]})});
  state=reduce(state,{type:"navigate",view:"wallpaperLocal"});
  let html=library(state);
  assert.match(html,/data-wallpaper-action="playlistToggle" data-id="library-1"/);
  state=reduce(state,{type:"navigate",view:"wallpaperOfficial"});
  html=library(state);
  assert.doesNotMatch(html,/data-wallpaper-action="playlistToggle" data-id="official-1"/);
  state=reduce(state,{type:"host",message:message({revision:1,
    catalog:[{id:"official-1",title:"Official video",kind:"video",thumbnail:"",url:"https://lume-wallpaper.local/official-1.mp4",
      width:1920,height:1080,bytes:2048,libraryId:"official-1"}]})});
  html=library(state);
  assert.match(html,/data-wallpaper-action="playlistToggle" data-id="official-1"/);
});

test("playlist controls, duration validation and countdown use the native deadline", () => {
  const p=playlist({enabled:true,index:0,items:["we-1","we-2"],durations:{"we-1":5},switchAt:306000,remainingMs:300000});
  assert.equal(validHostMessage(message({playlist:p})),true);
  for(const fields of [{durations:{"we-1":0}},{durations:{"we-3":5}},{remainingMs:-1},{switchAt:1.5}])
    assert.equal(validHostMessage(message({playlist:{...p,...fields}})),false);
  const bridge=createBridge({postMessage(){}});
  for(const action of ["playlistNext","playlistPrevious"])assert.equal(bridge.wallpaper(action),true);
  assert.equal(bridge.wallpaper("playlistNew",{name:"新列表"}),true);
  assert.equal(bridge.wallpaper("playlistNew",{name:""}),false);
  assert.equal(bridge.wallpaper("playlistInsert",{id:"we-1",index:0}),true);
  for(const value of [0,1,1440,-1,1.5,1441])
    assert.equal(bridge.wallpaper("playlistDuration",{id:"we-1",value}),[0,1,1440].includes(value));
  assert.equal(model.playlistCountdown(p,6000),"05:00");
  assert.equal(model.playlistCountdown(p,305999),"00:01");
  assert.equal(model.playlistCountdown(p,306050),"00:00");
  assert.equal(model.playlistCountdown({...p,enabled:false},304000),"05:00");
  assert.equal(model.playlistCountdown({...p,switchAt:3601000},0),"01:00:01");
  assert.equal(model.playlistCountdown({...p,items:["we-1"]}),"");
  let state=reduce(initialState(),{type:"host",message:message({playlist:p})});
  state=reduce(state,{type:"navigate",view:"wallpaperLocal"});
  for(const action of ["playlistNew","playlistPrevious","playlistPlay","playlistNext","playlistDuration"])
    assert.ok(library(state).includes(`data-wallpaper-action="${action}"`));
  const dialog=mode=>library(reduce(state,{type:"wallpaper-playlist-dialog",dialog:{mode,id:"we-1"}}));
  assert.match(dialog("duration"),/wallpaper-playlist-duration[^>]+value="5"/);
  assert.match(dialog("new"),/新建播放列表/);
});
test("the indicated gap is the final drop location in either direction",()=>{
  const items=["a","b","c"];
  assert.deepEqual([0,1,2,3].map(g=>model.playlistDropIndex(items,"a",g)),[0,0,1,2]);
  assert.deepEqual([0,1,2,3].map(g=>model.playlistDropIndex(items,"c",g)),[0,1,2,2]);
  assert.equal(model.playlistDropIndex(items,"new",1),1);
});

test("playlist configuration validates mode, order, daily time and duration together",()=>{
  const config={name:"day",enabled:true,mode:"daily",time:"23:59",delay:1440,order:"shuffle"};
  const bridge=createBridge({postMessage(){}});
  assert.ok(bridge.wallpaper("playlistConfig",config));
  assert.ok(validHostMessage(message({playlist:playlist(config),playlistSaved:[saved({order:"shuffle"})]})));
  for(const field of [{enabled:1},{mode:"other"},{time:"24:00"},{time:"1:00"},{delay:0},{delay:1441},{order:"bad"}]){
    assert.equal(bridge.wallpaper("playlistConfig",{...config,...field}),false);
    assert.equal(validHostMessage(message({playlist:playlist({...config,...field})})),false);
  }
  const p=playlist({...config,items:["we-1","we-2"],index:0,enabled:false});
  const state=reduce(initialState(),{type:"host",message:message({playlist:p})});
  const html=library(reduce(state,{type:"navigate",view:"wallpaperLocal"}));
  assert.doesNotMatch(html,/data-playlist-countdown/);
  assert.match(html,/playlist-duration" hidden/);
});
