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
    if (!["home", "wallpaperOfficial", "wallpaperDetail", "search", "music"].includes(getState().view) || getState().wallpaperCatalogRequested ||
      ["loading", "saving", "unavailable"].includes(getState().wallpaperStatus) || getState().wallpaper.catalogStatus === "loading") return;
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
  function wallpaperAction(button) {
    const action = button.dataset.wallpaperAction;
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
  // updateVisibility helpers: app.js's shared updateVisibility calls these in
  // the original line order (start → clock/carousel/suspended → end). End
  // recomputes the preview inputs (originally computed mid-function); nothing
  // between the two positions reads them, so the merge is behavior-neutral.
  function updateVisibilityStart(visible) {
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
  // Keydown branch for the wallpaper detail panel menus.
  function handleKeydown(event) {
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
    doc.addEventListener("click", onSelectOutside);
    doc.addEventListener("click", onPanelOutside);
    content.addEventListener("error", onError, true);
    return () => {
      doc.removeEventListener("click", onSelectOutside);
      doc.removeEventListener("click", onPanelOutside);
      content.removeEventListener("error", onError, true);
    };
  }

  function dispose() {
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
