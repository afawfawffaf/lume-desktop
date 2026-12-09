// Preferences cross a version boundary between the app and the lyric renderers.
//
// The renderer bundles under `reference/` and `reference-next/` are pre-built and
// carry a frozen copy of the preference contract from the moment they were built.
// They validate whatever they receive and throw on any field or version they do
// not know -- and a throw there tears down the whole stage, which looks like "this
// lyric style will not load".
//
// So every message that hands preferences to a renderer goes through this file.
//
// ADDING A FIELD? Add it to stripForRenderer below, in the same change. The live
// contract in music-preference-values.js may move ahead freely; what crosses this
// boundary must stay at the version the bundles understand.
import {validMusicPreferences} from './music-preference-values.js';

// The newest contract version the bundled renderers understand. Bump this only
// after rebuilding both renderer bundles from sources that know the newer fields.
export const RENDERER_PREFERENCE_VERSION = 3;

// Fields the live app added after the bundles were built. They are app-level
// presentation switches with no meaning inside a renderer, so dropping them is
// lossless for the renderer: it simply keeps drawing the way it always did.
const APP_ONLY_FIELDS = ['lyricsVisible'];

/**
 * Reduce a live preference record to the shape the bundled renderers accept.
 *
 * Returns the input unchanged when it is null/undefined, so callers can pass a
 * maybe-missing record straight through. Records older than the renderer contract
 * (v1/v2) are also passed through untouched: the bundles know how to migrate
 * those themselves, and rewriting their version here would strip the fields their
 * own migration path needs.
 */
export function stripForRenderer(value) {
  if (!value) return value;
  // Only a record newer than the contract needs reducing.
  if (!(Number.isInteger(value.version) && value.version > RENDERER_PREFERENCE_VERSION)) return value;
  const reduced = {...value};
  for (const field of APP_ONLY_FIELDS) delete reduced[field];
  reduced.version = RENDERER_PREFERENCE_VERSION;
  return reduced;
}

/**
 * True when a live record can be handed to a renderer as-is, i.e. it carries no
 * app-only field and already reports the version the bundles understand. Used by
 * tests, and by callers that want to skip a needless copy on the hot path.
 */
export function isRendererSafe(value) {
  if (!value || value.version !== RENDERER_PREFERENCE_VERSION) return false;
  if (APP_ONLY_FIELDS.some(field => Object.hasOwn(value, field))) return false;
  return validMusicPreferences(value);
}