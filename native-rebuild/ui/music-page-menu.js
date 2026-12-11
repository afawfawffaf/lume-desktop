import {MUSIC_VISUALIZERS} from './music-visualizer.js';
import {DEFAULT_BILIBILI_ACCOUNT, rowLabel as bilibiliRowLabel} from './bilibili-account-protocol.js';

// The card has no close button and no visible chrome: everything it can do lives
// in one right-click menu. The menu only reports the user's choice; the owner
// decides how to persist it.
//
// Every section expands inline rather than flying out beside its row: the panel
// is a single scroll container, so a long list scrolls instead of being clipped
// by the card edge or by the menu's own overflow.
const STYLES = MUSIC_VISUALIZERS;
const EFFECTS = [['none', '关闭'], ['rain-window', '雨窗'], ['snow', '雪天'], ['star-river', '星河']];
const FONTS = [
  ['', '默认'],
  ['KaiTi', '楷体'],
  ['SimSun', '宋体'],
  ['Microsoft YaHei', '雅黑'],
];
const INTENSITY = [['calm', '平静'], ['normal', '标准'], ['chaotic', '强烈']];
// The lyric colours the visualizers actually read. Both are plain hex, so a
// native colour input can drive them without a picker surface of our own.
const COLORS = [
  ['lyricsFontColor', '歌词颜色'],
  ['lyricsKaraokeFillColor', '填充颜色'],
  ['sonnetColors.lyricsFontColor', '字样颜色'],
  ['sonnetColors.karaokeFillColor', '字样填充'],
  ['sonnetColors.glowColor', '光晕颜色'],
];

const escape = value => String(value).replace(/[&<>"']/g, ch => (
  {'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'}[ch]
));

const read = (value, path) => path.split('.').reduce((current, key) => current?.[key], value);
const HEX = /^#[0-9a-f]{6}$/i;

// Why a resolve failed, in the same words the settings panel uses. Without this
// a failure only showed "无结果", which is indistinguishable from "this video
// does not exist" -- the user could not tell a rate limit from a dead link.
const mvFailureText = detail => {
  const code = String(detail || '');
  if (code === 'too-large' || code === 'cdn-too-large') return '这个 MV 文件太大，超出可播放范围';
  if (code === 'expired' || code === 'cdn-expired') return 'B站链接已过期，换一首歌重试';
  if (code === 'unreachable' || code.startsWith('cdn-')) return '连不上 B站视频服务器，检查网络或代理';
  if (code === 'playurl-no-video') return '这个 MV 没有可用的视频轨';
  if (code === 'view-no-cid') return '这个 MV 读不到播放信息';
  if (code === 'no-candidate' || code === 'list-empty') return '没搜到合适的 MV';
  if (code === 'search' || code.startsWith('search-')) return 'B站搜索失败，稍后重试';
  if (code === 'cooling') return '请求太频繁，稍等一会儿';
  if (code === 'no-media-server') return '播放服务没起来，重开 Lume 试试';
  return code ? '这个 MV 放不了' : '';
};

// Trailing chevron for an expandable row: the row keeps its current value as
// quiet text, and the chevron is what marks it as opening a list.
const CHEVRON = '<svg class="MusicCardMenuChevron" viewBox="0 0 12 12" aria-hidden="true" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round"><path d="m4.5 2.5 3.5 3.5-3.5 3.5"/></svg>';

// Alignment readout: signed, one decimal, zero shown plainly. The button carries
// its own step so a 20s correction is four clicks, not twenty.
const MV_OFFSET_MAX = 60;
const columnOffsetLabel = value => {
  const seconds = Number.isFinite(value) ? value : 0;
  if (Math.abs(seconds) < 0.05) return '0.0s';
  return `${seconds > 0 ? '+' : ''}${seconds.toFixed(1)}s`;
};

