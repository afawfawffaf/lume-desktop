import {
  selectedWallpaper,
  selectedWallpaperEngagement,
  canLikeWallpaper,
  wallpaperAssetPreferredUrl,
  rememberWallpaperAssetFailure,
  rememberWallpaperAssetSuccess,
  wallpaperPreloadTargets,
  wallpaperHomePreloadTargets,
  createWallpaperPreviewController,
  wallpaperNotice,
  wallpaperEngagementError,
  wallpaperCollection,
  playlistInvalidIds, playlistCountdown, playlistDropIndex,
} from "./wallpapers.js";
import { updateWallpaperPreviewButton, updateWallpaperDownloadControls, syncWallpaperControls } from "./pages.js";
import { syncIslandControls } from "./dynamic-island.js";
import { mountWallpaperImages } from "./wallpaper-images.js";
import { createWallpaperPreloader } from './wallpaper-preloader.js';
import { mountWallpaperDrop } from "./wallpaper-drop.js";
import { createWallpaperScrollMemory } from "./wallpaper-navigation.js";
import { t } from "./localization.js";

// Wallpaper domain: preview lease, drop import, catalog scroll memory and
// wallpaper actions. state stays with app.js: reads go through getState()
// and `state = reduce(state, ...)` becomes `apply(event)` below.
// apply(event) is deliberately NOT app.js's dispatch(): it reduces the event
// into state directly, skipping dispatchPrelude, matching the original
// in-place `state = reduce(state, ...)` semantics.
// t is imported from localization.js above; app.js's dispatch/render/
// updateVisibility are hoisted function declarations, so passing them here
// only captures the binding.
export function createAppWallpaper({ bridge, content, doc, getState, apply,
  showNotice, dispatch, modal, notices, render, updateVisibility }) {
  let wallpaperPreviewLease = null, wallpaperPreviewIntent = null, wallpaperPendingRemove = null;
  let wallpaperStatsId = "";
  let workshopRequested=false;
  const wallpaperPreloader = createWallpaperPreloader({ onSuccess: rememberWallpaperAssetSuccess, onFailure: rememberWallpaperAssetFailure });
  let rememberedHomeView = null;
  const wallpaperScroll = createWallpaperScrollMemory();
  const unmountWallpaperImages = mountWallpaperImages(content);
  const unmountWallpaperDrop = mountWallpaperDrop(document, {
    isEnabled: () => getState().view === "wallpaperLocal" && getState().wallpaper.status !== "busy" &&
      ["idle", "error"].includes(getState().wallpaperStatus),
    onError: text => showNotice(text === "一次最多导入 32 个壁纸文件"
      ? t("一次最多导入 32 个壁纸文件", "You can import up to 32 wallpaper files at a time.") : text),
    onFiles: files => {
      if (bridge.dropFiles(files)) {
        notices.dismiss();
        dispatch({ type: "request", scope: "wallpaper", key: "import" });
      } else showNotice(t("无法接收拖入的文件，请使用添加壁纸或更新 WebView2 Runtime", "Could not receive dropped files. Use Add wallpaper or update WebView2 Runtime."));
    },
  });
  const wallpaperPreview = createWallpaperPreviewController({
    getVideo: () => content.querySelector(".wallpaper-preview-video"),
    getImage: () => content.querySelector(".wallpaper-detail-poster"),
    onChange: playing => updateWallpaperPreviewButton(content, playing),
    onError: failWallpaperPreview,
  });

  function releaseHiddenPageResources() {
    // Hidden manager pages do not need decoded hero images. Browser disk cache
    // keeps the next restore fast while releasing the JS-owned Image references.
    wallpaperPreloader.setVisible(false);
    if (rememberedHomeView && !content.contains(rememberedHomeView.root)) rememberedHomeView = null;
  }
  function stopWallpaperPreview() {
    const leased = wallpaperPreviewLease !== null;
    wallpaperPreviewLease = null;
    wallpaperPreview.stop();
    if (leased) bridge.wallpaper("endPreview");
  }
  function failWallpaperPreview(text) {
    if (wallpaperPreviewIntent) wallpaperPreviewIntent.failed = true;
    stopWallpaperPreview();
    showNotice(text);
  }
  function beginWallpaperPreview(item) {
    wallpaperPreviewLease = { selectionId: item.id, revision: getState().wallpaper.revision, started: false,
      retryAttempted: false, failedUrls: new Set(), assetSource: "", mediaUrl: "" };
    if (!bridge.wallpaper("preview", { id: item.libraryItem?.id || item.id }))
      failWallpaperPreview(t("宿主未连接，无法播放预览", "Host disconnected. Preview playback is unavailable."));
  }
  function wallpaperPreviewSurface() {
    return {
      nativeVisible: getState().visible,
      documentVisible: document.visibilityState === "visible",
      view: getState().view,
      id: selectedWallpaper(getState())?.id || "",
    };
  }
  function handleWallpaperPreviewFailure(lease, media, source, failedUrl) {
    if (wallpaperPreviewLease !== lease) return;
    const failed = failedUrl || lease.mediaUrl;
    if (failed && !lease.failedUrls.has(failed)) {
      lease.failedUrls.add(failed);
      rememberWallpaperAssetFailure(source, failed);
    }
    const retry = wallpaperAssetPreferredUrl(source);
    if (!lease.retryAttempted && retry && retry !== failed) {
      lease.retryAttempted = true;
      lease.mediaUrl = retry;
      void playWallpaperPreviewAttempt(lease, media, source, retry);
      return;
    }
    failWallpaperPreview(t("预览播放失败，请检查网络或媒体文件", "Preview playback failed. Check the network or media file."));
  }
  function playWallpaperPreviewAttempt(lease, media, source, url) {
    if (wallpaperPreviewLease !== lease) return;
    lease.assetSource = source;
    lease.mediaUrl = url;
    void wallpaperPreview.play({ ...media, url, assetSource: source }, wallpaperPreviewSurface(),
      { reportError: false }).then(playing => {
        if (wallpaperPreviewLease !== lease || lease.mediaUrl !== url) return;
        if (playing) rememberWallpaperAssetSuccess(source, url);
        else handleWallpaperPreviewFailure(lease, media, source, url);
      });
  }
  function continueWallpaperPreview() {
    const lease = wallpaperPreviewLease;
    if (!lease || getState().wallpaper.revision <= lease.revision) return;
    const item = selectedWallpaper(getState());
    if (!item || item.missing) { stopWallpaperPreview(); return; }
    if (lease.started) {
      // A refreshed catalog can replace an old full-size URL with a short clip;
      // a finished download can replace it with local media. Keep playback intent.
      const source = item.libraryItem && !item.libraryItem.missing ? item.libraryItem.url : item.url;
      if (source && source !== lease.assetSource) {
        stopWallpaperPreview(); beginWallpaperPreview(item);
      }
      return;
    }
    if (getState().wallpaper.error) {
      failWallpaperPreview(wallpaperNotice(getState()) || t("壁纸预览暂时不可用，请重试", "Wallpaper preview is temporarily unavailable. Please try again."));
      return;
    }
    const media = item.libraryItem && !item.libraryItem.missing ? { ...item, url: item.libraryItem.url } : item;
    if (!media.url) return;
    const source = media.url, candidate = wallpaperAssetPreferredUrl(source);
    if (!candidate) {
      failWallpaperPreview(t("预览播放失败，请检查网络或媒体文件", "Preview playback failed. Check the network or media file."));
      return;
    }
    lease.started = true;
    playWallpaperPreviewAttempt(lease, media, source, candidate);
  }
  function ensureWallpaperCatalog() {
    const state = getState();
    const needsCatalog = ["home", "wallpaperOfficial", "search"].includes(state.view) ||
      (state.view === "wallpaperDetail" && state.wallpaperSelection?.source === "official");
    if (!needsCatalog || state.wallpaperCatalogRequested ||
      ["loading", "saving", "unavailable"].includes(state.wallpaperStatus) || state.wallpaper.catalogStatus === "loading") return;
    apply({ type: "wallpaper-catalog-requested" });
    if (getState().wallpaper.catalogStatus === "idle" || getState().wallpaper.catalogStatus === "failed") requestWallpaper("refresh");
    else if (getState().wallpaper.catalogError === "WALLPAPER_CATALOG_CACHED") requestWallpaper("refreshVideos");
  }
  function syncWallpaperStats() {
    const id = getState().view === "wallpaperDetail" ? selectedWallpaper(getState())?.officialId || "" : "";
    if (id === wallpaperStatsId) return;
    wallpaperStatsId = id;
    apply({ type: "wallpaper-engagement-reset" });
    bridge.wallpaper(id ? "stats" : "endStats", id ? { id } : {});
  }
  function requestWallpaper(action, fields = {}) {
    if (getState().wallpaperStatus === "saving" && !["cancel", "stopAll"].includes(action)) return false;
    if (bridge.wallpaper(action, fields)) {
      dispatch({ type: "request", scope: "wallpaper", key: action });
      return true;
    }
    dispatch({ type: "unavailable", scope: "wallpaper" });
    return false;
  }
  function sendPlaylist(action, fields = {}) {
    if (bridge.wallpaper(action, fields)) {
      dispatch({ type: "request", scope: "wallpaper", key: action });
      return true;
    }
    dispatch({ type: "unavailable", scope: "wallpaper" });
    return false;
  }
  function filteredWorkshopItems(state) {
    const source=state.view==="wallpaperOfficial"?"official":"local";
    const filter=state.wallpaperBrowse[source];
    const all=source==="official"?state.wallpaper.catalog:state.wallpaper.library;
    const query=filter.query.trim().toLocaleLowerCase();
    return all.filter(item=>item.workshop &&
      (filter.kind==="all"||item.kind===filter.kind||(filter.kind==="workshop"&&item.workshop)) &&
      item.title.toLocaleLowerCase().includes(query));
  }
  function hotkeyText(keys) {
    const names={16:"Shift",17:"Ctrl",18:"Alt",91:"Win"};
    const parts=[];
    for (const code of keys||[]) {
      if (typeof code!=="number") continue;
      if (names[code]) parts.push(names[code]);
      else if (code>=65&&code<=90) parts.push(String.fromCharCode(code));
      else if (code>=48&&code<=57) parts.push(String.fromCharCode(code));
      else if (code>=112&&code<=123) parts.push("F"+(code-111));
      else parts.push("#"+code);
    }
    return parts.join("+");
  }
  function parseHotkey(text) {
    const parts=String(text||"").split("+").map(part=>part.trim()).filter(Boolean);
    const codes=[];
    for (const part of parts) {
      const lower=part.toLowerCase();
      if (lower==="alt") codes.push(18);
      else if (lower==="ctrl"||lower==="control") codes.push(17);
      else if (lower==="shift") codes.push(16);
      else if (lower==="win"||lower==="super"||lower==="meta") codes.push(91);
      else if (/^[a-z]$/.test(lower)) codes.push(lower.toUpperCase().charCodeAt(0));
      else if (/^[0-9]$/.test(lower)) codes.push(lower.charCodeAt(0));
      else {
        const match=/^f([1-9]|1[0-2])$/i.exec(part);
        if (!match) return null;
        codes.push(111+Number(match[1]));
      }
    }
    if (!codes.length) return [];
    if (codes.length>4||new Set(codes).size!==codes.length) return null;
    return codes;
  }
  function setWallpaperPanel(panel, { restoreFocus = false } = {}) {
    const previous = getState().wallpaperPanel;
    dispatch({ type: "wallpaper-panel", panel });
    if (panel) {
      const overlay = content.querySelector(`[data-wallpaper-overlay="${panel}"]`);
      (panel === "targets" ? overlay?.querySelector("button:not(:disabled)") : overlay)?.focus({ preventScroll: true });
    } else if (restoreFocus && previous) {
      content.querySelector(`[data-wallpaper-panel="${previous}"]`)?.focus({ preventScroll: true });
    }
  }
  function closeWallpaperSelectMenus() {
    content.querySelectorAll(".wallpaper-select-menu:not([hidden])").forEach(menu => {
      menu.hidden = true;
      menu.closest(".wallpaper-select")?.querySelector(".wallpaper-select-trigger")?.setAttribute("aria-expanded", "false");
    });
  }
  function playlistFields() {
    const get=key=>content.querySelector("#wallpaper-playlist-"+key);
    return {enabled:get("enabled"),mode:get("mode"),hours:get("hours"),minutes:get("minutes"),
      time:get("time"),order:get("order")};
  }
  function updatePlaylistConfig() {
    const {mode,hours,minutes}=playlistFields();
    if(!mode)return;
    content.querySelector(".playlist-interval").hidden=mode.value==="daily";
    content.querySelector(".playlist-daily").hidden=mode.value!=="daily";
    minutes.setCustomValidity("");
    const delay=hours.valueAsNumber*60+minutes.valueAsNumber;
    for(const button of content.querySelectorAll(".playlist-presets button"))
      button.setAttribute("aria-pressed",String(Number(button.dataset.minutes)===delay));
  }
  function wallpaperAction(button) {
    const action = button.dataset.wallpaperAction;
    if (action==="workshopFilter") {
      const active=getState().wallpaperBrowse.local.kind==="workshop";
      dispatch({type:"wallpaper-filter",kind:active?"all":"workshop",query:""});
      return;
    }
    if (action==="scanWorkshop") { requestWallpaper(action); return; }
    if (action==="playlistPanel") {
      dispatch({type:"wallpaper-playlist-panel",open:!getState().wallpaperPlaylistOpen});
      content.querySelector(".playlist-disclosure")?.focus({preventScroll:true});
      return;
    }
    if (action==="playlistPrevious" || action==="playlistNext") { sendPlaylist(action); return; }
    if (action==="playlistPlay") {
      sendPlaylist("playlistEnabled",{value:!getState().wallpaper.playlist.enabled});
      return;
    }
    if (action==="playlistNew" || action==="playlistDuration") {
      const editing=action==="playlistDuration";
      dispatch({type:"wallpaper-playlist-dialog",dialog:{mode:editing?"duration":"new",id:button.dataset.id||""}});
      const input=content.querySelector(editing?"#wallpaper-playlist-duration":"#wallpaper-playlist-name");
      input?.focus();
      input?.select();
      return;
    }
    if (action==="playlistDurationReset") {
      const dialog=getState().wallpaperPlaylistDialog;
      if (dialog?.mode==="duration" && sendPlaylist("playlistDuration",{id:dialog.id,value:0}))
        dispatch({type:"wallpaper-playlist-dialog",dialog:null});
      return;
    }
    if (action==="playlistToggle") {
      const id=button.dataset.id || "";
      const items=getState().wallpaper.playlist?.items || [];
      sendPlaylist(items.includes(id)?"playlistRemove":"playlistAdd", {id});
      return;
    }
    if (action==="playlistSelect") {
      const id=button.dataset.id || "";
      dispatch({type:"wallpaper-playlist-select",
        id:getState().wallpaperPlaylistSelected===id?"":id});
      return;
    }
    if (action==="playlistRemoveSelected") {
      const id=getState().wallpaperPlaylistSelected || "";
      if (id && sendPlaylist("playlistRemove", {id})) {
        dispatch({type:"wallpaper-playlist-select", id:""});
      }
      return;
    }
    if (action==="playlistRemove") { sendPlaylist("playlistRemove", {id:button.dataset.id || ""}); return; }
    if (action==="playlistClear") {
      const state=getState(),items=state.wallpaper.playlist?.items || [];
      const library=state.wallpaper.library || [];
      if (!library.length) {
        showNotice(t("壁纸列表还没加载完","Wallpapers are still loading."));
        return;
      }
      const invalid=playlistInvalidIds(items, library);
      if (!invalid.length) {
        showNotice(t("播放列表里没有失效的壁纸","No missing wallpapers in the playlist."));
        return;
      }
      let sent=0;
      for (const id of invalid) if (bridge.wallpaper("playlistRemove", {id})) sent++;
      if (sent) dispatch({type:"request",scope:"wallpaper",key:"playlistRemove"});
      return;
    }
    if (action==="playlistLoad") {
      dispatch({type:"wallpaper-playlist-dialog",dialog:{mode:"load",selected:"",name:"",keys:""}});
      if (bridge.wallpaper("playlistSaved")) dispatch({type:"request",scope:"wallpaper",key:"playlistSaved"});
      return;
    }
    if (action==="playlistSave") {
      const state=getState();
      const currentName=state.wallpaper.playlist?.name || "";
      const existing=state.wallpaper.playlistSaved?.find(entry=>entry.name===currentName);
      dispatch({type:"wallpaper-playlist-dialog",dialog:{mode:"save",selected:existing?.name||"",name:currentName,keys:hotkeyText(existing?.keys)}});
      if (bridge.wallpaper("playlistSaved")) dispatch({type:"request",scope:"wallpaper",key:"playlistSaved"});
      return;
    }
    if (action==="playlistConfigToggle") {
      dispatch({type:"wallpaper-playlist-dialog",dialog:{mode:"config",list:getState().wallpaper.playlist}});
      playlistFields().enabled?.focus({preventScroll:true});
      return;
    }
    if(action==="playlistPreset"||action==="playlistDefaults"){
      const fields=playlistFields();
      const delay=Number(button.dataset.minutes||60);
      fields.hours.value=Math.floor(delay/60);
      fields.minutes.value=delay%60;
      if(action==="playlistDefaults"){
        fields.mode.value="timer";
        fields.order.value="sorted";
        fields.enabled.checked=false;
        fields.time.value="08:00";
        fields.mode.dispatchEvent(new Event("input",{bubbles:true}));
      }
      updatePlaylistConfig();
      return;
    }
    if (action==="playlistDialogSelect") {
      const dialog=getState().wallpaperPlaylistDialog;
      if (!dialog) return;
      const name=button.dataset.name || "";
      if (dialog.mode==="save") {
        const saved=(getState().wallpaper.playlistSaved||[]).find(entry=>entry.name===name);
        dispatch({type:"wallpaper-playlist-dialog-update",fields:{selected:name,name,keys:saved?hotkeyText(saved.keys):""}});
      } else {
        dispatch({type:"wallpaper-playlist-dialog-update",fields:{selected:name}});
      }
      return;
    }
    if (action==="playlistDialogCancel") {
      dispatch({type:"wallpaper-playlist-dialog",dialog:null});
      return;
    }
    if (action==="playlistDialogDelete") {
      const dialog=getState().wallpaperPlaylistDialog;
      if (!dialog?.selected) return;
      if (sendPlaylist("playlistDelete",{name:dialog.selected})) {
        dispatch({type:"wallpaper-playlist-dialog-update",fields:{selected:""}});
      }
      return;
    }
    if (action==="playlistDialogConfirm") {
      const state=getState(),dialog=state.wallpaperPlaylistDialog;
      if (!dialog) return;
      if (dialog.mode==="duration") {
        const input=content.querySelector("#wallpaper-playlist-duration");
        if (!input?.reportValidity()) return;
        if (sendPlaylist("playlistDuration",{id:dialog.id,value:input.valueAsNumber}))
          dispatch({type:"wallpaper-playlist-dialog",dialog:null});
        return;
      }
      if (dialog.mode==="config") {
        const {enabled,mode,hours,minutes,time,order}=playlistFields();
        const list=dialog.list;
        if(state.wallpaper.playlist.name!==list.name){
          dispatch({type:"wallpaper-playlist-dialog",dialog:null});
          showNotice(t("当前播放列表已切换，请重新打开配置","Playlist changed. Reopen settings."));
          return;
        }
        let delay=list.delay,at=list.time||"08:00";
        if(mode.value==="daily"){
          if(!time.reportValidity())return;
          at=time.value;
        }else{
          if(!hours.reportValidity()||!minutes.reportValidity())return;
          delay=hours.valueAsNumber*60+minutes.valueAsNumber;
          if(delay<1||delay>1440){
            minutes.setCustomValidity(t("间隔应为 1 分钟至 24 小时","Use an interval between 1 minute and 24 hours."));
            minutes.reportValidity();
            return;
          }
        }
        if(sendPlaylist("playlistConfig",{name:list.name,enabled:enabled.checked,mode:mode.value,
            time:at,delay,order:order.value})){
          dispatch({type:"wallpaper-playlist-dialog",dialog:null});
          content.querySelector('[data-wallpaper-action="playlistConfigToggle"]')?.focus({preventScroll:true});
        }
        return;
      }
      if (dialog.mode==="load") {
        if (!dialog.selected) { showNotice(t("请选择要读取的播放列表","Choose a playlist to load.")); return; }
        if (sendPlaylist("playlistLoad",{name:dialog.selected})) dispatch({type:"wallpaper-playlist-dialog",dialog:null});
        return;
      }
      const name=(content.querySelector("#wallpaper-playlist-name")?.value || "").trim();
      const keysInput=content.querySelector("#wallpaper-playlist-keys");
      const rawKeys=keysInput?.value || "";
      if (!name) { showNotice(t("请填写播放列表名称","Enter a playlist name.")); return; }
      if (new TextEncoder().encode(name).length>128) {
        showNotice(t("名称过长，请缩短后重试","Please use a shorter playlist name."));return;
      }
      if (dialog.mode==="new") {
        if (state.wallpaper.playlistSaved?.some(entry=>entry.name===name)) {
          const input=content.querySelector("#wallpaper-playlist-name");
          input.setCustomValidity(t("已有同名播放列表，请换一个名称","This playlist name is already in use."));
          input.reportValidity();
          input.addEventListener("input",()=>input.setCustomValidity(""),{once:true});
          return;
        }
        if (sendPlaylist("playlistNew",{name})) dispatch({type:"wallpaper-playlist-dialog",dialog:null});
        return;
      }
      // Saving a copy under a new name must not claim the original shortcut.
      const keys=name!==dialog.name && keysInput?.dataset.keys===undefined ? [] : keysInput?.dataset.keys!==undefined
        ? keysInput.dataset.keys.split(",").filter(Boolean).map(Number).filter(code=>Number.isInteger(code))
        : parseHotkey(rawKeys);
      if (keys===null) { showNotice(t("热键格式无效，例如 Alt+O","Invalid hotkey, for example Alt+O.")); return; }
      if (sendPlaylist("playlistSave",{name,keys:keys.join(",")})) dispatch({type:"wallpaper-playlist-dialog",dialog:null});
      return;
    }
    if (action === "preview") {
      if (wallpaperPreview.playing || wallpaperPreviewLease) {
        if (wallpaperPreviewIntent) wallpaperPreviewIntent.wantsPlay = false;
        stopWallpaperPreview();
      }
      else {
        const item = selectedWallpaper(getState());
        if (!item) return;
        wallpaperPreviewIntent = { selectionId: item.id, wantsPlay: true, failed: false };
        updateVisibility();
      }
    } else if (action === "remove") {
      if (wallpaperPreviewIntent) wallpaperPreviewIntent.wantsPlay = false;
      stopWallpaperPreview();
      wallpaperPendingRemove = { id: button.dataset.wallpaperId, revision: getState().wallpaper.revision,
        selection: { ...getState().wallpaperSelection } };
      if (!requestWallpaper("remove", { id: button.dataset.wallpaperId })) wallpaperPendingRemove = null;
    } else if (action === "download") requestWallpaper(action, { id: button.dataset.wallpaperId });
    else if (action === "like") {
      const item = selectedWallpaper(getState());
      if (!canLikeWallpaper(getState(), item) || button.dataset.wallpaperId !== item.officialId) return;
      if (bridge.wallpaper("like", { id: item.officialId, value: !selectedWallpaperEngagement(getState(), item).liked }))
        dispatch({ type: "wallpaper-like-request", id: item.officialId });
      else dispatch({ type: "unavailable", scope: "wallpaper" });
    }
    else if (action === "apply" || action === "applyAll") {
      apply({ type: "wallpaper-apply-target", target: action === "applyAll" ? "all" : "display" });
      if (action === "apply") apply({ type: "wallpaper-display", display: button.dataset.wallpaperDisplay });
      setWallpaperPanel(null, { restoreFocus: true });
      requestWallpaper(action, { id: button.dataset.wallpaperId,
        ...(action === "apply" ? { display: getState().wallpaperDisplay } : {}) });
    }
    else if (["pause", "resume", "stop"].includes(action)) {
      setWallpaperPanel(null, { restoreFocus: true });
      requestWallpaper(action, { display: button.dataset.wallpaperDisplay || getState().wallpaperDisplay });
    }
    else if (action === "pauseFullscreen") requestWallpaper(action, { value: !getState().wallpaper.pauseFullscreen });
    else if (["refresh", "import", "stopAll", "cancel"].includes(action)) requestWallpaper(action);
  }
  function preloadWallpaperAssets() {
    wallpaperPreloader.warm([...wallpaperPreloadTargets(getState()), ...wallpaperHomePreloadTargets(getState())]);
  }

  // updateVisibility helpers: app.js's shared updateVisibility calls these in
  // the original line order (start → clock/carousel/suspended → end). End
  // recomputes the preview inputs (originally computed mid-function); nothing
  // between the two positions reads them, so the merge is behavior-neutral.
  let countdownTimer;
  function updateCountdown() {
    clearTimeout(countdownTimer);
    const playlist=getState().wallpaper.playlist;
    const clock=content.querySelector("[data-playlist-countdown]");
    if (!clock) return;
    clock.textContent=playlistCountdown(playlist);
    const left=playlist.switchAt-Date.now();
    if (playlist.enabled && left>0)
      countdownTimer=setTimeout(updateCountdown,left%1000+15);
  }
  function updateVisibilityStart(visible) {
    clearTimeout(countdownTimer);
    if (visible && getState().view==="wallpaperLocal") updateCountdown();
    unmountWallpaperImages.setVisible(visible);
    wallpaperPreloader.setVisible(visible);
  }
  function updateVisibilityEnd(visible) {
    const previewItem=selectedWallpaper(getState());
    const canPreview=visible && getState().view==="wallpaperDetail" && ["video","image"].includes(previewItem?.kind) &&
      !previewItem.missing && getState().wallpaperStatus!=="unavailable";
    wallpaperPreview.update({
      nativeVisible: getState().visible, documentVisible: document.visibilityState === "visible",
      view: getState().view, id: previewItem && !previewItem.missing ? previewItem.id : "",
    });
    if (wallpaperPreviewLease && (!canPreview ||
      previewItem?.id !== wallpaperPreviewLease.selectionId)) stopWallpaperPreview();
    if (canPreview && wallpaperPreviewIntent?.wantsPlay && !wallpaperPreviewIntent.failed &&
      wallpaperPreviewIntent.selectionId === previewItem.id && !wallpaperPreviewLease) beginWallpaperPreview(previewItem);
    if (visible) preloadWallpaperAssets();
  }

  // Render hooks keeping the original call order inside app.js's render().
  function renderPrelude() {
    if (getState().view==="wallpaperLocal" && !workshopRequested && !getState().wallpaper.workshop)
      workshopRequested=bridge.wallpaper("scanWorkshop");
    syncWallpaperStats();
    wallpaperScroll.capture(content);
    stopWallpaperPreview();
    const previewItem = getState().view === "wallpaperDetail" ? selectedWallpaper(getState()) : null;
    wallpaperPreviewIntent = previewItem && ["video", "image"].includes(previewItem.kind)
      ? { selectionId: previewItem.id, wantsPlay: true, failed: false } : null;
  }
  function captureHomeView() {
    const homeRoot = content.querySelector('.HomeRoot:has(> .HomeHero)');
    if (homeRoot) rememberedHomeView = { root: homeRoot, key: homeRoot.dataset.homeKey };
  }
  function rememberedHome() { return rememberedHomeView; }
  function setRememberedHome(view) { rememberedHomeView = view; }
  function restoreScroll() { wallpaperScroll.restore(content, getState()); }
  function captureScroll() { wallpaperScroll.capture(content); }

  // dispatch prelude: reset scroll memory on filter/page events.
  function dispatchPrelude(event) {
    if (event.type === "wallpaper-filter" || event.type === "wallpaper-page") wallpaperScroll.reset();
  }
  function handleEngagementEvent(event) {
    if ((event.type === "host" && ["wallpaper-engagement-state", "account-state"].includes(event.message.type)) ||
      event.type === "wallpaper-like-request") {
      syncWallpaperControls(content, getState(), wallpaperPreview.playing);
      return true;
    }
    return false;
  }
  function handleEvent(event, previousWallpaper) {
    const state = getState();
    if (event.type.startsWith("wallpaper-playlist-") && state.view==="wallpaperLocal") {
      syncWallpaperControls(content,state,wallpaperPreview.playing);
      updateVisibility();
      return true;
    }
    if (event.type === "host" && event.message.type === "wallpaper-state" && wallpaperPendingRemove &&
      state.wallpaper.revision > wallpaperPendingRemove.revision) {
      if (event.message.error) wallpaperPendingRemove = null;
      else if (Object.hasOwn(event.message, "library") &&
        !state.wallpaper.library.some(item => item.id === wallpaperPendingRemove.id)) {
        const selection = wallpaperPendingRemove.selection;
        wallpaperPendingRemove = null;
        if (state.view === "wallpaperDetail" && state.wallpaperSelection?.id === selection.id &&
          state.wallpaperSelection?.source === selection.source) {
          apply({ type: "back" });
          render();
        } else syncWallpaperControls(content, getState(), wallpaperPreview.playing);
        showNotice(t("壁纸已从我的壁纸移除", "Wallpaper removed from My wallpapers."));
        return true;
      }
    }
    if (event.type === "host" && event.message.type === "wallpaper-progress") {
      if (previousWallpaper.download !== getState().wallpaper.download)
        updateWallpaperDownloadControls(content, getState());
      return true;
    } else if ((event.type === "host" && event.message.type === "wallpaper-state") ||
      (["request", "unavailable"].includes(event.type) && event.scope === "wallpaper") ||
      ["wallpaper-display", "wallpaper-panel", "wallpaper-apply-target"].includes(event.type)) {
      if (event.type === "host" && event.message.type === "wallpaper-state" &&
        getState().wallpaper.download?.error === "WALLPAPER_DOWNLOAD_QUOTA" &&
        previousWallpaper.download?.error !== "WALLPAPER_DOWNLOAD_QUOTA") {
        notices.dismiss(); modal.showQuota(getState().wallpaperAccount.status === "signed-in");
      }
      syncWallpaperStats();
      if (getState().view === "dynamicIsland") syncIslandControls(content, getState());
      if ((getState().view === "search" || getState().view === "home") &&
        (previousWallpaper.catalog !== getState().wallpaper.catalog ||
         previousWallpaper.library !== getState().wallpaper.library)) render();
      else syncWallpaperControls(content, getState(), wallpaperPreview.playing);
      const feedback = wallpaperNotice(getState());
      if (feedback && !["wallpaperLocal", "wallpaperOfficial", "wallpaperDetail"].includes(getState().view)) showNotice(feedback);
      updateVisibility();
      if (event.type === "host" && event.message.type === "wallpaper-state") continueWallpaperPreview();
      ensureWallpaperCatalog();
      return true;
    }
    return false;
  }

  function handleHostMessage(message) {
    if (message.type !== "wallpaper-engagement-notice") return false;
    if (message.error === "WALLPAPER_DOWNLOAD_STATS_QUOTA") {
      notices.dismiss();
      modal.showQuota(getState().wallpaperAccount.status === "signed-in");
    } else showNotice(wallpaperEngagementError(message.error));
    return true;
  }

  // Content click branches that belong to wallpaper controls. true = consumed.
  function handleContentClick(button) {
    if (button.dataset.wallpaperSelectTrigger) {
      const selectRoot = button.closest("[data-wallpaper-select]");
      const menu = selectRoot?.querySelector(".wallpaper-select-menu");
      const open = !!menu && !menu.hidden;
      closeWallpaperSelectMenus();
      if (menu) {
        menu.hidden = open;
        button.setAttribute("aria-expanded", String(!open));
      }
    } else if (button.dataset.wallpaperOption) {
      const selectRoot = button.closest("[data-wallpaper-select]");
      const select = selectRoot?.querySelector(".wallpaper-select-native");
      if (select && !select.disabled) {
        select.value = button.dataset.value;
        select.dispatchEvent(new Event("change", { bubbles: true }));
      }
      closeWallpaperSelectMenus();
    } else if (button.dataset.wallpaperPanel) {
      setWallpaperPanel(getState().wallpaperPanel === button.dataset.wallpaperPanel ? null : button.dataset.wallpaperPanel,
        { restoreFocus: true });
    } else if (button.dataset.wallpaperAction) {
      wallpaperAction(button);
    } else if (button.dataset.wallpaperPage !== undefined) {
      dispatch({ type: "wallpaper-page", page: Number(button.dataset.wallpaperPage) });
    } else if (button.dataset.wallpaperId && button.dataset.wallpaperSource) {
      apply({ type: "wallpaper-select", source: button.dataset.wallpaperSource, id: button.dataset.wallpaperId });
      dispatch({ type: "navigate", view: "wallpaperDetail" });
    } else return false;
    return true;
  }
  // The clear-search button also resets wallpaper list filters.
  function handleSearchClear() {
    if (["wallpaperLocal", "wallpaperOfficial"].includes(getState().view)) {
      dispatch({ type: "wallpaper-filter", query: "" });
      content.querySelector(".SearchInput")?.focus();
    }
  }
  function handleSubmit(query) {
    if (["wallpaperLocal", "wallpaperOfficial"].includes(getState().view)) {
      dispatch({ type: "wallpaper-filter", query });
      return true;
    }
    return false;
  }
  function handleChange(event) {
    if (event.target.id === "wallpaper-kind") {
      dispatch({ type: "wallpaper-filter", kind: event.target.value });
    }
    if (event.target.id === "wallpaper-page-jump") {
      const value = event.target.valueAsNumber;
      if (Number.isInteger(value)) dispatch({ type: "wallpaper-page", page: Math.min(Number(event.target.max), Math.max(1, value)) });
    }
  }
  // Capture-phase preview video failure handling (originally inline in app.js).
  function handleError(event) {
    if (event.target.matches?.(".wallpaper-preview-video")) {
      const lease = wallpaperPreviewLease, item = selectedWallpaper(getState());
      if (lease && item) {
        const media = item.libraryItem && !item.libraryItem.missing ? { ...item, url: item.libraryItem.url } : item;
        handleWallpaperPreviewFailure(lease, media, lease.assetSource || media.url,
          lease.mediaUrl || event.target.currentSrc || event.target.src);
      } else failWallpaperPreview(t("预览播放失败，请检查网络或媒体文件", "Preview playback failed. Check the network or media file."));
    }
  }
  // Keydown branch for the wallpaper detail panel menus and playlist hotkey capture.
  function handleKeydown(event) {
    if (event.key==="Enter" && !event.isComposing &&
        ["wallpaper-playlist-duration","wallpaper-playlist-name","wallpaper-playlist-hours","wallpaper-playlist-minutes"].includes(event.target?.id)) {
      event.preventDefault();
      content.querySelector('[data-wallpaper-action="playlistDialogConfirm"]')?.click();
      return;
    }
    if (event.target?.id === "wallpaper-playlist-keys") {
      if (event.key==="Backspace" || event.key==="Delete") {
        event.preventDefault();
        event.target.value="";
        event.target.dataset.keys="";
        return;
      }
      if (event.key === "Escape") {
        event.target.blur();
        return;
      }
      event.preventDefault();
      event.stopPropagation();
      const modifiers=[];
      if (event.ctrlKey) modifiers.push(17);
      if (event.altKey) modifiers.push(18);
      if (event.shiftKey) modifiers.push(16);
      if (event.metaKey) modifiers.push(91);
      let main=null;
      if (/^[a-zA-Z]$/.test(event.key)) main=event.key.toUpperCase().charCodeAt(0);
      else if (/^[0-9]$/.test(event.key)) main=event.key.charCodeAt(0);
      else if (/^F([1-9]|1[0-2])$/i.test(event.key)) main=111+Number(event.key.slice(1));
      if (main===null) return;
      const codes=[...new Set([...modifiers,main])].slice(0,4);
      event.target.value=hotkeyText(codes);
      event.target.dataset.keys=codes.join(",");
      return;
    }
    if (getState().wallpaperPlaylistDialog && event.key === "Escape") {
      event.preventDefault();
      dispatch({type:"wallpaper-playlist-dialog",dialog:null});
      return;
    }
    if (getState().view !== "wallpaperDetail" || !getState().wallpaperPanel) return;
    if (event.key === "Escape") {
      event.preventDefault();
      setWallpaperPanel(null, { restoreFocus: true });
    } else if (getState().wallpaperPanel === "targets" && ["ArrowDown", "ArrowUp", "Home", "End"].includes(event.key)) {
      const buttons = [...content.querySelectorAll("#wallpaper-target-menu button:not(:disabled)")];
      if (!buttons.length) return;
      event.preventDefault();
      const current = buttons.indexOf(document.activeElement);
      const index = event.key === "Home" ? 0 : event.key === "End" ? buttons.length - 1 :
        (current + (event.key === "ArrowDown" ? 1 : -1) + buttons.length) % buttons.length;
      buttons[index].focus();
    }
  }

  // Document-level listeners owned by the wallpaper domain (select menus and
  // panel dismiss). Returns an unmount function.
  function mountListeners() {
    let playlistDrag = null;
    const clearPlaylistDrag = () => {
      if (!playlistDrag) return;
      cancelAnimationFrame(playlistDrag.frame);
      playlistDrag.ghost?.remove();
      playlistDrag.source.classList.remove("dragging");
      content.querySelector(".playlist-drop-target")?.classList.remove("playlist-drop-target");
      document.body.classList.remove("playlist-dragging");
      const restore=playlistDrag.autoOpened;
      playlistDrag = null;
      if (restore && getState().view==="wallpaperLocal")
        dispatch({type:"wallpaper-playlist-panel",open:false});
    };
    const playlistDropTarget = (x,y) => {
      const under=doc.elementFromPoint(x,y);
      const strip=under?.closest("[data-playlist-strip]") ||
        (playlistDrag?.autoOpened && under?.closest(".playlist-bar")?.querySelector("[data-playlist-strip]"));
      if (!strip) return null;
      const rect=strip.getBoundingClientRect();
      const tiles=Array.from(strip.querySelectorAll("[data-playlist-item]"),item=>item.getBoundingClientRect());
      const before=tiles.findIndex(tile=>x<tile.left+tile.width/2);
      const gap=before<0?tiles.length:before;
      const position=gap<tiles.length?tiles[gap].left-4:(tiles.length?tiles.at(-1).right+4:rect.left+5);
      return {strip,gap,position:Math.max(rect.left+2,Math.min(rect.right-2,position)),rect};
    };
    const showDropTarget = () => {
      const drag=playlistDrag;
      if (!drag?.active) return;
      const drop=playlistDropTarget(drag.x,drag.y);
      const marked=content.querySelector(".playlist-drop-target");
      if (marked && marked!==drop?.strip) marked.classList.remove("playlist-drop-target");
      if (!drop) return;
      const {strip,position,rect}=drop;
      strip.classList.add("playlist-drop-target");
      strip.style.setProperty("--insertion",`${position-rect.left+strip.scrollLeft}px`);
      const speed=drag.x<rect.left+34?-7:drag.x>rect.right-34?7:0;
      const old=strip.scrollLeft;
      if (speed) strip.scrollLeft+=speed;
      if (strip.scrollLeft!==old) drag.frame=requestAnimationFrame(showDropTarget);
    };
    const performPlaylistDrop = (id,gap) => {
      const items=getState().wallpaper.playlist.items;
      const index=playlistDropIndex(items,id,gap);
      if (items.includes(id)) {
        if (index!==items.indexOf(id)) sendPlaylist("playlistMove",{id,index});
      } else if (items.length>=64) showNotice(t("播放列表最多 64 张壁纸","Up to 64 wallpapers per playlist."));
      else sendPlaylist("playlistInsert",{id,index});
    };
    const onPlaylistPointerDown = event => {
      if (event.button !== undefined && event.button !== 0) return;
      if (event.isPrimary===false || getState().view!=="wallpaperLocal" ||
          event.target.closest?.(".playlist-thumb-remove, .playlist-duration")) return;
      const thumb = event.target.closest?.("[data-playlist-item]");
      const card = thumb ? null : event.target.closest?.("[data-playlist-drag]");
      const source = thumb || card;
      if (!source) return;
      const id = (thumb ? thumb.dataset.playlistItem : card.dataset.playlistDrag) || "";
      if (!id) return;
      playlistDrag = {id, source, pointer:event.pointerId, x0:event.clientX, y0:event.clientY, active:false, ghost:null};
    };
    const onPlaylistPointerMove = event => {
      const drag = playlistDrag;
      if (!drag || event.pointerId!==drag.pointer) return;
      if (!drag.active) {
        if (Math.hypot(event.clientX - drag.x0, event.clientY - drag.y0) < 6) return;
        drag.active = true;
        if (drag.source.isConnected) drag.source.setPointerCapture?.(event.pointerId);
        drag.source.classList.add("dragging");
        document.body.classList.add("playlist-dragging");
        const ghost = document.createElement("div");
        ghost.className = "playlist-drag-ghost";
        const image = drag.source.querySelector?.("img");
        if (image) {
          const copy = image.cloneNode();
          copy.className = "playlist-drag-ghost-img";
          ghost.appendChild(copy);
        }
        const label = document.createElement("span");
        const item = getState().wallpaper.library.find(entry => entry.id === drag.id);
        label.textContent = item?.title || drag.id;
        ghost.appendChild(label);
        document.body.appendChild(ghost);
        drag.ghost = ghost;
        if (!getState().wallpaperPlaylistOpen) {
          drag.autoOpened=true;
          dispatch({type:"wallpaper-playlist-panel",open:true});
        }
      }
      event.preventDefault();
      drag.ghost.style.left = `${event.clientX + 14}px`;
      drag.ghost.style.top = `${event.clientY + 14}px`;
      drag.x=event.clientX;
      drag.y=event.clientY;
      cancelAnimationFrame(drag.frame);
      showDropTarget();
    };
    const onPlaylistPointerUp = event => {
      const drag = playlistDrag;
      if (!drag || event.pointerId!==drag.pointer) return;
      if (drag.active) {
        const drop=playlistDropTarget(event.clientX,event.clientY);
        if (drop) performPlaylistDrop(drag.id,drop.gap);
        const suppress = e => { e.stopPropagation(); e.preventDefault(); };
        window.addEventListener("click", suppress, true);
        setTimeout(() => window.removeEventListener("click", suppress, true), 50);
      }
      clearPlaylistDrag();
    };
    const onSelectOutside = event => {
      if (!event.target.closest("[data-wallpaper-select]")) closeWallpaperSelectMenus();
    };
    const onPanelOutside = event => {
      const panel = getState().wallpaperPanel;
      if (!panel || getState().view !== "wallpaperDetail" ||
        event.target.closest("[data-wallpaper-panel], [data-wallpaper-overlay]")) return;
      setWallpaperPanel(null, { restoreFocus: true });
    };
    const onError = event => handleError(event);
    const onWallpaperContextMenu = event => {
      if (event.target.closest?.("img") || event.target.closest?.(".wallpaper-card, .playlist-bar"))
        event.preventDefault();
    };
    doc.addEventListener("click", onSelectOutside);
    doc.addEventListener("click", onPanelOutside);
    content.addEventListener("error", onError, true);
    content.addEventListener("contextmenu", onWallpaperContextMenu);
    const onConfigInput=event=>{
      if(event.target.closest?.(".playlist-config"))updatePlaylistConfig();
    };
    content.addEventListener("input",onConfigInput);
    content.addEventListener("pointerdown", onPlaylistPointerDown);
    window.addEventListener("pointermove", onPlaylistPointerMove);
    window.addEventListener("pointerup", onPlaylistPointerUp);
    window.addEventListener("pointercancel", clearPlaylistDrag);
    window.addEventListener("blur",clearPlaylistDrag);
    return () => {
      doc.removeEventListener("click", onSelectOutside);
      doc.removeEventListener("click", onPanelOutside);
      content.removeEventListener("error", onError, true);
      content.removeEventListener("contextmenu", onWallpaperContextMenu);
      content.removeEventListener("input",onConfigInput);
      content.removeEventListener("pointerdown", onPlaylistPointerDown);
      window.removeEventListener("pointermove", onPlaylistPointerMove);
      window.removeEventListener("pointerup", onPlaylistPointerUp);
      window.removeEventListener("pointercancel", clearPlaylistDrag);
      window.removeEventListener("blur",clearPlaylistDrag);
      clearPlaylistDrag();
    };
  }

  function dispose() {
    clearTimeout(countdownTimer);
    // Original beforeunload wallpaper lines, kept in their original order.
    wallpaperPreloader.dispose(); rememberedHomeView = null;
    wallpaperPreviewIntent = null;
    unmountWallpaperImages();
    unmountWallpaperDrop();
    stopWallpaperPreview();
    if (wallpaperStatsId) {
      wallpaperStatsId = "";
      bridge.wallpaper("endStats");
    }
  }

  return {
    syncControls: nextState => syncWallpaperControls(content, nextState, wallpaperPreview.playing),
    releaseHiddenPageResources,
    stopWallpaperPreview,
    continueWallpaperPreview,
    ensureWallpaperCatalog,
    syncWallpaperStats,
    preloadWallpaperAssets,
    updateVisibilityStart,
    updateVisibilityEnd,
    renderPrelude,
    captureHomeView,
    rememberedHome,
    setRememberedHome,
    restoreScroll,
    captureScroll,
    dispatchPrelude,
    handleEngagementEvent,
    handleEvent,
    handleHostMessage,
    handleContentClick,
    handleSearchClear,
    handleSubmit,
    handleChange,
    handleKeydown,
    mountListeners,
    dispose,
  };
}
