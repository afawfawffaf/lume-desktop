import {mountMusicVisualizer, MUSIC_VISUALIZERS} from './music-visualizer.js';
import {mountMusicEffects} from './music-effects.js';
import {createMusicFontAssets, createMusicFontGate} from './music-font-assets.js';
import {musicPreferenceSnapshot, DEFAULT_MUSIC_PREFERENCES} from './music-preference-values.js';
import {mountMusicCardMenu} from './music-page-menu.js';
import {mountMusicBackground} from './music-background-view.js';
import {mountMusicMv} from './music-mv.js';
import {createMusicBackground,createMusicBackgroundCatalogQuery} from './music-background.js';
import {createMusicWallpaperGallery} from './music-wallpaper-gallery.js';
import {mountBilibiliAccountDialog} from './bilibili-account.js';
import {DEFAULT_BILIBILI_ACCOUNT,snapshot as bilibiliSnapshot,receive as receiveBilibiliAccount} from './bilibili-account-protocol.js';

// The desktop card is a second, independent view of the same native playback.
// It never owns state: every frame it shows is a message from the shell. The
// card is a lyric surface only -- the same stage the immersive player draws, on
// a transparent glass pane, with controls in the context menu.
const webview = globalThis.chrome?.webview;
const root = document.getElementById('music-page');

const state = {
  snapshot: null,
  lyrics: [],
  preferences: musicPreferenceSnapshot(undefined, DEFAULT_MUSIC_PREFERENCES),
  // The revision the preferences were last confirmed at; a save quotes it so a
  // concurrent edit from the main window is rejected instead of overwritten.
  preferenceRevision: 0,
  backgroundRevision: 0,
  // The card draws the same background media the main window selected.
  background: null,
  fullscreen: false,
  receivedAt: performance.now(),
  material: 'fallback',
  // The MV layer is off until the shell's first state frame says otherwise: the
  // shell owns the preference, and drawing before it arrives would flash a video
  // the user turned off.
  mv: null,
  // B站账号：cookie 在壳层，卡片只有登录态和画质上限。
  bilibili: {...DEFAULT_BILIBILI_ACCOUNT},
};
let preferenceRequest = 0;
let saveTimer = null;
let backgroundRenderer = null;
let backgroundCanvas = null;
let mvRenderer = null;
let bilibiliDialog = null;

const send = message => {
  try {
    webview?.postMessage(message);
  } catch {}
};
const backgroundSubscribers=new Set();
const backgroundBridge={
  subscribe(listener){backgroundSubscribers.add(listener);return ()=>backgroundSubscribers.delete(listener);},
  musicBackground(action,fields){send({version:1,scope:'music-background',action,...fields});return !!webview;},
};
const backgroundControls=createMusicBackground({send:backgroundBridge.musicBackground});
const backgroundGallery=createMusicWallpaperGallery({document,
  query:createMusicBackgroundCatalogQuery(backgroundBridge),
  onSelect:id=>backgroundControls.select(id),
});

const windowAction = (action, edge) => {
  if (!action) return;
  send(edge ? {version: 1, type: 'music-page-window', action, edge} : {version: 1, type: 'music-page-window', action});
};

// No chrome at all: the card is a lyric picture, and everything it can do is in
// the right-click menu. That keeps the artwork clean and removes every control
// the stage could steal a gesture from.
root.innerHTML = `
  <div class="MusicPageEffects" data-music-page-effects aria-hidden="true"></div>
  <div class="MusicPageStage" data-music-page-stage aria-label="歌词"></div>`;

const stage = root.querySelector('[data-music-page-stage]');
const effectHost = root.querySelector('[data-music-page-effects]');

const fontAssets = createMusicFontAssets();
const ensureFont = (document, family, options) => fontAssets.ensureFont(document, family, options);
const gate = createMusicFontGate(document, {ensureFont, onReady: () => draw(true)});

const visualizer = mountMusicVisualizer(stage, {ensureFont, onError: () => {}});
const effects = mountMusicEffects(effectHost, {onError: () => {}});

