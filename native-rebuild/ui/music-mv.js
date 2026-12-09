// The MV layer: one <video> element showing the Bilibili MV for the current
// track, either filling the card behind the lyrics or as a draggable corner
// window.
//
// The video has no audio track at all — the source is Bilibili's DASH video-only
// stream, so "silent" is structural rather than a muted flag. It is still set to
// muted so the element never asks for an audio output device.
//
// The URL is a loopback lease from the shell's media server; it expires with the
// track, so a stale URL must simply be dropped, never retried.

const MODES = Object.freeze(['background', 'window']);

const sameMv = (a, b) =>
  a?.url === b?.url && a?.enabled === b?.enabled && a?.mode === b?.mode &&
  a?.offset === b?.offset;

export function mountMusicMv(host, {onError} = {}) {
  const document = host.ownerDocument;
  const window = document.defaultView;
  let video = null;
  let current = null;
  let disposed = false;
  let drag = null;

  // Background mode sits behind the lyrics; window mode floats above them.
  const layer = () => {
    if (video) return video;
    video = document.createElement('video');
    video.className = 'MusicMvVideo';
    video.setAttribute('aria-hidden', 'true');
    // The track carries no audio stream; muting keeps the element from ever
    // opening an audio endpoint.
    video.muted = true;
    video.loop = true;
    video.playsInline = true;
    video.preload = 'auto';
    video.disablePictureInPicture = true;
    // A failed load is expected when a lease expires mid-song; report and let
    // the next state frame decide what to show.
    video.addEventListener('error', () => {
      if (disposed) return;
      onError?.(new Error('MUSIC_MV_LOAD_FAILED'));
    });
    host.append(video);
    return video;
  };

  const remove = () => {
    if (!video) return;
    video.pause();
    video.removeAttribute('src');
    video.load();
    video.remove();
    video = null;
  };

  const applyMode = mode => {
    const element = layer();
    const background = mode !== 'window';
    element.classList.toggle('is-background', background);
    element.classList.toggle('is-window', !background);
    host.classList.toggle('has-mv-background', background);
    host.classList.toggle('has-mv-window', !background);
    if (background) {
      // The background fills the card, so any drag position is meaningless.
      element.style.left = '';
      element.style.top = '';
    } else if (!element.style.left) {
      // First time in window mode: park it in the bottom-right corner.
      element.style.right = '24px';
      element.style.bottom = '24px';
    }
  };

  // Window mode drags by pointer, clamped inside the surface.
  const onPointerDown = event => {
    if (!video || !video.classList.contains('is-window')) return;
    // Only a press that actually lands on the video starts a drag. This listener
    // is on the window so it survives the pointer leaving the small window, but
    // that also means every press anywhere in the page reaches it: without this
    // guard the drag would begin on unrelated clicks, and the stopPropagation
    // below would swallow them for the whole application.
    if (!video.contains(event.target)) return;
    if (event.button !== 0) return;
    // The surface's own pointerdown handler arms a native window move after a
    // short hold; without this the whole surface would drag along with the small
    // window. Stopping propagation keeps the gesture local to the video.
    event.stopPropagation();
    const rect = video.getBoundingClientRect();
    const card = host.getBoundingClientRect();
    drag = {
      pointer: event.pointerId,
      offsetX: event.clientX - rect.left,
      offsetY: event.clientY - rect.top,
      card,
    };
    // Switch from right/bottom anchoring to left/top so the drag is absolute.
    video.style.right = '';
    video.style.bottom = '';
    video.style.left = `${Math.round(rect.left - card.left)}px`;
    video.style.top = `${Math.round(rect.top - card.top)}px`;
    video.setPointerCapture?.(event.pointerId);
    event.preventDefault();
  };

  const onPointerMove = event => {
    if (!drag || !video || drag.pointer !== event.pointerId) return;
    const width = video.offsetWidth;
    const height = video.offsetHeight;
    const maxLeft = Math.max(0, drag.card.width - width);
    const maxTop = Math.max(0, drag.card.height - height);
    const left = Math.min(maxLeft, Math.max(0, event.clientX - drag.card.left - drag.offsetX));
    const top = Math.min(maxTop, Math.max(0, event.clientY - drag.card.top - drag.offsetY));
    video.style.left = `${Math.round(left)}px`;
    video.style.top = `${Math.round(top)}px`;
  };

  const onPointerUp = event => {
    if (!drag || drag.pointer !== event.pointerId) return;
    video?.releasePointerCapture?.(event.pointerId);
    drag = null;
  };

  // The drag starts on the video itself, but the move and up listeners live on
  // the window: once the pointer leaves the small window, the video would stop
  // receiving events. Pointer capture alone is not enough here because the
  // element can be re-created when the state frame swaps the source.
  window.addEventListener('pointerdown', onPointerDown);
  window.addEventListener('pointermove', onPointerMove);
  window.addEventListener('pointerup', onPointerUp);
  window.addEventListener('pointercancel', onPointerUp);

  return {
    // `next` is the shell's MV state, or null to hide the layer entirely.
    update(next) {
      if (disposed) return;
      const state = next && next.enabled && next.url && next.status === 'ready' ? next : null;
      if (!state) {
        remove();
        host.classList.remove('has-mv-background', 'has-mv-window');
        current = null;
        return;
      }
      const mode = MODES.includes(state.mode) ? state.mode : 'background';
      const element = layer();
      // Only touch src when the URL actually changed: reassigning it restarts
      // the download and flashes the frame.
      if (element.dataset.url !== state.url) {
        element.dataset.url = state.url;
        element.src = state.url;
        element.load();
      }
      if (sameMv(current, state) === false || !current) applyMode(mode);
      current = state;
      // Playback is driven only by sync(): the shell re-pushes this state on
      // every playback tick, so resuming here would fight the pause that a
      // paused track just asked for. sync() runs right after this on the same
      // frame and starts the video when the track is actually playing.
    },
    // Audio position in seconds; the video follows it with the user's offset.
    sync(position, playing, offset = 0) {
      if (!video || !current) return;
      const target = position + offset;
      // Correct only when drift is visible: seeking on every frame would stutter.
      if (Math.abs(video.currentTime - target) > 0.4) {
        try { video.currentTime = Math.max(0, target); } catch { /* not seekable yet */ }
      }
      // The transport owns the picture: a paused song freezes the video, and a
      // playing one starts it. This is the only place that starts playback.
      if (playing && video.paused) void video.play().catch(() => {});
      else if (!playing && !video.paused) video.pause();
    },
    dispose() {
      if (disposed) return;
      disposed = true;
      window.removeEventListener('pointerdown', onPointerDown);
      window.removeEventListener('pointermove', onPointerMove);
      window.removeEventListener('pointerup', onPointerUp);
      window.removeEventListener('pointercancel', onPointerUp);
      remove();
    },
  };
}