// One collapsible section: a header button and the list it reveals.
function section(id, label, options, value) {
  const current = options.find(([key]) => key === value)?.[1] || options[0][1];
  return `<button class="MusicCardMenuRow" type="button" data-music-card-menu-toggle="${id}"
      aria-expanded="false" aria-controls="music-card-menu-${id}">
      <span class="MusicCardMenuLabel">${escape(label)}</span>
      <span class="MusicCardMenuValue">${escape(current)}</span>
      ${CHEVRON}
    </button>
    <div class="MusicCardMenuList" id="music-card-menu-${id}" role="menu" hidden>
      ${options.map(([key, text]) => `<button type="button" role="menuitemradio"
        aria-checked="${key === value}" data-music-card-menu-pick="${id}" data-music-card-menu-value="${escape(key)}"
        >${escape(text)}</button>`).join('')}
    </div>`;
}

function colors(preferences) {
  return COLORS.map(([path, label]) => {
    const value = read(preferences, path);
    return `<label class="MusicCardMenuColor">
      <span>${escape(label)}</span>
      <input type="color" value="${HEX.test(value || '') ? value : '#ffffff'}"
        data-music-card-menu-color="${path}" aria-label="${escape(label)}">
    </label>`;
  }).join('');
}

export function mountMusicCardMenu(host, {onPick, onClose, onCommand, onBackground, onMv, onLyricsVisible, onMvOffset, onBilibili} = {}) {
  const document = host.ownerDocument;
  const window = document.defaultView;
  let menu = null, panel = null;
  let disposed = false;
  let open = '';
  let preferences = null;
  let background = null;
  let mv = null;
  let bilibili = {...DEFAULT_BILIBILI_ACCOUNT};
  let fullscreen = false;

  // What the row shows at a glance: off, searching, or the live state.
  const mvLabel = () => {
    if (!mv?.enabled) return '关';
    if (mv.status === 'searching') return '查找中';
    if (mv.status === 'ready') {
      // A pin is the user's explicit choice, so it outranks the shape label.
      if (mv.pinsCurrent) return '已锁定';
      return mv.mode === 'window' ? '小窗' : '背景';
    }
    if (mv.status === 'cooling') return '限流中';
    // A failure names its reason here too: "无结果" alone could not be told
    // apart from "you picked a video that does not exist".
    if (mv.status === 'failed') return mvFailureText(mv.detail) || '失败';
    return '开';
  };

  // Inner markup only. The panel element itself is created once by show() and
  // re-filled in place: assigning the whole panel markup into panel.innerHTML
  // would nest a second fixed-position panel and collapse the outer one to a
  // zero-height sliver after every change.
  const content = () => {
    const value = preferences || {};
    return `
      ${section('mode', '歌词样式', STYLES.map(item => [item.id, item.label]), value.mode)}
      <button class="MusicCardMenuRow" type="button" data-music-card-menu-lyrics>
        <span class="MusicCardMenuLabel">显示歌词</span>
        <span class="MusicCardMenuValue">${preferences?.lyricsVisible === false ? '已关闭' : '显示中'}</span>
      </button>
      ${section('fontFamily', '字体设置', FONTS, value.fontFamily || '')}
      <button class="MusicCardMenuRow" type="button" data-music-card-menu-toggle="color"
          aria-expanded="false" aria-controls="music-card-menu-color">
        <span class="MusicCardMenuLabel">歌词颜色</span>
        <span class="MusicCardMenuValue">调整</span>
        ${CHEVRON}
      </button>
      <div class="MusicCardMenuList MusicCardMenuColors" id="music-card-menu-color" hidden>
        ${colors(value)}
      </div>
      ${section('effectMode', '特效', EFFECTS, value.effectMode || 'none')}
      ${section('animationIntensity', '动画强度', INTENSITY, value.animationIntensity || 'normal')}
      <button class="MusicCardMenuRow" type="button" data-music-card-menu-toggle="background"
          aria-expanded="false" aria-controls="music-card-menu-background">
        <span class="MusicCardMenuLabel">背景设置</span>
        <span class="MusicCardMenuValue">${escape(background?.name || '无')}</span>
        ${CHEVRON}
      </button>
      <div class="MusicCardMenuList MusicCardMenuBackground" id="music-card-menu-background" hidden>
        <button type="button" role="menuitem" data-music-card-menu-background="choose">从电脑选择图片或视频</button>
        <button type="button" role="menuitem" data-music-card-menu-background="local">Lume 本地壁纸</button>
        <button type="button" role="menuitem" data-music-card-menu-background="clear"
          ${background?.id ? '' : 'disabled'}>无（透出桌面壁纸）</button>
      </div>
      <button class="MusicCardMenuRow" type="button" data-music-card-menu-toggle="mv"
          aria-expanded="false" aria-controls="music-card-menu-mv">
        <span class="MusicCardMenuLabel">MV 画面</span>
        <span class="MusicCardMenuValue">${mvLabel()}</span>
        ${CHEVRON}
      </button>
      <div class="MusicCardMenuList MusicCardMenuMv" id="music-card-menu-mv" hidden>
        <button type="button" role="menuitem" data-music-card-menu-mv="toggle">
          ${mv?.enabled ? '关闭 B站 MV' : '开启 B站 MV'}</button>
        <button type="button" role="menuitem" data-music-card-menu-mv="mode-background"
          ${mv?.enabled && mv?.mode === 'background' ? 'aria-current="true"' : ''}>铺满背景</button>
        <button type="button" role="menuitem" data-music-card-menu-mv="mode-window"
          ${mv?.enabled && mv?.mode === 'window' ? 'aria-current="true"' : ''}>角落小窗</button>
        <button type="button" role="menuitem" data-music-card-menu-mv="${mv?.pinsCurrent ? 'unpin' : 'pin'}"
          ${mv?.enabled ? '' : 'disabled'}>${mv?.pinsCurrent ? '取消锁定（跟随歌曲）' : '锁定当前画面'}</button>
        <button type="button" role="menuitem" data-music-card-menu-mv="pin-query">搜索指定 MV…</button>
        <button type="button" role="menuitem" data-music-card-menu-mv="${mv?.floating ? 'float-off' : 'float-on'}"
          ${mv?.enabled ? '' : 'disabled'}>${mv?.floating ? '收回悬浮窗' : '脱离应用悬浮显示'}</button>
        ${mv?.enabled && mv?.status === 'failed' ? `<p class="MusicCardMenuHint" role="status">${escape(mvFailureText(mv.detail) || '这个 MV 放不了')}</p>` : ''}
        <div class="MusicCardMenuMvOffset">
          <button type="button" role="menuitem" data-music-card-menu-mv-offset="-5" aria-label="前移 5 秒">−5</button>
          <button type="button" role="menuitem" data-music-card-menu-mv-offset="-1" aria-label="前移 1 秒">−1</button>
          <span data-music-card-menu-mv-offset-value>${columnOffsetLabel(mv?.offset)}</span>
          <button type="button" role="menuitem" data-music-card-menu-mv-offset="1" aria-label="后移 1 秒">+1</button>
          <button type="button" role="menuitem" data-music-card-menu-mv-offset="5" aria-label="后移 5 秒">+5</button>
        </div>
        <button type="button" role="menuitem" data-music-card-menu-bilibili>${bilibiliRowLabel(bilibili)} · 画质设置</button>
      </div>
      <div class="MusicCardMenuDivider" role="separator"></div>
      <button class="MusicCardMenuAction" type="button" role="menuitem" data-music-card-menu-action="${fullscreen?'restore-card':'desktop-fullscreen'}">${fullscreen?'还原为卡片':'全屏桌面歌词'}</button>
      <button class="MusicCardMenuAction" type="button" role="menuitem" data-music-card-menu-action="settings">打开音乐设置</button>
      <button class="MusicCardMenuAction" type="button" role="menuitem" data-music-card-menu-action="close">关闭卡片</button>`;
  };

  // Replaces the panel's contents and reopens the section that was open, so a
  // change never closes the menu the user is working in.
  const refresh = () => {
    if (!panel) return;
    const previous = open;
    const scroll = panel.scrollTop;
    panel.innerHTML = content();
    open = '';
    if (previous) {
      const header = panel.querySelector(`[data-music-card-menu-toggle="${previous}"]`);
      const list = panel.querySelector(`#music-card-menu-${previous}`);
      if (header && list) {
        list.hidden = false;
        header.setAttribute('aria-expanded', 'true');
        open = previous;
      }
    }
    panel.scrollTop = scroll;
  };

  const hide = () => {
    if (!menu) return;
    menu.remove();
    menu = null;
    panel = null;
    open = '';
    window.removeEventListener('pointerdown', onOutside, true);
    window.removeEventListener('contextmenu', onOutside, true);
    window.removeEventListener('keydown', onKey, true);
    window.removeEventListener('resize', hide);
  };

  function onOutside(event) {
    if (!menu) return;
    if (menu.contains(event.target)) return;
    hide();
  }

  function onKey(event) {
    if (event.key === 'Escape') {
      event.stopPropagation();
      hide();
      onClose?.();
    }
  }

  const toggle = id => {
    const header = panel?.querySelector(`[data-music-card-menu-toggle="${id}"]`);
    const list = panel?.querySelector(`#music-card-menu-${id}`);
    if (!header || !list || !panel) return;
    const wasOpen = !list.hidden;
    // One section at a time keeps the panel short on a small card.
    for (const other of panel.querySelectorAll('.MusicCardMenuList')) other.hidden = true;
    for (const other of panel.querySelectorAll('[data-music-card-menu-toggle]'))
      other.setAttribute('aria-expanded', 'false');
    if (!wasOpen) {
      list.hidden = false;
      header.setAttribute('aria-expanded', 'true');
      open = id;
      // Scroll the panel, not the document: scrollIntoView would also move the
      // card's own scroll position and could shove the whole surface around.
      const top = list.offsetTop;
      const want = top + list.offsetHeight;
      const capacity = panel.scrollTop + panel.clientHeight;
      if (want > capacity) panel.scrollTop = Math.min(top, want - panel.clientHeight);
      else if (top < panel.scrollTop) panel.scrollTop = top;
    } else {
      open = '';
    }
  };

  // Position only; size comes from CSS. A measured height was fragile here --
  // the card rect can be zero on the frame the menu is attached, and a
  // too-small clamp collapsed the whole panel into a sliver with a scrollbar.
  function show(event) {
    const card = host.getBoundingClientRect();
    const left0 = card.left || 0, top0 = card.top || 0;
    const width0 = card.width || window.innerWidth;
    const height0 = card.height || window.innerHeight;
    hide();
    menu = document.createElement('div');
    menu.className = 'MusicCardMenuHost';
    host.append(menu);
    panel = document.createElement('div');
    panel.className = 'MusicCardMenu';
    panel.setAttribute('role', 'dialog');
    panel.setAttribute('aria-label', '音乐卡片设置');
    panel.innerHTML = content();
    menu.append(panel);
    const gap = 8;
    // Horizontal: prefer the pointer, then pull inside the card.
    const left = Math.max(left0 + gap, Math.min(event.clientX, left0 + width0 - panel.offsetWidth - gap));
    panel.style.left = `${Math.round(left)}px`;
    // Vertical: open below the pointer; flip above only when the panel cannot
    // fit below and there is more room above.
    const natural = panel.offsetHeight;
    const below = top0 + height0 - event.clientY;
    const above = event.clientY - top0;
    const useAbove = natural + gap > below && above > below;
    const top = useAbove
      ? Math.max(top0 + gap, event.clientY - natural - gap)
      : Math.min(event.clientY + gap, top0 + height0 - natural - gap);
    panel.style.top = `${Math.round(top)}px`;
    window.addEventListener('pointerdown', onOutside, true);
    window.addEventListener('contextmenu', onOutside, true);
    window.addEventListener('keydown', onKey, true);
    window.addEventListener('resize', hide);
  }

  const pick = (id, value) => {
    if (!preferences) return;
    preferences = {...preferences, [id]: value};
    refresh();
    onPick?.({[id]: value});
  };

  const pickColor = (path, value) => {
    if (!preferences || !HEX.test(value)) return;
    const patch = path.startsWith('sonnetColors.')
      ? {sonnetColors: {...preferences.sonnetColors, [path.slice('sonnetColors.'.length)]: value}}
      : {[path]: value};
    preferences = {...preferences, ...patch};
    onPick?.(patch);
  };

  host.addEventListener('contextmenu', event => {
    if (disposed) return;
    event.preventDefault();
    show(event);
  });

  // One delegated listener: the panel is rebuilt on every change, so per-button
  // registrations would leak with each render.
  host.addEventListener('click', event => {
    const target = event.target;
    const toggleButton = target?.closest?.('[data-music-card-menu-toggle]');
    if (toggleButton) {
      event.preventDefault();
      toggle(toggleButton.dataset.musicCardMenuToggle);
      return;
    }
    const picker = target?.closest?.('[data-music-card-menu-pick]');
    if (picker) {
      event.preventDefault();
      pick(picker.dataset.musicCardMenuPick, picker.dataset.musicCardMenuValue);
      return;
    }
    const background = target?.closest?.('[data-music-card-menu-background]');
    if (background) {
      event.preventDefault();
      if (background.disabled) return;
      onBackground?.(background.dataset.musicCardMenuBackground);
      return;
    }
    const mvAction = target?.closest?.('[data-music-card-menu-mv]');
    if (mvAction) {
      event.preventDefault();
      onMv?.(mvAction.dataset.musicCardMenuMv);
      return;
    }
    const lyricsToggle = target?.closest?.('[data-music-card-menu-lyrics]');
    if (lyricsToggle) {
      event.preventDefault();
      onLyricsVisible?.(preferences?.lyricsVisible === false);
      return;
    }
    const bilibiliButton = target?.closest?.('[data-music-card-menu-bilibili]');
    if (bilibiliButton) {
      event.preventDefault();
      hide();
      onBilibili?.();
      return;
    }
    const offsetButton = target?.closest?.('[data-music-card-menu-mv-offset]');
    if (offsetButton) {
      event.preventDefault();
      // Small steps, bounded exactly like the shell clamps them.
      const step = Number(offsetButton.dataset.musicCardMenuMvOffset);
      if (!Number.isFinite(step)) return;
      const current = Number.isFinite(mv?.offset) ? mv.offset : 0;
      const next = Math.max(-MV_OFFSET_MAX, Math.min(MV_OFFSET_MAX,
        Math.round(current + step)));
      mv = {...(mv || {}), offset: next};
      const readout = panel?.querySelector('[data-music-card-menu-mv-offset-value]');
      if (readout) readout.textContent = columnOffsetLabel(next);
      onMvOffset?.(next);
      return;
    }
    const action = target?.closest?.('[data-music-card-menu-action]');
    if (action) {
      event.preventDefault();
      const name = action.dataset.musicCardMenuAction;
      if (['close','desktop-fullscreen','restore-card'].includes(name)) hide();
      onCommand?.(name);
    }
  });

  // A colour input fires continuously while the picker is open; preview each
  // value so the lyric stage follows the drag, and let the owner debounce saves.
  host.addEventListener('input', event => {
    const input = event.target?.closest?.('[data-music-card-menu-color]');
    if (!input) return;
    pickColor(input.dataset.musicCardMenuColor, input.value);
  });

  return {
    // The card's current preferences and background, so the menu opens on the
    // values actually in effect.
    setPreferences(next) {
      preferences = next || null;
      refresh();
    },
    setFullscreen(value) { fullscreen=value===true;refresh(); },
    // B站账号行只换措辞，不重建菜单：重建会打断用户正在操作的子菜单。
    setBilibili(next) {
      bilibili = next || {...DEFAULT_BILIBILI_ACCOUNT};
      if (!panel) return;
      const row = panel.querySelector('[data-music-card-menu-bilibili]');
      if (row) row.textContent = `${bilibiliRowLabel(bilibili)} · 画质设置`;
    },
    setBackground(next) {
      background = next || null;
      if (!panel) return;
      const header = panel.querySelector('[data-music-card-menu-toggle="background"] .MusicCardMenuValue');
      if (header) header.textContent = background?.name || '无';
      const clear = panel.querySelector('[data-music-card-menu-background="clear"]');
      if (clear) clear.disabled = !background?.id;
    },
    // MV state changes arrive on every resolve step, so update the row in place
    // rather than rebuilding the panel and losing the user's scroll position.
    // The buttons have to be refreshed too, not just the header: the pin button
    // swaps its verb and its data attribute with the pin, and a stale one would
    // keep sending "pin" after the user already pinned.
    setMv(next) {
      const changed = !mv || mv.enabled !== next?.enabled || mv.status !== next?.status ||
        mv.mode !== next?.mode || mv.pinsCurrent !== next?.pinsCurrent;
      mv = next || null;
      if (!panel || !changed) return;
      const header = panel.querySelector('[data-music-card-menu-toggle="mv"] .MusicCardMenuValue');
      if (header) header.textContent = mvLabel();
      const list = panel.querySelector('#music-card-menu-mv');
      if (!list) return;
      const toggle = list.querySelector('[data-music-card-menu-mv="toggle"]');
      if (toggle) toggle.textContent = mv?.enabled ? '关闭 B站 MV' : '开启 B站 MV';
      for (const button of list.querySelectorAll('[data-music-card-menu-mv^="mode-"]')) {
        const mode = button.dataset.musicCardMenuMv === 'mode-window' ? 'window' : 'background';
        if (mv?.enabled && mv?.mode === mode) button.setAttribute('aria-current', 'true');
        else button.removeAttribute('aria-current');
      }
      // The pin button keeps one element and changes what it does, so a click
      // after the state frame toggles back instead of pinning again.
      const pin = list.querySelector('[data-music-card-menu-mv="pin"], [data-music-card-menu-mv="unpin"]');
      if (pin) {
        pin.dataset.musicCardMenuMv = mv?.pinsCurrent ? 'unpin' : 'pin';
        pin.textContent = mv?.pinsCurrent ? '取消锁定（跟随歌曲）' : '锁定当前画面';
        pin.disabled = !mv?.enabled;
      }
      // Search stays clickable while MV is off: searching is how a specific
      // video gets chosen, and choosing one turns MV on.
      const query = list.querySelector('[data-music-card-menu-mv="pin-query"]');
      if (query) query.disabled = false;
      // The floating-window row changes verb with the window, so it is refreshed
      // here too: leaving it as "脱离应用悬浮显示" after the window opened would
      // make a second click look like it did nothing.
      const float = list.querySelector('[data-music-card-menu-mv="float-on"], [data-music-card-menu-mv="float-off"]');
      if (float) {
        float.dataset.musicCardMenuMv = mv?.floating ? 'float-off' : 'float-on';
        float.textContent = mv?.floating ? '收回悬浮窗' : '脱离应用悬浮显示';
        float.disabled = !mv?.enabled;
      }
    },
    get open() { return !!menu; },
    hide,
    dispose() {
      if (disposed) return;
      disposed = true;
      hide();
    },
  };
}