// The card runs its own clock between messages so the stage advances at the
// same cadence as the audio, exactly like the main window's stage does.
function projectedTime() {
  const snapshot = state.snapshot;
  if (!snapshot) return 0;
  const base = snapshot.timeline?.position || 0;
  const playing = snapshot.playing === true;
  const elapsedSeconds = playing ? Math.max(0, (performance.now() - state.receivedAt) / 1000) : 0;
  const total = Math.min(snapshot.timeline?.duration || 86400, base + Math.min(elapsedSeconds, 1));
  return Number.isFinite(total) ? total : 0;
}

// No page-driven frame loop: mountMusicVisualizer already runs its own clock
// and re-projects between native updates. Adding a second requestAnimationFrame
// loop made every frame arrive with syncClock set, which reset the stage's clock
// and made each lyric word flash instead of scrolling.
function draw(syncClock = false) {
  const snapshot = state.snapshot;
  if (!snapshot) return;
  // musicPreferenceSnapshot() already returns the bare validated record, so
  // effectMode and animationIntensity are read straight off it.
  const preferences = state.preferences;
  const visible = document.visibilityState !== 'hidden';
  const current = snapshot.current;
  const next = {
    current,
    lines: state.lyrics,
    currentTime: projectedTime(),
    duration: snapshot.timeline?.duration || 0,
    playing: snapshot.playing === true,
    visible,
    analysis: snapshot.analysis || null,
    backgroundScene: backgroundRenderer?.getScene?.() || null,
    externalBackground: !state.fullscreen && Boolean(state.background?.url),
    desktopSurface: true,
    // The font gate resolves the family and returns the record the stage draws
    // with; every other field is carried through unchanged.
    preferences: gate.preferences(preferences, {visible: true}),
  };
  // A new snapshot resets the clock; lyric and preference updates must not.
  // 关掉歌词样式时整层隐藏：MV 铺满背景下只剩画面，不再有两套歌词叠着。
  root.classList.toggle('is-lyrics-hidden', preferences.lyricsVisible === false);
  visualizer.update(next, preferences.mode, {syncClock});
  // The MV follows the audio position with the user's offset applied. This is
  // the same projected clock the lyrics use, so picture and words stay aligned.
  mvRenderer?.sync?.(next.currentTime, next.playing, state.mv?.offset || 0);
  effects.update({
    mode: preferences.effectMode || 'none',
    visualizer: preferences.mode,
    // 本 fork：MV 铺满背景时特效会让位，否则雨窗会把 MV 整块盖住。
    visible: visible && !(state.mv?.enabled && state.mv?.status === 'ready' && state.mv?.url && state.mv?.mode !== 'window'),
    // The rain-window effect paints through the background scene, exactly as
    // the main window's stage does; without it that effect has nothing to draw.
    scene: backgroundRenderer?.getScene?.() || null,
    current,
  });
}

// No transport controls and no close button: the card is a lyric surface, and
// everything it can do lives in the right-click menu below.

// The card body is a drag surface and the outer band is a resize surface. The
// stage above it is pointer-transparent (its iframe would otherwise swallow
// every press), so these pointers actually reach the page. A double-click on the
// body closes the card, exactly like the widget's own double-click opens it.
const DOUBLE_CLICK_MS = 260;
const DRAG_ARM_MS = 220;
const EDGE_BAND = 8;
let dragTimer = null;
let pressTimer = null;
let pressAt = null;
let pressOrigin = null;

// Returns the native resize edge under the pointer, or '' for the card body.
function edgeAt(x, y) {
  const box = root.getBoundingClientRect();
  const left = x - box.left <= EDGE_BAND;
  const right = box.right - x <= EDGE_BAND;
  const top = y - box.top <= EDGE_BAND;
  const bottom = box.bottom - y <= EDGE_BAND;
  if (top && left) return 'nw';
  if (top && right) return 'ne';
  if (bottom && left) return 'sw';
  if (bottom && right) return 'se';
  if (left) return 'w';
  if (right) return 'e';
  if (top) return 'n';
  if (bottom) return 's';
  return '';
}

