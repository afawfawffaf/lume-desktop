// App composition root. Three domain controllers are extracted from this
// file and wired here:
//   - app-diagnostics.js: bridge message recording and fault announcements.
//   - app-wallpaper.js:   preview lease, drop import, scroll memory, actions.
//   - app-music.js:       desktop media controls and the music runtime.
// Each domain factory receives its dependencies and never copies state: the
// single mutable source stays `state` in this file, and every domain read or
// write goes through the injected getState()/setState() (or, for the music
// domain, reads via getState() since music never writes the shared state).
// The bridge.subscribe router below and dispatch() keep the original
// if-chain order; domain handlers only consume their own messages.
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
import {mountDockSummonShortcut} from './dock.js';
import {islandStatus,syncIslandControls,validIslandHoverDelay,previewIslandHoverDelay} from './dynamic-island.js';
import {createComponentSettingsController} from './component-settings.js';
import {createComponentSettingsCommands} from './component-settings-commands.js';
import {createExternalToolShortcutRecorder} from './external-tools.js';
import {islandStyleWidgets} from './island-styles.js';
import {mountExpandedWidgetPicker} from './expanded-widgets.js';
import {mountTodoBoards} from './todo-board.js';
import {mountIslandNotifications,syncIslandNotifications} from './island-notifications.js';
import { wallpaperHomeItems, wallpaperHeroImageUrl } from "./wallpapers.js";
import { modules, widgets, localizedItem } from "./catalog.js";
import { isWindowDragTarget } from "./window-interaction.js";
import { mountApplicationSettings } from "./application-settings.js";
import { createNoticeController } from "./notice.js";
import { createLumeModalController } from "./lume-modal.js";
import { setLanguage, t } from "./localization.js";
import { createAppDiagnostics } from "./app-diagnostics.js";
import { createAppWallpaper } from "./app-wallpaper.js";
import { createAppMusic } from "./app-music.js";
const bridge = createBridge();
// Diagnostics domain (ui/app-diagnostics.js): records bridge messages and
// de-duplicates fault notices without consuming the message. showNotice is a
// hoisted function declaration and notices is created just below, both before
// the first message can arrive — eager creation is safe.
const appDiagnostics = createAppDiagnostics({ showNotice });
const diagnostics = appDiagnostics.diagnostics;
let state = initialState(),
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
// Wallpaper domain (ui/app-wallpaper.js) is created below, after `modal`
// exists: the factory eagerly needs both notices and modal references.
const componentCommands=createComponentSettingsCommands({getState:()=>state,request,
  send:(...command)=>bridge.send(...command),showNotice});
