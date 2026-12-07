// The newer Folia renderers share the reference stage protocol; only the mode list differs.
export {preferenceSnapshot,EMPTY_ANALYSIS,analysisSnapshot,applyAnalysis,localArtwork} from '../../reference/src/protocol.js';
import {createStateReducer as createReferenceStateReducer} from '../../reference/src/protocol.js';
export const MODES=Object.freeze(['cappella','diorama','pendolo','tempera','claddagh','nebbia','hanabi','still']);

export function createStateReducer(prepareLines) {
  const reducer=createReferenceStateReducer(prepareLines);
  let externalBackground=false;
  let desktopSurface=false;
  return {
    get state(){return {...reducer.state,externalBackground,desktopSurface};},
    update(delta){
      if(delta.externalBackground!==undefined&&typeof delta.externalBackground!=='boolean')throw new TypeError('Invalid external background');
      if(delta.desktopSurface!==undefined&&typeof delta.desktopSurface!=='boolean')throw new TypeError('Invalid desktop surface');
      const changed=(delta.externalBackground!==undefined&&delta.externalBackground!==externalBackground)||
        (delta.desktopSurface!==undefined&&delta.desktopSurface!==desktopSurface);
      const result=reducer.update(delta);
      if(delta.externalBackground!==undefined)externalBackground=delta.externalBackground;
      if(delta.desktopSurface!==undefined)desktopSurface=delta.desktopSurface;
      return {state:{...result.state,externalBackground,desktopSurface},structural:result.structural||changed};
    },
  };
}

export function acceptsMessage(event,parent,origin,mode) {
  return parent!==globalThis && event.source===parent && origin!=='null' && event.origin===origin &&
    event.data?.type==='lume-lyric-stage' && MODES.includes(event.data.mode) &&
    event.data.mode===mode && event.data.state!==null && typeof event.data.state==='object' &&
    !Array.isArray(event.data.state);
}