// The cursor is the only affordance the card has left, so the band has to say
// what it does before the user commits to the drag.
const CURSORS = {
  nw: 'nwse-resize', se: 'nwse-resize', ne: 'nesw-resize', sw: 'nesw-resize',
  n: 'ns-resize', s: 'ns-resize', e: 'ew-resize', w: 'ew-resize', '': 'grab',
};
root.addEventListener('pointermove', event => {
  if(state.fullscreen){root.style.cursor='default';return;}
  const edge = edgeAt(event.clientX, event.clientY);
  const cursor = CURSORS[edge] || 'grab';
  // grab while idle, grabbing while a native move is in flight.
  if (root.style.cursor !== cursor) root.style.cursor = cursor;
});

const cancelPress = () => {
  if (pressTimer !== null) clearTimeout(pressTimer);
  pressTimer = null;
  pressAt = null;
  pressOrigin = null;
};

root.addEventListener('pointerdown', event => {
  if(state.fullscreen)return;
  if (event.button !== 0 || event.target.closest('button, input')) return;
  // An edge press is a resize, never a move and never a double-click.
  const edge = edgeAt(event.clientX, event.clientY);
  if (edge) {
    cancelPress();
    if (dragTimer !== null) clearTimeout(dragTimer);
    dragTimer = null;
    windowAction('resize', edge);
    return;
  }
  const now = performance.now();
  const point = {x: event.clientX, y: event.clientY};
  const near = pressOrigin && Math.abs(point.x - pressOrigin.x) <= 8 && Math.abs(point.y - pressOrigin.y) <= 8;
  if (pressAt !== null && now - pressAt <= DOUBLE_CLICK_MS && near) {
    // Second press of a double-click: put the card away instead of dragging.
    cancelPress();
    if (dragTimer !== null) clearTimeout(dragTimer);
    dragTimer = null;
    windowAction('close');
    return;
  }
  cancelPress();
  pressAt = now;
  pressOrigin = point;
  pressTimer = setTimeout(() => {
    pressTimer = null;
  }, DOUBLE_CLICK_MS);
  if (dragTimer !== null) clearTimeout(dragTimer);
  dragTimer = setTimeout(() => {
    dragTimer = null;
    // Still the same press: hand it to the native move loop.
    if (pressAt !== null) windowAction('drag');
  }, DRAG_ARM_MS);
});

for (const name of ['pointerup', 'pointercancel']) {
  root.addEventListener(name, () => {
    if (dragTimer !== null) clearTimeout(dragTimer);
    dragTimer = null;
  });
}

// Everything the card can change lives here. The menu only reports the choice;
// the shell owns persistence, because the same preferences are shared with the
// main window and must keep one revision.
// The card draws the same background media the main window selected. It is a
// plain draw behind the stage: the compositor owns decoding, scaling and video,
// so the card never re-implements any of it and a clear background is simply a
// removed canvas.
//
// No selection means a transparent window onto the real desktop; never inject
// the player's default wallpaper in this surface.
function drawBackground() {
  const media = state.fullscreen ? null : state.background;
  if (!media?.url) {
    backgroundRenderer?.dispose?.();
    backgroundRenderer = null;
    backgroundCanvas?.remove();
    backgroundCanvas = null;
    // Nothing behind the lyrics: the faint tint is what keeps them readable.
    root.classList.remove('has-background');
    return;
  }
  if (!backgroundCanvas) {
    backgroundCanvas = document.createElement('canvas');
    backgroundCanvas.className = 'MusicPageBackdrop';
    backgroundCanvas.setAttribute('aria-hidden', 'true');
    root.prepend(backgroundCanvas);
  }
  // The stylesheet keys the tint off this: a card showing media lets it through
  // instead of laying a panel over it.
  root.classList.toggle('has-background', Boolean(media?.url));
  const visible = document.visibilityState !== 'hidden';
  if (!backgroundRenderer) {
    backgroundRenderer = mountMusicBackground(backgroundCanvas, {
      media: media || null, visible, onReady: () => draw(false), onError: () => {},
    });
  } else {
    backgroundRenderer.update({media: media || null, visible});
  }
}