// 本 fork：轻雪工具的全局快捷键录制器。编码与轮盘菜单一致。
// 直接走 JSON 协议：快捷键要同时带 code 和 mode，v1 扁平协议表达不了，
// 也不能复用 request()——它的第一个参数是 scope，形状对不上。
const externalToolShortcut=createExternalToolShortcutRecorder({
  getState:()=>state,
  send:(action,...rest)=>bridge.sendExternalTool(action,...rest),
  showNotice,
});
const unmountSelect=mountSettingsSelect(content,(id,value)=>componentCommands.select(id,value));
const unmountChoice=mountSettingsChoice(content);
const radialShortcut=mountRadialShortcut(content,{
  getState:()=>state,onShortcut:code=>request('radial','shortcut',code),
  onCaptureChange:active=>bridge.send('radial','capture',active),
});
const dockSummonShortcut=mountDockSummonShortcut(content,{
  getState:()=>state,onShortcut:code=>request('dock','summonShortcut',code),
  onCaptureChange:active=>bridge.send('dock','summonCapture',active),
});
const componentSettings=createComponentSettingsController({
  root:content,showNotice,
  afterSync:(scope,nextState)=>{
    if(scope==='radial'||scope==='all')radialShortcut.sync();
    if(scope==='dock'||scope==='all')dockSummonShortcut.sync();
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
  { onSettings: showApplicationSettings, onMusic: () => music.handleTitlebarMusic(),
    onLogout: () => applicationSettings.logout() },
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
// Music domain (ui/app-music.js): desktop media controls, the lazily loaded
// music runtime and music bridge messages. Created after titlebar exists so
// the immersive sync can reach it; the titlebar music button above calls
// music.handleTitlebarMusic() (the const is initialized before any click).
// The shipped-entry test (ui/tests/music-entry.test.js) requires the lazy
// music-entry import to stay literally in app.js, so the importer is injected.
const music=createAppMusic({
  bridge,content,
  getState:()=>state,
  showNotice,t,dispatch,titlebar,updateVisibility,notices,
  importMusicEntry: () => import('./music-entry.js'),
});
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
  // The settings component owns the section while the user clicks around; the
  // shell only needs the value so a later refresh reopens the same panel.
  onSectionChange: (section) => { applicationSettingsSection = section; },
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
  if (music.handleEvent(event)) return;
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
  dockSummonShortcut.cancel();
  wallpaper.renderPrelude();
  if (state.view !== "music") music.closeMusicPage();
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
      content.innerHTML = catalog({...state,musicDesktop:music.desktopState()}, true);
      break;
    case "dynamicIsland":
      content.innerHTML = componentSettings.render(state.view,state,tab);
      break;
    case "music":
      music.openMusicPage();
      break;
    case "wallpaperLocal":
    case "wallpaperOfficial":
      content.innerHTML = library(state);
      break;
    case "search":
      content.innerHTML = search({...state,musicDesktop:music.desktopState()});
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
  music.syncTitlebarImmersive();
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
  // End (preview state + lease/begin/preload). End recomputes the preview
  // inputs that the original code computed mid-function; nothing between the
  // two positions reads them, so collapsing Preview into End is behavior-neutral.
  wallpaper.updateVisibilityStart(visible);
  if(!visible)radialShortcut.cancel();
  music.updateMusicRuntimeVisibility(visible);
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
  if (['taskbar','minimize','radial','dock','dynamicIsland','externalTools'].includes(scope) && state[`${scope}Status`]==='loading') return;
  // 外部工具走 JSON 协议：快捷键需要同时带 code 和 mode。
  const ok = scope === 'externalTool'
    ? bridge.sendExternalTool(key, ...values)
    : bridge.send(scope, key, ...values);
  if (ok)
    dispatch({ type: "request", scope, key, value:values[0] });
  else dispatch({ type: "unavailable", scope });
}
content.addEventListener("click", (event) => {
  const button = event.target.closest("button");
  if (!button || button.disabled || button.getAttribute('aria-disabled')==='true') return;
  notices.dismiss();
  if (music.isMusicRoot(button)) return;
  if (wallpaper.handleContentClick(button)) return;
  // 录制器优先：录制中点击录制按钮本身只切换状态，不当作普通命令。
  if (externalToolShortcut.click(button)) return;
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
    if(id==="music")music.openMusicDesktopSettings();
    else if(id==="notes"){if(!bridge.notes("openWindow"))showNotice(t("便签暂不可用","Notes are unavailable"));}
    else if (["widgets", "clock", "calendar", "performance", "spectrum", "almanac", "todayTodo", "weather","organizer","icons","taskbar","minimize","radial","dock","dynamicIsland","externalTools"].includes(id)) {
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
  } else if (button.dataset.dockSummonMode) {
    const mode=button.dataset.dockSummonMode;
    if(state.dock.summonEnabled&&mode!==state.dock.summonMode)request('dock','summonMode',mode);
  } else if (componentCommands.action(button.dataset.action)) return;
  else if (button.dataset.action === "music-toggle")
    music.toggleDesktop();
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
  // 录制中先交给录制器：它要吞掉按键，避免触发页面自己的快捷键。
  if(externalToolShortcut.key(event))return;
  if (music.handleKeydown(event)) return;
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
  // Diagnostics record every remaining message but never consume it; the
  // original inline block also fell through to the routing below.
  appDiagnostics.receive(message);
  // Wallpaper engagement quota/error notices precede the generic notices
  // below: without this branch they would fall into dispatch() as host
  // messages and surface as inline page feedback instead of modals.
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
  }
  // Order matters: applicationSettings consumes its own state messages before
  // navigate/visibility; only messages none of the domains claimed reach
  // dispatch(), whose internal if-chain mirrors the original branch order.
  else if (message.type === "navigate") {
    if (message.page === "applicationSettings") {
      showApplicationSettings(message.section);
      return;
    }
    if(message.page==="music") {
      if(message.section==="desktop"){music.openMusicDesktopSettings();return;}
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
  dockSummonShortcut.dispose();
  wallpaper.dispose();
  unmountExpandedWidgets();
  todoBoards.dispose();
  notices.dispose();
  modal.dispose();
  music.dispose();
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
