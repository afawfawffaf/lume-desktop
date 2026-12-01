import {DEFAULT_SMART_BEAT_SETTINGS} from 'D:/_Lume/work/build-artifacts/folia-build-source/src/types.ts';
// Lume has no Folia visualizer settings store; renderers see the default settings.
const state = {smartBeat: DEFAULT_SMART_BEAT_SETTINGS};
export const useVisualizerSettingsStore = selector => selector ? selector(state) : state;
useVisualizerSettingsStore.getState = () => state;
useVisualizerSettingsStore.subscribe = () => () => {};