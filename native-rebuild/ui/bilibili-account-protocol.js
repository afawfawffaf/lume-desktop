// Wire the Bilibili sign-in panel into the app: protocol scope, routing, and the
// two entry points (the MV menu and the music settings panel).
//
// The page never sees the session cookie. It posts commands and renders whatever
// `bilibili-account-state` says, exactly like every other scoped channel here.

const state = {status: 'signed-out', qrUrl: '', userId: '', qualityCap: 32, detail: ''};

// Quality ceilings the shell accepts; anything else is refused on the wire.
// Ordered high to low: the picker lists them in the order the user thinks about
// them, and the first entry is the default once signed in. The qn codes are
// Bilibili's own -- 112 is 1080P+, 116 is 1080P60, 120 is 4K, 125 HDR, 127 8K.
// Anonymous callers are capped at 32 (480P) no matter what is asked for.
export const BILIBILI_QUALITIES = Object.freeze([
  [127, '8K'],
  [125, 'HDR'],
  [120, '4K'],
  [116, '1080P60'],
  [112, '1080P+'],
  [80, '1080P'],
  [64, '720P'],
  [32, '480P'],
]);

// The qn codes the wire accepts, derived from the table above so the two cannot
// drift apart.
export const BILIBILI_QUALITY_CODES = Object.freeze(BILIBILI_QUALITIES.map(([qn]) => qn));

// The highest ceiling at or below what the account can actually play. A video
// that is not 4K simply resolves lower; this only decides the default and the
// label, so an over-optimistic value is harmless.
export function bestQuality(cap) {
  return BILIBILI_QUALITIES.find(([qn]) => qn <= cap)?.[0] ?? 32;
}

export function qualityLabel(qn) {
  return BILIBILI_QUALITIES.find(([value]) => value === qn)?.[1] ?? '';
}

export const DEFAULT_BILIBILI_ACCOUNT = Object.freeze({
  status: 'signed-out', qrUrl: '', userId: '', qualityCap: 32, detail: '',
});

const LABELS = {
  'signed-out': '\u672a\u767b\u5f55',
  waiting: '\u7b49\u5f85\u626b\u7801',
  scanned: '\u5df2\u626b\u7801\uff0c\u8bf7\u5728\u624b\u673a\u4e0a\u786e\u8ba4',
  'signed-in': '\u5df2\u767b\u5f55',
  expired: '\u4e8c\u7ef4\u7801\u5df2\u8fc7\u671f',
  failed: '\u767b\u5f55\u5931\u8d25',
};

export function bilibiliLabel(value) {
  return LABELS[value?.status] || LABELS['signed-out'];
}

export function validBilibiliAccountCommand(action, fields) {
  const exact = (value, keys) => value !== null && typeof value === 'object' &&
    !Array.isArray(value) && Object.keys(value).length === keys.length &&
    keys.every(key => Object.hasOwn(value, key));
  if (action === 'begin' || action === 'cancel' || action === 'signOut') {
    return exact(fields, []);
  }
  if (action === 'setQuality') {
    return exact(fields, ['value']) && BILIBILI_QUALITY_CODES.includes(fields.value);
  }
  return false;
}

export function validBilibiliAccountState(message) {
  if (message?.type !== 'bilibili-account-state') return false;
  const keys = ['version', 'type', 'status', 'qrUrl', 'userId', 'qualityCap', 'detail'];
  if (Object.keys(message).length !== keys.length) return false;
  if (message.version !== 1) return false;
  if (!['signed-out', 'waiting', 'scanned', 'signed-in', 'expired', 'failed'].includes(message.status))
    return false;
  if (typeof message.qrUrl !== 'string' || message.qrUrl.length > 2048) return false;
  if (typeof message.userId !== 'string' || message.userId.length > 32) return false;
  if (!BILIBILI_QUALITY_CODES.includes(message.qualityCap)) return false;
  if (typeof message.detail !== 'string' || message.detail.length > 128) return false;
  return true;
}

export function snapshot() {
  return {...state};
}

export function receive(message) {
  if (!validBilibiliAccountState(message)) return false;
  state.status = message.status;
  state.qrUrl = message.qrUrl;
  state.userId = message.userId;
  state.qualityCap = message.qualityCap;
  state.detail = message.detail;
  return true;
}

// The label a row shows: the state in one glance, including the quality ceiling
// the account unlocked. Takes the state explicitly rather than reading this
// module's copy -- the page keeps its own snapshot, and the two can differ for a
// frame while a save round-trips.
export function rowLabel(value) {
  const current = value || state;
  if (current.status === 'signed-in') {
    const label = qualityLabel(current.qualityCap);
    return label ? `\u5df2\u767b\u5f55 ${label}` : '\u5df2\u767b\u5f55';
  }
  if (current.status === 'waiting' || current.status === 'scanned') return '\u7b49\u5f85\u626b\u7801';
  return '\u672a\u767b\u5f55';
}
