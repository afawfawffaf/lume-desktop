// Wire validation for the MV scope.
//
// The two surfaces (the desktop card and the music page) both send exactly the
// two frames below; anything else is dropped before it reaches the bridge. The
// shape mirrors music-background.js so the native parser has one grammar to
// accept.

const exact = (value, keys) =>
  value !== null && typeof value === 'object' && !Array.isArray(value) &&
  Object.keys(value).length === keys.length && keys.every(key => Object.hasOwn(value, key));

const MODES = Object.freeze(['background', 'window']);

// The command the page posts: postScoped adds version and scope, so only the
// action and its value are checked here.
export function validMusicMvCommand(action, fields) {
  if (action === 'setEnabled') {
    return exact(fields, ['value']) && typeof fields.value === 'boolean';
  }
  if (action === 'setMode') {
    return exact(fields, ['value']) && MODES.includes(fields.value);
  }
  // Independent-background verbs: pin freezes the current video, unpin releases
  // it, and pinQuery locks an unrelated search.
  if (action === 'pin' || action === 'unpin') {
    return exact(fields, []);
  }
  if (action === 'clearManual') {
    return exact(fields, []);
  }
  if (action === 'pinQuery') {
    return exact(fields, ['value']) && typeof fields.value === 'string' &&
      fields.value.length > 0 && fields.value.length <= 256;
  }
  // Detaching the picture into its own always-on-top window. Both verbs carry no
  // value: the shell owns the resulting state and reports it in the next frame.
  if (action === 'floatOn' || action === 'floatOff') {
    return exact(fields, []);
  }
  // The picker: list hits for a query, then pin the one the user chose.
  if (action === 'searchCandidates') {
    return exact(fields, ['value']) && typeof fields.value === 'string' &&
      fields.value.length > 0 && fields.value.length <= 256;
  }
  if (action === 'pinCandidate') {
    return exact(fields, ['value']) && typeof fields.value === 'string' &&
      /^BV[0-9A-Za-z]{10}$/.test(fields.value);
  }
  if (action === 'clearCandidates') {
    return exact(fields, []);
  }
  // Picture/audio alignment: seconds, positive moves the picture later. An MV's
  // own intro can be well over ten seconds away from the song's start.
  if (action === 'setOffset') {
    return exact(fields, ['value']) && typeof fields.value === 'number' &&
      Number.isFinite(fields.value) && fields.value >= -60 && fields.value <= 60;
  }
  return false;
}

// The state the shell sends back. `url` is a loopback lease the media server
// minted, never a CDN URL; the page only ever loads it in a <video> element.
export function validMusicMvMessage(message) {
  if (message?.type !== 'music-mv-state') return false;
  if (message.version !== 1) return false;
  if (typeof message.enabled !== 'boolean') return false;
  if (!MODES.includes(message.mode)) return false;
  if (typeof message.status !== 'string') return false;
  if (typeof message.url !== 'string') return false;
  // A loopback URL, or empty before anything resolved. Refusing other origins
  // keeps a compromised or stale frame from pointing the element elsewhere.
  if (message.url !== '' &&
      !/^http:\/\/127\.0\.0\.1:\d{1,5}\/[a-f0-9]{64}\/media\.(mp4|webm)$/.test(message.url))
    return false;
  // Independent-background fields are optional on the wire so an older shell
  // cannot make the whole frame invalid; when present they must be well typed.
  if (message.pinsCurrent !== undefined && typeof message.pinsCurrent !== 'boolean') return false;
  if (message.manualMv !== undefined && typeof message.manualMv !== 'boolean') return false;
  if (message.pinKind !== undefined && typeof message.pinKind !== 'string') return false;
  if (message.pinQuery !== undefined && typeof message.pinQuery !== 'string') return false;
  return true;
}
