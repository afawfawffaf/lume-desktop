// Bilibili MV sign-in panel.
//
// Kept apart from the music provider accounts: this is not a catalog login, it
// only raises the quality ceiling for the MV picture. The page never receives the
// session cookie -- the shell keeps it -- so all this module does is render the
// QR code and report what the account state says.
import {BILIBILI_QUALITIES, bilibiliLabel, DEFAULT_BILIBILI_ACCOUNT} from './bilibili-account-protocol.js';

export {BILIBILI_QUALITIES, bilibiliLabel};

const escapeHtml = value => String(value).replace(/[&<>"']/g, ch => (
  {'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'}[ch]));

async function encodeQr(value, document) {
  const {default: encoder} = await import('./music-provider-qr/encoder.js');
  return encoder.toDataURL(document.createElement('canvas'), value, {
    width: 320, margin: 3, errorCorrectionLevel: 'M',
  });
}

// A dialog with the QR code and the quality picker. `send` posts the scope frames
// (`send(action, fields)`), `onQuality` reports a chosen ceiling so the owner can
// keep its own copy in step.
export function mountBilibiliAccountDialog(root, {send, encode = encodeQr, onQuality} = {}) {
  const document = root.ownerDocument;
  let dialog = null;
  let state = {...DEFAULT_BILIBILI_ACCOUNT};
  // The URL the current QR image was drawn from; a redraw happens only when the
  // code actually changed.
  let qrKey = '';
  let epoch = 0;

  const close = () => {
    if (!dialog) return;
    epoch++;
    qrKey = '';
    const element = dialog;
    dialog = null;
    if (element.open) element.close();
    element.remove();
  };

  const open = () => {
    if (dialog) return;
    dialog = document.createElement('dialog');
    dialog.className = 'MusicBilibiliDialog';
    dialog.setAttribute('aria-modal', 'true');
    dialog.setAttribute('aria-label', '\u767b\u5f55 B\u7ad9');
    root.append(dialog);
    dialog.addEventListener('cancel', event => { event.preventDefault(); close(); });
    dialog.addEventListener('click', event => {
      const quality = event.target?.closest?.('[data-bilibili-quality]');
      if (quality) {
        event.preventDefault();
        const value = Number(quality.dataset.bilibiliQuality);
        if (!BILIBILI_QUALITIES.some(([qn]) => qn === value)) return;
        // Paint the choice immediately; the shell's next frame is the authority.
        state = {...state, qualityCap: value};
        render();
        send?.('setQuality', {value});
        onQuality?.(value);
        return;
      }
      const action = event.target?.closest?.('[data-bilibili-action]')?.dataset.bilibiliAction;
      if (!action) return;
      event.preventDefault();
      if (action === 'close') close();
      else if (action === 'begin') { send?.('begin', {}); }
      else if (action === 'cancel') { send?.('cancel', {}); }
      else if (action === 'sign-out') { send?.('signOut', {}); }
    });
    render();
    if (dialog && typeof dialog.showModal === 'function') dialog.showModal();
    // Opening the panel starts a code when there is nothing to show yet: the user
    // clicked "sign in", so an empty box would be the wrong first impression.
    if (state.status !== 'signed-in' && state.status !== 'waiting') send?.('begin', {});
  };

  // Quality choices as plain buttons rather than a <select>. The page's
  // settings-choice decorator rewrites every native select into a hidden source
  // plus its own trigger, and the rewritten control inside a dialog ends up with
  // a zero-sized hit area -- the picker rendered but could not be clicked.
  // Listed high to low; the highest is the default. A video that does not offer
  // the chosen tier simply resolves at whatever it does offer.
  const qualityOptions = current => BILIBILI_QUALITIES
    .map(([qn, label]) => `<button type="button" class="MusicBilibiliQualityOption" data-bilibili-quality="${qn}"
      aria-pressed="${qn === current}" title="\u6700\u9ad8 ${escapeHtml(label)}">${escapeHtml(label)}</button>`)
    .join('');

  function render() {
    if (!dialog) return;
    const signedIn = state.status === 'signed-in';
    // Whatever the shell reports is the authority; a QR is only drawn while a code
    // is actually pending.
    const showingQr = !signedIn && Boolean(state.qrUrl) &&
      ['waiting', 'scanned'].includes(state.status);
    dialog.innerHTML = `
      <div class="MusicBilibiliBody">
        <h2>\u767b\u5f55 B\u7ad9</h2>
        <p class="MusicBilibiliHint">\u767b\u5f55\u540e MV \u53ef\u4ee5\u62c9\u5230\u66f4\u9ad8\u753b\u8d28\u3002\u4f1a\u5458\u8d26\u53f7\u8fd8\u80fd\u770b\u5230\u4f1a\u5458\u4e13\u4eab\u89c6\u9891\u3002</p>
        ${signedIn
          ? `<p class="MusicBilibiliStatus" data-bilibili-status>\u5df2\u767b\u5f55 \u00b7 UID ${escapeHtml(state.userId || '')}</p>
             <div class="MusicBilibiliQuality" role="group" aria-label="\u753b\u8d28"><span>\u753b\u8d28</span>${qualityOptions(state.qualityCap)}</div>
             <p class="MusicBilibiliQualityNote">\u9ed8\u8ba4\u6700\u9ad8\u6863\uff1b\u89c6\u9891\u672c\u8eab\u6ca1\u6709\u90a3\u4e48\u9ad8\u65f6\u4f1a\u81ea\u52a8\u7528\u5b83\u5b9e\u9645\u6709\u7684\u6700\u9ad8\u753b\u8d28\u3002</p>
             <div class="MusicBilibiliActions"><button type="button" class="MusicBilibiliGhost" data-bilibili-action="close">\u5173\u95ed</button><button type="button" class="MusicBilibiliDanger" data-bilibili-action="sign-out">\u9000\u51fa\u767b\u5f55</button></div>`
          : showingQr
            ? `<div class="MusicBilibiliQr" data-bilibili-qr><span>\u6b63\u5728\u751f\u6210\u4e8c\u7ef4\u7801\u2026</span></div>
               <p class="MusicBilibiliStatus" data-bilibili-status>${escapeHtml(bilibiliLabel(state))}</p>
               <div class="MusicBilibiliActions"><button type="button" class="MusicBilibiliGhost" data-bilibili-action="close">\u5173\u95ed</button><button type="button" class="MusicBilibiliGhost" data-bilibili-action="cancel">\u53d6\u6d88</button></div>`
            : `<p class="MusicBilibiliStatus" data-bilibili-status>${escapeHtml(bilibiliLabel(state))}</p>
               <div class="MusicBilibiliActions"><button type="button" class="MusicBilibiliGhost" data-bilibili-action="close">\u5173\u95ed</button><button type="button" class="MusicBilibiliPrimary" data-bilibili-action="begin">\u83b7\u53d6\u4e8c\u7ef4\u7801</button></div>`}
      </div>`;
    if (showingQr && qrKey !== state.qrUrl) drawQr(state.qrUrl);
  }

  async function drawQr(url) {
    const ticket = ++epoch;
    qrKey = url;
    let source = '';
    try {
      source = await encode(url, document);
    } catch {
      source = '';
    }
    if (ticket !== epoch || !dialog || qrKey !== url) return;
    const host = dialog.querySelector('[data-bilibili-qr]');
    if (!host) return;
    if (!source) {
      // A failed encode must not leave an empty box: say so instead of showing a
      // blank frame the user would read as "still loading".
      host.innerHTML = `<span class="MusicBilibiliFallback">\u4e8c\u7ef4\u7801\u751f\u6210\u5931\u8d25</span>`;
      return;
    }
    host.innerHTML = `<img src="${escapeHtml(source)}" alt="\u626b\u7801\u767b\u5f55 B\u7ad9" width="220" height="220">`;
  }

  return {
    open,
    close,
    isOpen() { return Boolean(dialog); },
    // The shell pushes state on every change; redraw only what moved.
    update(next) {
      if (!next) return;
      state = {
        status: typeof next.status === 'string' ? next.status : 'signed-out',
        qrUrl: typeof next.qrUrl === 'string' ? next.qrUrl : '',
        userId: typeof next.userId === 'string' ? next.userId : '',
        qualityCap: Number.isFinite(next.qualityCap) ? next.qualityCap : 32,
        detail: typeof next.detail === 'string' ? next.detail : '',
      };
      // A terminal state drops the stale code so a reopened panel cannot show it.
      if (state.status === 'signed-in' || state.status === 'expired' || state.status === 'failed')
        qrKey = '';
      if (dialog) render();
    },
    dispose() { close(); },
  };
}