// The MV layer draws independently of the background: the two never share a
// canvas, so turning the MV on never disturbs the user's own background media.
function drawMv() {
  const mv = state.mv;
  if (!mv?.enabled) {
    mvRenderer?.dispose?.();
    mvRenderer = null;
    return;
  }
  if (!mvRenderer) mvRenderer = mountMusicMv(root, {onError: () => {}});
  mvRenderer.update(mv);
}

// Two-step picker. First the user types a query; the shell answers with the top
// few hits and the same dialog becomes a list with cover, title and play count.
// The user picks one, and only then is that exact video resolved.
let mvQueryDialog = null;
// Bumped by the shell whenever the candidate list changes, so a repaint happens
// once per new search rather than on every state tick.
let lastChoicesRevision = 0;
function closeMvQueryDialog() {
  mvQueryDialog?.remove();
  mvQueryDialog = null;
}
function openMvQueryDialog() {
  // Search is allowed while MV is off: the point of searching is often to pick
  // a specific video first, then have MV on. Choosing a result turns it on.
  if (mvQueryDialog) return;
  const dialog = document.createElement('dialog');
  mvQueryDialog = dialog;
  dialog.className = 'MusicCardDialog';
  dialog.setAttribute('aria-label', '搜索指定 MV');
  const close = () => closeMvQueryDialog();
  dialog.addEventListener('click', event => {
    // Backdrop clicks dismiss: the dialog has no chrome to close it otherwise.
    if (event.target === dialog) close();
  });
  dialog.addEventListener('cancel', event => { event.preventDefault(); close(); });
  document.body.append(dialog);
  renderQueryStep(dialog, close);
}

function renderQueryStep(dialog, close) {
  dialog.innerHTML = `
    <form method="dialog">
      <h2>搜索指定 MV</h2>
      <label>关键词
        <input type="text" maxlength="256" autocomplete="off" placeholder="输入歌名，例如 晴天">
      </label>
      <p class="MusicCardDialogHint">会列出 B站搜索的前三个结果，由你挑选。</p>
      <div class="MusicCardDialogActions">
        <button type="button" data-mv-query-cancel>取消</button>
        <button type="submit" data-mv-query-search disabled>搜索</button>
      </div>
    </form>`;
  const field = dialog.querySelector('input');
  const submit = dialog.querySelector('[data-mv-query-search]');
  field.value = state.mv?.pinKind === 'query' ? (state.mv.pinQuery || '') : '';
  submit.disabled = !field.value.trim();
  field.addEventListener('input', () => { submit.disabled = !field.value.trim(); });
  dialog.querySelector('[data-mv-query-cancel]').addEventListener('click', close);
  dialog.querySelector('form').addEventListener('submit', event => {
    event.preventDefault();
    const query = field.value.trim();
    if (!query) return;
    // The dialog stays open and turns into the result list; closing it here would
    // leave the user with nothing to click while the search runs.
    state.mv = {...(state.mv || {}), pinQuery: query};
    send({version: 1, type: 'music-mv', action: 'searchCandidates', value: query});
    renderCandidatesStep(dialog, close, []);
  });
  dialog.showModal();
  field.focus();
  field.select();
}

