import { createBridge } from "./bridge.js";
import { prepareInitialView } from "./startup.js";
import {mountSettingsSelect} from './settings-frame.js';
import {mountSettingsChoice} from './settings-choice.js';
import {mountSettingsRanges} from './settings-range.js';
import {mountInteractionMotion} from './interaction-motion.js';
import {
  initialState,
  reduce,
  createVisibilityTimer,
  createClockPreviewTimer,
  createVisibilityCleanup,
} from "./state.js";
import { mountTitlebar } from "./titlebar.js";
import {
  home,
  catalog,
  syncMusicDesktopControls,
  library,
  search,
  wallpaperDetail,
  updateWallpaperDetailLayout,
  unavailablePage,
  updateHomeCarousel,
  rememberedHomeSlide,
} from "./pages.js";
import {updateClockPreview} from './clock.js';
import {mountRadialShortcut} from './radial.js';
import {islandStatus,syncIslandControls,validIslandHoverDelay,previewIslandHoverDelay} from './dynamic-island.js';
import {createComponentSettingsController} from './component-settings.js';
import {createComponentSettingsCommands} from './component-settings-commands.js';
import {islandStyleWidgets} from './island-styles.js';
import {mountExpandedWidgetPicker} from './expanded-widgets.js';
import {mountTodoBoards} from './todo-board.js';
import {mountIslandNotifications,syncIslandNotifications} from './island-notifications.js';
import { wallpaperHomeItems, wallpaperHeroImageUrl } from "./wallpapers.js";
import { modules, widgets, localizedItem } from "./catalog.js";
import { isWindowDragTarget } from "./window-interaction.js";
import { mountMusicDrop } from "./music-drop.js";
import { mountApplicationSettings } from "./application-settings.js";
import { createNoticeController } from "./notice.js";
import { createLumeModalController } from "./lume-modal.js";
import { setLanguage, t } from "./localization.js";
import { initialMusicState, normalizeMusicState, applyMusicLyrics, applyMusicScore } from "./music-runtime-state.js";
import { createAppDiagnostics } from "./app-diagnostics.js";
import { createAppWallpaper } from "./app-wallpaper.js";
const bridge = createBridge();
// Diagnostics domain (ui/app-diagnostics.js): records bridge messages and
// de-duplicates fault notices without consuming the message. showNotice is a
// hoisted function declaration and notices is created just below, both before
// the first message can arrive — eager creation is safe.
const appDiagnostics = createAppDiagnostics({ showNotice });
const diagnostics = appDiagnostics.diagnostics;
let state = initialState(),
  musicState = initialMusicState(),
  musicLyricsRequestKey = "",
  musicNativeVisible = null,
  musicViewState = null,
  musicDesktopState = {enabled:false,pending:false},
  musicDesktopPromise = null,
  musicDesktopController = null,
  musicRuntime = null,
  musicRuntimePromise = null,
  musicOpenGeneration = 0,
  unavailableTitle = "",
  tab = "settings",
  activeDropZone = "",
  applicationSettingsSection = "general",
  initialized = false;
const content = document.querySelector("#content"),
  app = document.querySelector("#app"),
  notice = document.querySelector("#notice");
const interactionMotion=mountInteractionMotion(app);
const notices = createNoticeController(notice);
function exitMusicFullscreen() {
  if(!state.fullscreen)return false;
  bridge.send('window','maximize');
  return true;
}
const unmountMusicDrop=mountMusicDrop(document,{
  isEnabled:()=>state.view==="music",
  onError:text=>showNotice(text==="一次最多导入 32 个音乐文件"
    ? t("一次最多导入 32 个音乐文件","You can import up to 32 music files at a time.") : text),
  onFiles:files=>{
    if (bridge.musicDropFiles(files)) notices.dismiss();
    else showNotice(t("无法接收拖入的音乐文件，请使用导入本地音乐或更新 WebView2 Runtime","Could not receive music files. Use Import local music or update WebView2 Runtime."));
  },
});
// Wallpaper domain (ui/app-wallpaper.js) is created below, after `modal`
// exists: the factory eagerly needs both notices and modal references.
const componentCommands=createComponentSettingsCommands({getState:()=>state,request,
  send:(...command)=>bridge.send(...command),showNotice});
