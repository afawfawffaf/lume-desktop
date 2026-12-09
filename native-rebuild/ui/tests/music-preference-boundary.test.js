import test from 'node:test';
import assert from 'node:assert/strict';
import {stripForRenderer,isRendererSafe,RENDERER_PREFERENCE_VERSION} from '../music-preference-boundary.js';
import {DEFAULT_MUSIC_PREFERENCES,validMusicPreferences} from '../music-preference-values.js';

// The bundled lyric renderers only understand the contract version they were
// built with. These tests pin that boundary: if a field is added to the live
// record, or the bundle is rebuilt for a newer contract, one of them fails and
// points at music-preference-boundary.js.

test('live defaults are ahead of the renderer contract', () => {
  const live = DEFAULT_MUSIC_PREFERENCES;
  assert.ok(live.version > RENDERER_PREFERENCE_VERSION,
    'the live record should be newer than the bundled renderers; if this fails the boundary can be deleted');
  assert.equal(Object.hasOwn(live, 'lyricsVisible'), true,
    'lyricsVisible is the app-only field the boundary exists for');
  assert.equal(isRendererSafe(live), false, 'a live record is not safe for the bundles as-is');
});

test('stripForRenderer produces a record the bundles accept', () => {
  const reduced = stripForRenderer(DEFAULT_MUSIC_PREFERENCES);
  assert.equal(reduced.version, RENDERER_PREFERENCE_VERSION);
  assert.equal(Object.hasOwn(reduced, 'lyricsVisible'), false, 'app-only fields never cross the boundary');
  assert.equal(isRendererSafe(reduced), true);
  // The live validator is strict about unknown fields, so a reduced record must
  // still be valid there -- otherwise the receiver rejects it for another reason.
  assert.equal(validMusicPreferences(reduced), true);
});

test('stripForRenderer leaves the caller record untouched', () => {
  const live = {...DEFAULT_MUSIC_PREFERENCES};
  stripForRenderer(live);
  assert.equal(live.version, 4, 'the caller still owns the v4 record');
  assert.equal(live.lyricsVisible, true);
});

test('stripForRenderer passes a missing record straight through', () => {
  assert.equal(stripForRenderer(undefined), undefined);
  assert.equal(stripForRenderer(null), null);
});

test('every app-only field is accounted for', () => {
  // Adding a field to the live contract without teaching the boundary about it is
  // exactly the bug this module prevents. Compare the live key set with what the
  // boundary emits.
  const reduced = stripForRenderer(DEFAULT_MUSIC_PREFERENCES);
  const dropped = Object.keys(DEFAULT_MUSIC_PREFERENCES).filter(key => !Object.hasOwn(reduced, key));
  assert.deepEqual(dropped, ['lyricsVisible'],
    'update APP_ONLY_FIELDS in music-preference-boundary.js when the live contract gains a field');
});