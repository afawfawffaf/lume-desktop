import {t} from './localization.js';

// Independent fullscreen visibility preferences, never the widget settings.
export const MUSIC_COMPONENTS=Object.freeze([
  ['dock','Dock 栏','Dock','dock-toggle'],
  ['clock','时间','Clock','toggle'],
  ['calendar','日历','Calendar','calendar-toggle'],
  ['weather','天气','Weather','weather-toggle'],
  ['todayTodo','待办清单','To-do list','todayTodo-toggle'],
  ['almanac','黄历','Almanac','almanac-toggle'],
  ['performance','性能','Performance','performance-toggle'],
  ['spectrum','音频频谱','Audio spectrum','spectrum-toggle'],
  ['organizer','图标收纳','Icon organizer','organizer-toggle'],
  ['dynamicIsland','灵动岛','Dynamic Island',null],
  // 音乐卡片自己也是一个可独立控制的组件：全屏歌词时它可以单独压下去。
  // action 字段目前没有消费者（只按 id 走），这里留 null 以免和别处的
  // data-action="music-toggle"（桌面组件总开关）撞名。
  ['music','音乐','Music',null]
].map(([id,zh,en,action])=>Object.freeze({id,zh,en,action})));

export function musicComponentControls(state={}) {
  return MUSIC_COMPONENTS.map(({id,zh,en})=>{
    return {id,label:t(zh,en),enabled:state.components?.[id]!==false,
      pending:state.pending===true,error:state.error||''};
  });
}
export function validMusicComponentCommand(action,fields){
  if(action==='snapshot')return fields&&Object.keys(fields).length===0;
  return action==='setVisible'&&fields&&Object.keys(fields).length===2&&
    MUSIC_COMPONENTS.some(item=>item.id===fields.id)&&typeof fields.value==='boolean';
}
export function validMusicComponentState(value){
  return value&&value.version===1&&value.type==='music-components-state'&&Object.keys(value).length===4&&
    ['', 'save'].includes(value.error)&&value.components&&Object.keys(value.components).length===MUSIC_COMPONENTS.length&&
    MUSIC_COMPONENTS.every(item=>typeof value.components[item.id]==='boolean');
}
export function createMusicComponentControls({send,onChange}={}){
  let state={components:Object.fromEntries(MUSIC_COMPONENTS.map(item=>[item.id,true])),pending:false,error:''};
  return {
    get state(){return state;},
    load(){return send?.('snapshot',{});},
    toggle(id){
      if(state.pending||!MUSIC_COMPONENTS.some(item=>item.id===id))return false;
      state={...state,pending:true,error:''};onChange?.();
      if(send?.('setVisible',{id,value:!state.components[id]})===true)return true;
      state={...state,pending:false,error:'save'};onChange?.();return false;
    },
    receive(value){if(!validMusicComponentState(value))return false;
      state={...value,pending:false};onChange?.();return true;},
  };
}