const unmountSelect=mountSettingsSelect(content,(id,value)=>componentCommands.select(id,value));
const unmountChoice=mountSettingsChoice(content);
const radialShortcut=mountRadialShortcut(content,{
  getState:()=>state,onShortcut:code=>request('radial','shortcut',code),
  onCaptureChange:active=>bridge.send('radial','capture',active),
});
const componentSettings=createComponentSettingsController({
  root:content,showNotice,
  afterSync:(scope,nextState)=>{
    if(scope==='radial'||scope==='all')radialShortcut.sync();
    if(scope==='all')wallpaper.syncControls(nextState);
    unmountChoice.refresh();
  },
});
// A per-style key such as "pulse.barWidth" becomes v1|spectrum|pulse|barWidth|N.
const unmountRanges=mountSettingsRanges(content,(scope,key,value)=>request(scope,...key.split('.'),value));
const todoBoards=mountTodoBoards(content,{bridge});
let islandNotificationTimeout=null;
function sendIslandNotificationCommand(command){
  const {action,...fields}=command;
  delete fields.version;delete fields.scope;
  if(action!=='snapshot'&&['loading','saving','unavailable'].includes(state.islandNotificationsStatus))return false;
  if(action==='snapshot'&&state.islandNotificationsStatus==='saving')return false;
  clearTimeout(islandNotificationTimeout);
  dispatch({type:'request',scope:'island-notifications',key:action});
  const sent=bridge.islandNotifications(action,fields);
  if(!sent){dispatch({type:'unavailable',scope:'island-notifications'});return false;}
  if(['loading','saving'].includes(state.islandNotificationsStatus))islandNotificationTimeout=setTimeout(()=>{
    islandNotificationTimeout=null;dispatch({type:'unavailable',scope:'island-notifications'});
  },5000);
  return true;
}
const unmountIslandNotifications=mountIslandNotifications(content,{getState:()=>state,send:sendIslandNotificationCommand});
const unmountExpandedWidgets=mountExpandedWidgetPicker(content,{
  getState:()=>state,
  onChange:code=>request('dynamicIsland','expandedLayout',code),
});
function notify(title) {
  showNotice(t(`${title}暂未接入`,`${title} is not yet available`));
}
function showNotice(text, options) {
  notices.show(text, options);
}
const titlebar = mountTitlebar(
  document.querySelector("#titlebar"),
  bridge,
  notify,
  { onSettings: showApplicationSettings, onMusic: () => {
    if(state.view!=="music"&&musicViewState?.screen==="desktop")musicViewState={...musicViewState,screen:"home"};
    dispatch(state.view==="music"?{type:"music-leave"}:{type:"navigate",view:"music"});
  }, onLogout: () => applicationSettings.logout() },
);
const modal = createLumeModalController(document, {
  onLogin: () => showApplicationSettings("user"),
  onUpdateDownload: () => {
    const accepted = applicationSettings.downloadUpdate();
    if (!accepted)
      showNotice(t("暂时无法开始更新，请稍后重试","Could not start the update. Please try again."));
    return accepted;
  },
  onUpdateInstall: () => {
    const accepted = applicationSettings.installUpdate();
    if (!accepted)
      showNotice(t("暂时无法安装更新，请稍后重试","Could not install the update. Please try again."));
    return accepted;
  },
});
// Wallpaper domain (ui/app-wallpaper.js): preview lease, drop import, scroll
// memory and wallpaper actions. dispatch/render/updateVisibility are hoisted
// function declarations in app.js, so passing them here only captures the
// binding — every call still resolves to the shared functions below.
// apply(event) = setState(reduce(getState(), event)): the domain's direct
// state write, without dispatchPrelude (see app-wallpaper.js).
const wallpaper=createAppWallpaper({
  bridge,content,doc:document,
  getState:()=>state,
  apply:event=>{state=reduce(state,event);},
  showNotice,dispatch,modal,notices,
  render,updateVisibility,
});
// Wallpaper-owned document/content listeners (select menus, panel dismiss,
// preview video errors). Unmounted during beforeunload alongside the domain.
const unmountWallpaperListeners=wallpaper.mountListeners();
const visibilityCleanup=createVisibilityCleanup(
  wallpaper.releaseHiddenPageResources,
  generation=>bridge.lifecycle("cleanup",generation),
);
const applicationSettings = mountApplicationSettings(content, {
  bridge,
  diagnostics,
  getDiagnosticsContext: () => ({
    language: document.documentElement.lang || "zh-CN",
    view: state.view,
  }),
  // Availability prompts use the native daily/version ledger; snapshots drive progress.
  onUpdateChange: (update, busy) => {
    modal.syncUpdate(update, busy, false);
  },
  onAccountBusyChange: (busy) => titlebar.setAccountBusy(busy),
  onBack: () => dispatch({ type: "back" }),
  onLanguage: (language) => {
    setLanguage(language);
    document.documentElement.lang = language;
    titlebar.setLanguage(language);
    modal.setLanguage(language);
    if (initialized && state.view !== "applicationSettings") render();
  },
});
function showApplicationSettings(section = "general") {
  applicationSettingsSection = ["general", "user", "autostart", "diagnostics", "support", "about"].includes(section) ? section : "general";
  if (state.view === "applicationSettings") applicationSettings.show(applicationSettingsSection);
  else dispatch({ type: "navigate", view: "applicationSettings" });
}
function syncMusicDesktopState(value) {
  musicDesktopState = {...value,pending:false};
  syncMusicDesktopControls(content,musicDesktopState);
}
function ensureMusicDesktopController() {
  if (musicDesktopController) return Promise.resolve(musicDesktopController);
  if (!musicDesktopPromise) {
    musicDesktopPromise = import('./music-desktop.js').then(({createMusicDesktop}) => {
      const controller=createMusicDesktop({
        send:(action,fields)=>bridge.musicDesktop(action,fields),
        onChange:value=>syncMusicDesktopState(value),
        onError:error=>showNotice(error==='smtc'
          ? '系统媒体控制暂不可用，应用内播放不受影响' : '桌面音乐组件操作失败，请重试'),
      });
      if (musicDesktopState.type === 'music-desktop-state') controller.receive(musicDesktopState);
      musicDesktopController=controller;
      return controller;
    });
  }
  return musicDesktopPromise;
}
// Music immersive mode tucks the window bar away like fullscreen does, only on the music page.
let musicImmersive=false;
function syncTitlebarImmersive() {titlebar.setImmersive(state.view==="music"&&musicImmersive);}
function loadMusicRuntime() {
  if (musicRuntime) return Promise.resolve(musicRuntime);
  if (!musicRuntimePromise) {
    musicRuntimePromise = import('./music-entry.js').then(({createMusicRuntime}) => {
      const runtime=createMusicRuntime({
        bridge,content,showNotice,translate:t,
        syncDesktopControls:syncMusicDesktopState,onExitFullscreen:exitMusicFullscreen,
        onImmersiveChange:value=>{musicImmersive=value;syncTitlebarImmersive();},
        initialDesktopState:musicDesktopState,initialViewState:musicViewState,
      });
      runtime.setCloseAndNavigate(()=>dispatch({type:'music-leave'}));
      return runtime;
    });
  }
  return musicRuntimePromise;
}
function openMusicDesktopSettings() {
  musicViewState={...musicViewState,screen:'desktop'};
  musicRuntime?.setViewState(musicViewState);
  dispatch({type:'navigate',view:'music'});
}
function openMusicPage() {
  if (musicRuntime) {
    musicRuntime.render(musicState);
    updateVisibility();
    return Promise.resolve(true);
  }
  const generation=++musicOpenGeneration;
  return loadMusicRuntime().then(runtime=>{
    if(generation!==musicOpenGeneration || state.view!=='music') {
      runtime.dispose();
      return false;
    }
    musicRuntime=runtime;
    runtime.render(musicState);
    updateVisibility();
    return true;
  }).catch(error=>{
    if(generation===musicOpenGeneration) showNotice(t('音乐模块加载失败，请重试','Could not load the music module. Please try again.'));
    return false;
  });
}
function closeMusicPage() {
  ++musicOpenGeneration;
  if (musicRuntime) {
    musicViewState=musicRuntime.close(musicState) || musicViewState;
    musicRuntime.dispose();
    musicRuntime=null;
  }
  musicRuntimePromise=null;
  musicState = {...musicState,lyrics:[]};
  musicLyricsRequestKey = "";
  musicNativeVisible = null;
}
function requestMusicLyrics() {
  const track=musicState.current;
  if(!musicRuntime || state.view!=="music" || !musicState.pageVisible || !state.visible || document.hidden || !track) return;
  const key=`${musicState.session}:${track.id}:${track.source}`;
  if(key===musicLyricsRequestKey) return;
  if(bridge.music("loadLyrics",{session:musicState.session,id:track.id})) musicLyricsRequestKey=key;
}
function dispatch(event) {
  wallpaper.dispatchPrelude(event);
  const previousState=state;
  const previousWallpaper=state.wallpaper;
  state = reduce(state, event);
  if((event.type==='host'&&event.message.type==='island-notifications-state')||
     (['request','unavailable'].includes(event.type)&&event.scope==='island-notifications')){
    if(event.type==='host'&&state.islandNotificationsStatus!=='saving'){clearTimeout(islandNotificationTimeout);islandNotificationTimeout=null;}
    syncIslandNotifications(content,state);unmountChoice.refresh();return;
  }
  // The first catalog snapshot restores the remembered home hero slide.
  if(event.type==='host'&&event.message.type==='wallpaper-state'&&!previousWallpaper.catalog.length&&state.wallpaper.catalog.length)
    state={...state,slide:rememberedHomeSlide(state)};
  if((event.type==='host'&&event.message.type==='dynamicIsland-state') ||
     (['request','unavailable'].includes(event.type)&&event.scope==='dynamicIsland')) {
    syncIslandControls(content,state);
    if(['error','unavailable','recovered'].includes(state.dynamicIslandStatus) &&
      !content.querySelector('[data-settings-scope="dynamicIsland"]'))showNotice(islandStatus(state));
    return;
  }
  if (wallpaper.handleEngagementEvent(event)) return;
  if(event.type==='host' && event.message.type==='music-desktop-state') {
    musicDesktopState=event.message;
    musicDesktopController?.receive(event.message);
    syncMusicDesktopControls(content,musicDesktopState);
    musicRuntime?.receive(event.message);
    return;
  }
  if(event.type==='host' && musicRuntime?.receive(event.message)) return;
  if (event.type === "host" && event.message.type === "music-state") {
    const previousKey=musicState.current ? `${musicState.session}:${musicState.current.id}:${musicState.current.source}` : "";
    musicState = normalizeMusicState(event.message, musicState);
    musicRuntime?.updateMusicState(musicState);
    if(previousKey!==`${musicState.session}:${musicState.current?.id || ""}:${musicState.current?.source || ""}`) musicLyricsRequestKey="";
    requestMusicLyrics();
    return;
  }
  if (event.type === "host" && event.message.type === "resource-snapshot") {
    return;
  }
  if (event.type === "host" && event.message.type === "music-score") {
    if(musicRuntime) {
      musicState=applyMusicScore(musicState,event.message);
      musicRuntime.updateMusicState(musicState);
    }
    return;
  }
  if (event.type === "host" && event.message.type === "music-lyrics") {
    if(musicRuntime) {
      musicState=applyMusicLyrics(musicState,event.message);
      musicRuntime.updateMusicState(musicState);
    }
    return;
  }
  if (wallpaper.handleEvent(event,previousWallpaper)) return;
  if (event.type === "carousel" && state.view === "home") {
    updateHomeCarousel(content, state);
    carouselTimer.dispose();
    updateVisibility();
  } else if (componentSettings.receive(event,previousState,state)) {
    return;
  } else if (event.type === "host" && event.message.type === "window") {
    app.classList.toggle("fullscreen", state.fullscreen);
    titlebar.update(state.fullscreen);
  } else render();
}
function syncNotesControls() {
  syncMusicDesktopControls(content, state.notes, "notes-toggle");
}
// The notes window is native; the card shows whether it or the desktop note is open.
function receiveNotes(message) {
  state = {...state, notes:{enabled:message.enabled || message.windowOpen, pending:false}};
  syncNotesControls();
}
function render() {
  interactionMotion.capture();
  radialShortcut.cancel();
  wallpaper.renderPrelude();
  if (state.view !== "music") closeMusicPage();
  if (state.view !== "applicationSettings") applicationSettings.hide();
  app.classList.toggle("fullscreen", state.fullscreen);
  titlebar.update(state.fullscreen);
  wallpaper.captureHomeView();
  switch (state.view) {
    case "applicationSettings":
      applicationSettings.show(applicationSettingsSection);
      break;
    case "home":
      {
        const key=JSON.stringify([t('首页','Home'),state.wallpaper.catalogStatus,
          wallpaperHomeItems(state).map(item=>[item.id,item.title,item.width,item.height,item.kind,wallpaperHeroImageUrl(item)])]);
        if(wallpaper.rememberedHome()?.key===key){
          if(!content.contains(wallpaper.rememberedHome().root))content.replaceChildren(wallpaper.rememberedHome().root);
          updateHomeCarousel(content,state);
        }else{
          const template=document.createElement('template');template.innerHTML=home(state);
          const oldImage=wallpaper.rememberedHome()?.root.querySelector('.preview.current img');
          const nextImage=template.content.querySelector('.preview.current img');
          if(oldImage&&nextImage&&oldImage.getAttribute('src')===nextImage.getAttribute('src'))nextImage.replaceWith(oldImage);
          content.replaceChildren(template.content);
          const root=content.querySelector('.HomeRoot');root.dataset.homeKey=key;
          wallpaper.setRememberedHome({root,key});
        }
      }
      break;
    case "desktopBeauty":
      content.innerHTML = catalog(state, false);
      break;
    case "widgets":
      content.innerHTML = catalog({...state,musicDesktop:musicDesktopState}, true);
      break;
    case "dynamicIsland":
      content.innerHTML = componentSettings.render(state.view,state,tab);
      break;
    case "music":
      openMusicPage();
      break;
    case "wallpaperLocal":
    case "wallpaperOfficial":
      content.innerHTML = library(state);
      break;
    case "search":
      content.innerHTML = search({...state,musicDesktop:musicDesktopState});
      break;
    case "wallpaperDetail":
      content.innerHTML = wallpaperDetail(state);
      updateWallpaperDetailLayout(content);
      break;
    default: {
      const page=componentSettings.render(state.view,state,tab);
      if(page!==undefined){content.innerHTML=page;break;}
      const item = [...modules, ...widgets].find(item => item.title === unavailableTitle);
      content.innerHTML = unavailablePage(item ? localizedItem(item).title
        : unavailableTitle === "此功能" ? t("此功能","This feature") : unavailableTitle);
    }
  }
  wallpaper.restoreScroll();
  componentSettings.syncScopes(['radial','dock','dynamicIsland'],state);
  unmountChoice.refresh();
  titlebar.setSurface(state.view==="music"?"music":"panel");
  syncTitlebarImmersive();
  syncDropZone();
  updateVisibility();
  wallpaper.ensureWallpaperCatalog();
}
function syncDropZone() {
  const next=state.view==="wallpaperLocal"?"local":state.view==="music"?"music":"none";
  if (next === activeDropZone) return;
  const action=next==="local"?"dropzone-local":next==="music"?"dropzone-music":"dropzone-none";
  if (bridge.send("window",action)) activeDropZone=next;
}
function updateClock() {
  updateClockPreview(
    content.querySelector(".clock-preview"),
    state.clock.style,
    new Date(),
    state.clock,
  );
}
// Timers exist only while their surface is visible; no polling while minimized.
const clockTimer = createClockPreviewTimer(updateClock);
const carouselTimer = createVisibilityTimer(
  () => dispatch({ type: "carousel", delta: 1, count: wallpaperHomeItems(state).length }),
  10000,
);
function updateVisibility() {
  const visible = document.visibilityState === "visible" && state.visible;
  // The three wallpaper hooks run in the original line order:
  // Start (image/preloader visible flags) → music → clock/carousel/suspended →
  // End (preview state + lease/begin/preload). Preview feeds End its inputs.
  wallpaper.updateVisibilityStart(visible);
  if(!visible)radialShortcut.cancel();
  musicRuntime?.setVisible(visible,musicState);
  if(musicRuntime && musicNativeVisible!==visible) {
    musicNativeVisible=visible;
    if(!visible)musicLyricsRequestKey="";
    if(visible)requestMusicLyrics();
  }
  wallpaper.updateVisibilityPreview(visible);
  clockTimer.update({
    nativeVisible: state.visible,
    documentVisible: document.visibilityState === "visible",
    view: state.view,
    tab,
    previewOpen: !!content.querySelector(".clock-preview-disclosure")?.open,
  });
  carouselTimer.update(
    visible,
    state.view === "home" &&
      wallpaperHomeItems(state).length > 1 &&
      !matchMedia("(prefers-reduced-motion: reduce)").matches,
  );
  app.classList.toggle("suspended", !visible);
  wallpaper.updateVisibilityEnd(visible);
}
function request(scope, key, ...values) {
  if ((scope === 'clock' ? state.status : state[`${scope}Status`]) === 'saving') return;
  if (['taskbar','minimize','radial','dock','dynamicIsland'].includes(scope) && state[`${scope}Status`]==='loading') return;
  if (bridge.send(scope, key, ...values))
    dispatch({ type: "request", scope, key, value:values[0] });
  else dispatch({ type: "unavailable", scope });
}
content.addEventListener("click", (event) => {
  const button = event.target.closest("button");
  if (!button || button.disabled || button.getAttribute('aria-disabled')==='true') return;
  notices.dismiss();
  if (button.closest("[data-music-root]")) return;
  if (wallpaper.handleContentClick(button)) return;
  else if (button.dataset.view) {
    tab = button.dataset.view === "todayTodo" ? "todo" : button.dataset.view === "dock" ? "dock" : "settings";
    dispatch({ type: "navigate", view: button.dataset.view });
  } else if (button.dataset.action === "back") {
    tab = "settings";
    dispatch({ type: "back" });
  } else if (button.dataset.slide)
    dispatch({
      type: "carousel",
      delta: Number(button.dataset.slide),
      count: wallpaperHomeItems(state).length,
    });
  else if (button.dataset.dot !== undefined)
    dispatch({
      type: "carousel",
      delta: Number(button.dataset.dot) - state.slide,
      count: wallpaperHomeItems(state).length,
    });
  else if (button.dataset.open) {
    const id = button.dataset.open;
    if(id==="music")openMusicDesktopSettings();
    else if(id==="notes"){if(!bridge.notes("openWindow"))showNotice(t("便签暂不可用","Notes are unavailable"));}
    else if (["widgets", "clock", "calendar", "performance", "spectrum", "almanac", "todayTodo", "weather","organizer","icons","taskbar","minimize","radial","dock","dynamicIsland"].includes(id)) {
      if(id==="dynamicIsland")tab="home";
      else if(id==="todayTodo")tab="todo";
      else if(id==="dock")tab="dock";
      else tab="settings";
      dispatch({ type: "navigate", view: id });
    }
    else {
      unavailableTitle =
        [...modules, ...widgets].find((i) => i.id === id)?.title || "此功能";
      dispatch({ type: "navigate", view: "unavailable" });
    }
  } else if (button.dataset.action === "notes-toggle") {
    if (!state.notes.pending && bridge.notes("setActive", {value:!state.notes.enabled})) {
      state = {...state, notes:{...state.notes, pending:true}};
      syncNotesControls();
    }
  } else if(button.dataset.islandStyleWidget){
    if(islandStyleWidgets.includes(button.dataset.islandStyleWidget)){
      state={...state,islandStyleWidget:button.dataset.islandStyleWidget};syncIslandControls(content,state);
    }
  } else if(button.dataset.islandClockStyle){
    const style=button.dataset.islandClockStyle;
    if(['simple','progress','digital','date','flip','pixel'].includes(style)&&style!==(state.dynamicIsland.clockStyle??'simple'))request('dynamicIsland','clockStyle',style);
  } else if(button.dataset.islandCalendarStyle){
    const style=button.dataset.islandCalendarStyle;
    if(['default','chinese-almanac'].includes(style)&&style!==(state.dynamicIsland.calendarStyle??'default'))request('dynamicIsland','calendarStyle',style);
  } else if (button.dataset.islandPreference) {
    const key=button.dataset.islandPreference;
    if(['material','size','animationSpeed','bounce'].includes(key)&&state.dynamicIsland[key]!==button.dataset.value)request('dynamicIsland',key,button.dataset.value);
  } else if (button.dataset.islandScreen!==undefined) {
    const screen=Number(button.dataset.islandScreen);
    if(Number.isInteger(screen)&&screen>=0&&screen<=64&&screen!==state.dynamicIsland.screen)request('dynamicIsland','screen',screen);
  } else if (button.dataset.islandExpansion) {
    const mode=button.dataset.islandExpansion;
    if(['click','hover'].includes(mode)&&state.dynamicIsland.hover!==(mode==='hover'))request('dynamicIsland','hover',mode==='hover');
  } else if (button.matches('button[data-island-shape]')) {
    if(button.dataset.islandShape!==state.dynamicIsland.shape)request('dynamicIsland','shape',button.dataset.islandShape);
  } else if (componentCommands.action(button.dataset.action)) return;
  else if (button.dataset.action === "music-toggle")
    ensureMusicDesktopController().then(controller=>{
      controller.setEnabled(!musicDesktopState.enabled);
    });
  else if (button.dataset.action === "clear") {
    const input = button.closest("form").querySelector("input");
    input.value = "";
    input.focus();
    button.hidden = true;
    wallpaper.handleSearchClear();
  } else if (button.dataset.tab) {
    tab = button.dataset.tab;
    render();
    if(state.view==='dynamicIsland'&&tab==='notifications')sendIslandNotificationCommand({version:1,scope:'island-notifications',action:'snapshot'});
  }
});
content.addEventListener("pointerdown", (event) => {
  if (event.button !== 0 || !isWindowDragTarget(event.target)) return;
  if (bridge.send("window", "drag")) event.preventDefault();
}, true);
document.addEventListener("keydown",event=>{
  if(state.view==='music'&&event.key==='Escape'&&!event.defaultPrevented&&!event.repeat&&
    !document.querySelector('dialog[open]')&&exitMusicFullscreen()){
    event.preventDefault();
    return;
  }
  wallpaper.handleKeydown(event);
});
content.addEventListener("input", (event) => {
  if(event.target.matches('[data-island-hover-delay]')){
    if(event.target.disabled||event.target.getAttribute('aria-disabled')==='true')syncIslandControls(content,state);
    else previewIslandHoverDelay(event.target,event.target.valueAsNumber);
    return;
  }
  if(componentCommands.input(event.target))return;
  if (event.target.matches(".SearchInput"))
    event.target.closest("form").querySelector(".SearchClear").hidden =
      !event.target.value;
});
content.addEventListener("submit", (event) => {
  if (!event.target.matches(".ModuleSearch")) return;
  event.preventDefault();
  const query = event.target.querySelector("input").value.trim();
  if (wallpaper.handleSubmit(query)) return;
  if (query) dispatch({ type: "navigate", view: "search", query });
});
content.addEventListener("change", (event) => {
  if(event.target.matches('[data-island-hover-delay]')){
    const slider=event.target,value=slider.valueAsNumber;
    if(slider.disabled||slider.getAttribute('aria-disabled')==='true'||!validIslandHoverDelay(value)){syncIslandControls(content,state);return;}
    if(value!==(state.dynamicIsland.hoverDelayMs??300)){
      slider.dataset.submitted=String(value);request('dynamicIsland','hoverDelayMs',value);
    }
    return;
  }
  if(componentCommands.change(event.target))return;
  wallpaper.handleChange(event);
});
// Native <details> toggle events do not bubble; capture also covers new pages.
content.addEventListener(
  "toggle",
  (event) => {
    if (event.target.matches(".clock-preview-disclosure")) updateVisibility();
  },
  true,
);
document.addEventListener("visibilitychange", updateVisibility);
const unsubscribe = bridge.subscribe((message) => {
  interactionMotion.capture();
  if(message.type==='dynamicIsland-preview')return;
  if(message.type==='todo-board-state'){todoBoards.receive(message);return;}
  appDiagnostics.receive(message); // records only; routing continues below
  if (wallpaper.handleHostMessage(message)) return;
  if (message.type === "app-update-notice") {
    if (message.manual !== true) return;
    notices.dismiss();
    modal.showUpdateResult(message);
    return;
  }
  if (message.type==="account-state") {
    dispatch({type:"host",message});
    modal.syncAccount(state.wallpaperAccount.status === "signed-in");
  }
  if (message.type === "notes-state") {
    receiveNotes(message);
    return;
  }
  if (applicationSettings.handleMessage(message)) {
    if (message.type === "account-state") {
      titlebar.updateAccount(message);
    }
  } else if (message.type === "navigate") {
    if (message.page === "applicationSettings") {
      showApplicationSettings(message.section);
      return;
    }
    if(message.page==="music") {
      if(message.section==="desktop"){openMusicDesktopSettings();return;}
      dispatch({type:"navigate",view:"music"});
      return;
    }
    tab = message.page==="dynamicIsland" ? "home" : message.page==="todayTodo" ? "todo" : message.page==="dock" ? "dock" : "settings";
    if (state.view !== message.page) {
      state = {...state, view:message.page, history:["icons","taskbar","minimize","radial","dock","dynamicIsland"].includes(message.page)?["home","desktopBeauty"]:["home","desktopBeauty","widgets"]};
      state.musicReturn=null;
    }
    render();
    if(message.page==='radial'&&message.section==='shortcut')radialShortcut.start({waitForState:true});
  } else if (message.type === "visibility") {
    state = reduce(state, { type: "host", message });
    updateVisibility();
    if (!message.visible && state.visible === false &&
      state.visibilityGeneration === message.generation)
      visibilityCleanup.acknowledge(message.generation);
  } else dispatch({ type: "host", message });
});
window.addEventListener("beforeunload", () => {
  clearTimeout(islandNotificationTimeout);unmountIslandNotifications();
  interactionMotion.dispose();
  wallpaper.dispose();
  unmountExpandedWidgets();
  todoBoards.dispose();
  notices.dispose();
  modal.dispose();
  unmountMusicDrop();
  closeMusicPage();
  musicDesktopController?.dispose();
  unmountSelect();
  unmountChoice();
  unmountRanges();
  radialShortcut.dispose();
  clockTimer.dispose();
  carouselTimer.dispose();
  applicationSettings.dispose();
  titlebar.dispose();
  unsubscribe();
  unmountWallpaperListeners();
});
render();
initialized = true;
prepareInitialView(content).then(() => {
  if (!bridge.send("ready")) dispatch({ type: "unavailable", scope:"all" });
}).catch(() => {
  // Keep the native startup deadline active; its visible error path handles
  // missing local assets instead of declaring an incomplete first page ready.
  showNotice(t("首页资源加载失败，请检查安装包内的界面资源。","Could not load home page resources. Check the UI resources in the installation package."));
});
