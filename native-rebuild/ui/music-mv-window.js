// The floating MV window: a frameless always-on-top surface that lives outside
// the Lume application window, so the MV stays visible over any other program.
//
// It never resolves the MV itself. The shell pushes the same loopback lease the
// music card uses, and this page only renders it. That keeps one source of truth
// for what is playing and makes the floating window survive a track change.

const video = document.getElementById('mv');
const chrome = document.querySelector('[data-chrome]');
const hint = document.querySelector('[data-hint]');
const webview = globalThis.chrome?.webview;

const send = (action, fields = {}) => {
  try { webview?.postMessage({version: 1, type: 'music-mv-window', action, ...fields}); } catch {}
};

let pinned = true;
let currentUrl = '';
let playing = true;
let position = 0;
let offset = 0;
// The MV is a backdrop, not a second player: it must start when the song does
// and freeze when it stops. Without this the picture keeps running while the
// audio is paused, which looks like a desync rather than a pause.
const applyTransport = () => {
  if (!currentUrl) return;
  const target = position + offset;
  if (Number.isFinite(target) && Math.abs(video.currentTime - target) > 0.5) {
    try { video.currentTime = Math.max(0, target); } catch { /* not seekable yet */ }
  }
  if (playing && video.paused) void video.play().catch(() => {});
  else if (!playing && !video.paused) video.pause();
};

// The video is muted because Bilibili's DASH track carries no audio stream at
// all; the element would otherwise try to open an output device for silence.
const applyUrl = url => {
  if (url === currentUrl) return;
  currentUrl = url;
  if (!url) {
    video.pause();
    video.removeAttribute('src');
    video.load();
    document.body.classList.add('is-empty');
    return;
  }
  document.body.classList.remove('is-empty');
  video.src = url;
  video.load();
  applyTransport();
};

// Dragging is owned by the native window: the page only reports that a drag
// began, and Windows moves the window under the pointer. Doing it in CSS would
// leave the window behind the cursor on a multi-monitor setup.
let dragging = false;
video.addEventListener('pointerdown', event => {
  if (event.button !== 0) return;
  dragging = true;
  send('drag');
  event.preventDefault();
});
window.addEventListener('pointerup', () => { dragging = false; });

// Double-click puts the floating window away, matching the card's own gesture.
video.addEventListener('dblclick', () => send('close'));

chrome.addEventListener('click', event => {
  const button = event.target.closest?.('[data-action]');
  if (!button) return;
  const action = button.dataset.action;
  if (action === 'close') send('close');
  else if (action === 'size') send('size');
  else if (action === 'pin') {
    pinned = !pinned;
    send('pin', {value: pinned});
    button.classList.toggle('is-active', pinned);
  }
});

// The chrome is only an affordance: it fades out unless the pointer is near the
// window, so the picture is never permanently covered by buttons.
let hideTimer = null;
const reveal = () => {
  document.body.classList.add('is-hovering');
  if (hideTimer) clearTimeout(hideTimer);
  hideTimer = setTimeout(() => document.body.classList.remove('is-hovering'), 1800);
};
window.addEventListener('pointermove', reveal);
window.addEventListener('pointerleave', () => document.body.classList.remove('is-hovering'));

webview?.addEventListener?.('message', event => {
  let message = event.data;
  if (typeof message === 'string') {
    try { message = JSON.parse(message); } catch { return; }
  }
  if (!message || message.version !== 1) return;
  if (message.type === 'music-mv-state') {
    // Only a resolved, enabled MV has something to show; anything else clears
    // the picture rather than leaving a frozen frame from an expired lease.
    const ready = message.enabled === true && message.status === 'ready' &&
      typeof message.url === 'string' && message.url;
    playing = message.playing === true;
    position = Number.isFinite(message.position) ? message.position : 0;
    offset = Number.isFinite(message.offset) ? message.offset : 0;
    applyUrl(ready ? message.url : '');
    // A repeated frame for the same URL still carries a new transport state.
    applyTransport();
    document.title = ready && message.title ? `Lume MV · ${message.title}` : 'Lume MV';
  } else if (message.type === 'music-mv-window-state') {
    if (typeof message.pinned === 'boolean') {
      pinned = message.pinned;
      const button = chrome.querySelector('[data-action="pin"]');
      if (button) button.classList.toggle('is-active', pinned);
    }
  }
});

// Ask for the current frame: the shell may have opened this window after the MV
// was already playing, so waiting for the next push would show a blank surface.
send('ready');
reveal();
