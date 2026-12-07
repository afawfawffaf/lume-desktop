// No separated vocal stem exists in Lume: every track reports no vocal
// envelope, the upstream path for a track without one. Nebbia's rain-with-vocals
// mode falls back to band data (nebbiaHits checks env before using it).
export const VOCAL_FPS = 50;
export interface VocalEnvelope { fps: number; db: Float32Array; top: number; onsets: Uint32Array; from?: number; }
export const getVocalEnvelope = (key) => null;
export const rememberVocalEnvelope = async () => undefined;
export const loadStoredVocalEnvelope = async () => null;