function renderCandidatesStep(dialog, close, choices) {
  const formatting = new Intl.NumberFormat();
  // Search results carry protocol-relative cover URLs ("//i2.hdslb.com/...").
  // The page runs on https, so they need an explicit scheme before use.
  const coverUrl = value => {
    const text = typeof value === 'string' ? value.trim() : '';
    if (text.startsWith('//')) return 'https:' + text;
    return /^https:\/\/[a-z0-9.-]*hdslb\.com\//i.test(text) ? text : '';
  };
  const rows = choices.map(choice => {
    const cover = coverUrl(choice.cover);
    return `
    <button type="button" class="MusicCardChoice" data-mv-choice="${escapeAttr(choice.bvid)}">
      ${cover ? `<img src="${escapeAttr(cover)}" alt="" loading="lazy">` : '<span class="MusicCardChoiceCover"></span>'}
      <span class="MusicCardChoiceBody">
        <span class="MusicCardChoiceTitle">${escapeHtml(choice.title)}</span>
        <span class="MusicCardChoiceMeta">${escapeHtml(choice.author)}${choice.plays ? ' · ' + formatting.format(choice.plays) + ' 播放' : ''}</span>
      </span>
    </button>`;
  }).join('');
  dialog.innerHTML = `
    <h2>选择 MV</h2>
    ${choices.length ? `<div class="MusicCardChoices">${rows}</div>`
      : '<p class="MusicCardDialogHint MusicCardChoiceWaiting">正在搜索…</p>'}
    <div class="MusicCardDialogActions">
      <button type="button" data-mv-query-back>重新搜索</button>
      <button type="button" data-mv-query-cancel>取消</button>
    </div>`;
  dialog.querySelector('[data-mv-query-cancel]').addEventListener('click', close);
  dialog.querySelector('[data-mv-query-back]').addEventListener('click', () => {
    send({version: 1, type: 'music-mv', action: 'clearCandidates'});
    renderQueryStep(dialog, close);
  });
  for (const button of dialog.querySelectorAll('[data-mv-choice]')) {
    button.addEventListener('click', () => {
      const bvid = button.dataset.mvChoice;
      // 选定即播放：搜索阶段不动 MV 开关（否则挑片前就会放出别的视频），
      // 但选定了这一个就代表用户要看它。开启由壳层在 PinCandidate 里一并完成，
      // 这里不再单发 setEnabled——两次命令之间 pump 周期会抢先拿当前歌曲解析，
      // 把这份选择作废成自动匹配的那个。
      state.mv = {...(state.mv || {}), pinKind: 'query', enabled: true};
      send({version: 1, type: 'music-mv', action: 'pinCandidate', value: bvid});
      menu.setMv(state.mv);
      drawMv();
      close();
    });
  }
}

const escapeHtml = value => String(value).replace(/[&<>"']/g, ch => (
  {'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'}[ch]));
const escapeAttr = escapeHtml;

// B站登录面板。cookie 在壳层，卡片只发命令、画状态。
function openBilibiliDialog() {
  if (!bilibiliDialog) {
    bilibiliDialog = mountBilibiliAccountDialog(document.body, {
      send: (action, fields) => send({version: 1, scope: 'bilibili-account', action, ...fields}),
      onQuality: value => { state.bilibili = {...state.bilibili, qualityCap: value}; },
    });
  }
  bilibiliDialog.update(state.bilibili);
  bilibiliDialog.open();
}
function closeBilibiliDialog() {
  bilibiliDialog?.close();
}

// The shell pushes a new candidate list while the dialog is open; repaint it.
function refreshCandidates(choices) {
  if (!mvQueryDialog) return;
  const close = () => closeMvQueryDialog();
  if (!mvQueryDialog.querySelector('[data-mv-choice]') &&
      !mvQueryDialog.querySelector('.MusicCardChoiceWaiting')) return;
  renderCandidatesStep(mvQueryDialog, close, choices);
}

