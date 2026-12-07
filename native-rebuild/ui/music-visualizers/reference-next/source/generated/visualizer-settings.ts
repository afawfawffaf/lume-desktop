import {DEFAULT_SMART_BEAT_SETTINGS} from 'E:/ceshi/third-party/folia-major/src/types.ts';
import {DEFAULT_LYRIC_RENDER_QUALITY} from 'E:/ceshi/third-party/folia-major/src/utils/lyricRenderQuality.ts';
// Lume has no Folia visualizer settings store; renderers see the default settings.
// lyricRenderQuality joined the store upstream (issue #929): every style reads it
// through useLyricRenderQuality, and a missing field resolves to undefined.scale.
// visualizerMode/opacity and the setters are only touched by the settings panel,
// which Lume does not bundle; the state stays a plain frozen object.
const state = {smartBeat: DEFAULT_SMART_BEAT_SETTINGS,lyricRenderQuality:DEFAULT_LYRIC_RENDER_QUALITY};
export const useVisualizerSettingsStore = selector => selector ? selector(state) : state;
useVisualizerSettingsStore.getState = () => state;
useVisualizerSettingsStore.subscribe = () => () => {};