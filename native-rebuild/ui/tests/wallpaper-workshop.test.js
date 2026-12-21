import test from "node:test";
import assert from "node:assert/strict";
import {createBridge, validHostMessage, validWallpaperMediaUrl} from "../bridge.js";
import {initialState, reduce} from "../state.js";
import {library, toolbar, wallpaperDetail} from "../pages.js";
import * as model from "../wallpapers.js";
import {setLanguage} from "../localization.js";

const display = {id:"1",name:"主显示器",width:1920,height:1080,primary:true,wallpaperId:"",state:"stopped",
  autoPaused:false,fit:"cover",volume:0,error:""};
const workshopItem = (fields = {}) => ({id:"we-1214148605",title:"Animated Forest Snow",kind:"video",workshop:true,
  workshopType:"video",thumbnail:"",url:"",bytes:1024,official:false,missing:false,...fields});
const localItem = (fields = {}) => ({id:"library-1",title:"My video",kind:"video",thumbnail:"",
  url:"https://lume-wallpaper.local/library-1.mp4",bytes:1024,missing:false,official:false,...fields});
const message = (fields = {}) => ({version:1,type:"wallpaper-state",revision:0,status:"idle",error:"",
  loadStatus:"fresh",playerAvailable:true,catalogStatus:"ready",catalogError:"",catalog:[],library:[],displays:[display],
  download:{id:"",status:"idle",received:0,total:0,error:""},pauseFullscreen:false,...fields});

test("wallpaper bridge accepts workshop state, items and the scan command", () => {
  assert.equal(validHostMessage(message({workshop:{skipped:57,enabled:true},library:[workshopItem()]})),true);
  assert.equal(validHostMessage(message({workshop:{skipped:0,enabled:false}})),true);
  assert.equal(validHostMessage(message({library:[workshopItem({workshopType:"scene",bytes:0,url:""})]})),true);
  assert.equal(validHostMessage(message({library:[workshopItem({workshopType:"web",bytes:0,url:""})]})),true);
  assert.equal(validHostMessage(message({library:[workshopItem({workshopType:"pkg"})]})),false);
  assert.equal(validHostMessage(message({library:[localItem({workshopType:"scene"})]})),false);
  assert.equal(validHostMessage(message({workshop:{skipped:-1,enabled:true}})),false);
  assert.equal(validHostMessage(message({workshop:{skipped:1,enabled:"yes"}})),false);
  assert.equal(validHostMessage(message({workshop:{skipped:1}})),false);
  assert.equal(validHostMessage(message({library:[workshopItem({id:"steam-1"})]})),false);
  assert.equal(validHostMessage(message({library:[workshopItem({official:true})]})),false);
  assert.equal(validHostMessage(message({library:[workshopItem({kind:"image"})]})),false);
  assert.equal(validHostMessage(message({library:[localItem()]})),true);
  const posted=[];
  const bridge=createBridge({postMessage:value=>posted.push(value)});
  assert.equal(bridge.wallpaper("scanWorkshop"),true);
  assert.deepEqual(posted.at(-1),{version:1,scope:"wallpaper",action:"scanWorkshop"});
  assert.equal(bridge.wallpaper("scanWorkshop",{id:"we-1"}),false);
});

test("workshop covers use the same local media lease as other local media", () => {
  const base=`http://127.0.0.1:49152/${"a".repeat(64)}/`;
  assert.equal(validWallpaperMediaUrl(base+"cover.jpg",true),true);
  assert.equal(validWallpaperMediaUrl(base+"media.mp4",true),true);
  assert.equal(validWallpaperMediaUrl(base+"cover.svg",true),false);
  assert.equal(validWallpaperMediaUrl(base+"other.jpg",true),false);
});