const menu = mountMusicCardMenu(root, {
  onMv(action) {
    if (action === 'toggle') {
      const next = !state.mv?.enabled;
      // Optimistic: the shell's next frame carries the authority.
      state.mv = {...(state.mv || {}), enabled: next};
      menu.setMv(state.mv);
      send({version: 1, type: 'music-mv', action: 'setEnabled', value: next});
      drawMv();
    } else if (action === 'mode-background' || action === 'mode-window') {
      const mode = action === 'mode-background' ? 'background' : 'window';
      state.mv = {...(state.mv || {}), enabled: true, mode};
      menu.setMv(state.mv);
      send({version: 1, type: 'music-mv', action: 'setMode', value: mode});
      drawMv();
    } else if (action === 'pin' || action === 'unpin') {
      // Pinning freezes whatever is showing so it survives track changes.
      state.mv = {...(state.mv || {}), pinsCurrent: action === 'pin'};
      menu.setMv(state.mv);
      send({version: 1, type: 'music-mv', action});
      drawMv();
    } else if (action === 'auto') {
      state.mv = {...(state.mv || {}), manualMv: false};
      menu.setMv(state.mv);
      send({version: 1, type: 'music-mv', action: 'clearManual'});
    } else if (action === 'pin-query') {
      // WebView2 suppresses script dialogs, so window.prompt returns null and
      // never shows a box. The search field has to live in the page.
      openMvQueryDialog();
    } else if (action === 'float-on' || action === 'float-off') {
      // The detached window is owned by the shell; this only states the intent.
      send({version: 1, type: 'music-mv', action: action === 'float-on' ? 'floatOn' : 'floatOff'});
    } else if (action === 'bilibili') {
      openBilibiliDialog();
    }
  },
  onMvOffset(offset) {
    state.mv = {...(state.mv || {}), offset};
    send({version: 1, type: 'music-mv', action: 'setOffset', value: offset});
  },
  onBilibili() { openBilibiliDialog(); },
  // 本 fork：隐藏/恢复整个歌词样式层。目的不是藏字，而是让铺满的 MV 独占画面。
  onLyricsVisible(show) {
    const patch = {lyricsVisible: show};
    state.preferences = musicPreferenceSnapshot(state.preferences, {...state.preferences, ...patch});
    menu.setPreferences(state.preferences);
    draw(false);
    schedulePreferenceSave();
  },
  onPick(patch) {
    // The card applies the change immediately so the stage reacts while the
    // shell writes it; the next preferences frame confirms or corrects it.
    state.preferences = musicPreferenceSnapshot(state.preferences, {...state.preferences, ...patch});
    // The background canvas exists only when media or the rain effect needs it,
    // so a change to the effect has to re-evaluate it before the next draw.
    drawBackground();
    draw(false);
    // A colour drag fires continuously; only the last value of a burst is saved.
    schedulePreferenceSave();
  },
  onBackground(action) {
    if(action==='local')backgroundGallery.open();
    else if(action==='choose')backgroundControls.choose();
    else if(action==='clear')backgroundControls.clear();
  },
  onCommand(name) {
    if (name === 'close') windowAction('close');
    else if (name === 'desktop-fullscreen' || name === 'restore-card') windowAction(name);
    else if (name === 'settings') send({version: 1, type: 'music-page-window', action: 'settings'});
  },
});

function savePreferences() {
  if (!Number.isSafeInteger(state.preferenceRevision) || state.preferenceRevision < 0) return;
  send({
    version: 1, scope: 'music-preferences', action: 'apply',
    request: ++preferenceRequest, revision: state.preferenceRevision, preferences: state.preferences,
  });
}

function schedulePreferenceSave() {
  if (saveTimer !== null) clearTimeout(saveTimer);
  saveTimer = setTimeout(() => {
    saveTimer = null;
    savePreferences();
  }, 160);
}