test("workshop filter exists only for My wallpapers and narrows the library to workshop videos", () => {
  const localToolbar=toolbar("wallpaperLocal","");
  assert.match(localToolbar,/value="workshop"/);
  assert.match(localToolbar,/创意工坊/);
  assert.doesNotMatch(toolbar("wallpaperOfficial",""),/创意工坊/);
  let state=reduce(initialState(),{type:"host",message:message({
    workshop:{skipped:57,enabled:true},library:[localItem(),workshopItem({id:"we-2",title:"Rain"})]})});
  state=reduce(state,{type:"navigate",view:"wallpaperLocal"});
  state=reduce(state,{type:"wallpaper-filter",kind:"workshop",query:""});
  assert.deepEqual(model.wallpaperCollection(state).items.map(item=>item.id),["we-2"]);
  state=reduce(state,{type:"wallpaper-filter",kind:"video",query:""});
  assert.equal(model.wallpaperCollection(state).items.length,2);
  const official=reduce({...state,view:"wallpaperOfficial"},{type:"wallpaper-filter",kind:"workshop",query:""});
  assert.notEqual(official.wallpaperBrowse.official.kind,"workshop");
});

test("My wallpapers shows the workshop bar, badge and skipped count", () => {
  let state=reduce(initialState(),{type:"host",message:message({
    workshop:{skipped:57,enabled:true},library:[localItem(),workshopItem()]})});
  state=reduce(state,{type:"navigate",view:"wallpaperLocal"});
  let html=library(state);
  assert.match(html,/data-wallpaper-action="workshopFilter"/);
  assert.match(html,/Wallpaper Engine <b>1<\/b>/);
  assert.match(html,/视频直接播放，场景和网页交给 Wallpaper Engine/);
  assert.match(html,/创意工坊/);
  state=reduce(state,{type:"wallpaper-filter",kind:"workshop",query:""});
  html=library(state);
  assert.match(html,/已跳过 57 个无效项目/);
  assert.match(html,/data-wallpaper-action="scanWorkshop"/);
});

test("workshop state is merged into the existing wallpaper snapshot", () => {
  let state=reduce(initialState(),{type:"host",message:message({
    workshop:{skipped:57,enabled:true},library:[workshopItem()]})});
  assert.deepEqual(state.wallpaper.workshop,{skipped:57,enabled:true});
  state=reduce(state,{type:"host",message:message({revision:1,library:[localItem()]})});
  assert.deepEqual(state.wallpaper.workshop,{skipped:57,enabled:true});
  assert.deepEqual(state.wallpaper.library.map(item=>item.id),["library-1"]);
});

test("workshop errors are localized", () => {
  const previous=setLanguage("zh-CN");
  try {
    assert.match(model.wallpaperError("WALLPAPER_DISABLED"),/使用 Lume 的动态壁纸/);
    assert.match(model.wallpaperError("WALLPAPER_WORKSHOP_MISSING"),/创意工坊原文件/);
    assert.match(model.wallpaperError("WALLPAPER_WORKSHOP_PREVIEW"),/暂不支持预览/);
    assert.match(model.wallpaperError("WALLPAPER_ENGINE_MISSING"),/Wallpaper Engine/);
    assert.match(model.wallpaperError("WALLPAPER_ENGINE_UNAVAILABLE"),/无法启动 Wallpaper Engine/);
    setLanguage("en");
    assert.match(model.wallpaperError("WALLPAPER_WORKSHOP_MISSING"),/Workshop file missing/);
  } finally {setLanguage(previous);}
});

test("scene and web workshop items are handed to Wallpaper Engine instead of Lume's player", () => {
  const scene=workshopItem({id:"we-1195626192",title:"Gaze",workshopType:"scene",bytes:0,url:""});
  const web=workshopItem({id:"we-3820189840",title:"Desktop pet",workshopType:"web",bytes:0,url:""});
  let state=reduce(initialState(),{type:"host",message:message({
    workshop:{skipped:3,enabled:false},library:[scene,web]})});
  state=reduce(state,{type:"navigate",view:"wallpaperLocal"});
  const html=library(state);
  assert.match(html,/场景壁纸/);
  assert.match(html,/网页壁纸/);
  assert.match(html,/Wallpaper Engine/);
  assert.equal((html.match(/data-wallpaper-id="we-/g)||[]).length,2);
  state=reduce(state,{type:"wallpaper-select",source:"local",id:scene.id});
  state={...state,view:"wallpaperDetail"};
  const detail=wallpaperDetail(state);
  assert.match(detail,/<span>应用<\/span>/);
  assert.match(detail,/将交给 Wallpaper Engine 播放/);
  assert.doesNotMatch(detail,/class="wallpaper-preview-button"/);
  assert.doesNotMatch(detail,/class="wallpaper-apply"[^>]*disabled/);
});