function applyState(message) {
  if (!message || message.version !== 1) return;
  backgroundSubscribers.forEach(listener=>listener(message));
  if (message.type === 'music-page-window-state') {
    if(typeof message.fullscreen!=='boolean')return;
    state.fullscreen=message.fullscreen;
    root.classList.toggle('is-desktop-fullscreen',state.fullscreen);
    root.style.cursor=state.fullscreen?'default':'grab';
    menu.setFullscreen(state.fullscreen);
    drawBackground();draw(false);
  } else if (message.type === 'music-state') {
    state.snapshot = message;
    state.receivedAt = performance.now();
    draw(true);
  } else if (message.type === 'music-lyrics') {
    // Lyrics are per track; a message for another track than the one on screen
    // is stale and must not replace the stage.
    if (!state.snapshot || message.trackId !== state.snapshot.current?.id) return;
    state.lyrics = Array.isArray(message.lines) ? message.lines : [];
    draw(false);
  } else if (message.type === 'music-preferences-state') {
    if (!Number.isSafeInteger(message.revision)) return;
    state.preferenceRevision = message.revision;
    // A rejected save leaves the previous preferences in place; the next frame
    // carries the authority, so the stage never keeps an unsaved change.
    state.preferences = musicPreferenceSnapshot(state.preferences, message.preferences);
    menu.setPreferences(state.preferences);
    drawBackground();
    draw(false);
  } else if (message.type === 'music-background-state') {
    backgroundControls.receive(message);
    if (!Number.isSafeInteger(message.revision)) return;
    state.backgroundRevision = message.revision;
    state.background = message.media || null;
    menu.setBackground(state.background);
    drawBackground();
    draw(false);
  } else if (message.type === 'music-mv-state') {
    if (typeof message.enabled !== 'boolean') return;
    state.mv = {
      enabled: message.enabled,
      status: typeof message.status === 'string' ? message.status : 'idle',
      // Why a resolve failed, so the row can say it instead of staying blank.
      detail: typeof message.detail === 'string' ? message.detail : '',
      mode: message.mode === 'window' ? 'window' : 'background',
      url: typeof message.url === 'string' ? message.url : '',
      bvid: typeof message.bvid === 'string' ? message.bvid : '',
      title: typeof message.title === 'string' ? message.title : '',
      author: typeof message.author === 'string' ? message.author : '',
      offset: Number.isFinite(message.offset) ? message.offset : 0,
      // Independent-background state: a pin keeps its video across track changes.
      pinsCurrent: message.pinsCurrent === true,
      manualMv: message.manualMv === true,
      pinKind: typeof message.pinKind === 'string' ? message.pinKind : '',
      pinQuery: typeof message.pinQuery === 'string' ? message.pinQuery : '',
      floating: message.floating === true,
      choices: Array.isArray(message.choices) ? message.choices : [],
      choicesRevision: Number.isSafeInteger(message.choicesRevision) ? message.choicesRevision : 0,
    };
    menu.setMv(state.mv);
    // The picker repaints when the list itself changed, not on every tick.
    if (state.mv.choicesRevision !== lastChoicesRevision) {
      lastChoicesRevision = state.mv.choicesRevision;
      refreshCandidates(state.mv.choices);
    }
    drawMv();
    draw(false);
  } else if (message.type === 'bilibili-account-state') {
    if (!receiveBilibiliAccount(message)) return;
    state.bilibili = bilibiliSnapshot();
    bilibiliDialog?.update(state.bilibili);
    menu.setBilibili(state.bilibili);
  } else if (message.type === 'music-page-material') {
    state.material = message.status || 'fallback';
    root.dataset.musicPageMaterial = state.material;
  }
}

webview?.addEventListener?.('message', event => {
  try {
    applyState(typeof event.data === 'string' ? JSON.parse(event.data) : event.data);
  } catch {}
});

document.addEventListener('visibilitychange', () => draw(false));
document.addEventListener('keydown',event=>{
  if(event.key==='Escape'&&state.fullscreen&&!menu.open&&!document.querySelector('dialog[open]')){
    event.preventDefault();windowAction('restore-card');
  }
});

// Ask once for the current frame; the shell answers with a snapshot, lyrics and
// the saved preferences at the same revision as the main window.
send({version: 1, scope: 'music', action: 'snapshot'});
send({version: 1, scope: 'music-preferences', action: 'snapshot'});
backgroundControls.load();
send({version: 1, type: 'music-page-window', action: 'ready'});
