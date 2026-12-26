// 本 fork：本地列表每页多少首。
const PAGE_SIZE=100;
const LOAD_LIMIT=4096;
const exact=(value,keys)=>value && typeof value==='object' && !Array.isArray(value) &&
  Object.keys(value).length===keys.length && keys.every(key=>Object.hasOwn(value,key));
const integer=(value,min,max)=>Number.isSafeInteger(value)&&value>=min&&value<=max;
const text=(value,max)=>typeof value==='string'&&value.length<=max&&!/[\u0000-\u001f\u007f]/.test(value);
const displayText=value=>typeof value==='string'&&value.length<=512&&new TextEncoder().encode(value).length<=512&&
  !/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f]/.test(value);
const id=value=>text(value,96)&&/^local-\d+$/.test(value);
const artwork=value=>{
  if(value==='')return true;
  // The media server mints cover leases at /<64-hex>/cover.png and video leases at
  // /<64-hex>/media.mp4; only a loopback lease of either shape is acceptable here.
  const match=typeof value==='string'&&value.match(/^http:\/\/127\.0\.0\.1:([1-9]\d{0,4})\/[a-f0-9]{64}\/(?:media|cover)\.(?:png|jpg|jpeg|webp)$/);
  return !!match&&Number(match[1])<=65535;
};

export function validMusicLibraryCommand(action,fields) {
  if(action==='snapshot')return exact(fields,[]);
  // 本 fork：page 可带可选的 query，在整库上匹配。
  if(action==='page')return (exact(fields,['offset','limit'])||exact(fields,['offset','limit','query']))&&
    integer(fields.offset,0,65536)&&integer(fields.limit,1,4096)&&
    (fields.query===undefined||text(fields.query,128));
  if(action==='visibility')return exact(fields,['visible'])&&typeof fields.visible==='boolean';
  // 本 fork 新增：LX 歌单同步与文件夹导入都是无参命令。
  if(action==='sync-lx'||action==='import-folder'||action==='list-lists'||action==='choose-lx-folder')return exact(fields,[]);
  // 本 fork：选定歌单后开始同步。
  if(action==='sync-lx-list'||action==='sync-lx-lyrics')return (
    exact(fields,['id']) || (action==='sync-lx-list' && (exact(fields,['id','quality']) ||
      (exact(fields,['id','quality','checkLibrary']) && typeof fields.checkLibrary==='boolean')) &&
      ['auto','128k','320k','flac'].includes(fields.quality))) && text(fields.id,128) && fields.id.length>0;
  if(action==='set-lx-resolver')return exact(fields,['resolver'])&&text(fields.resolver,2048);
  return ['play','enqueue','insertNext','remove'].includes(action)&&exact(fields,['id'])&&id(fields.id);
}
export function validMusicLibraryMessage(message) {
  if(message?.type==='music-library-progress')return exact(message,['version','type','revision','sync']) &&
    message.version===1 && integer(message.revision,0,Number.MAX_SAFE_INTEGER) &&
    validLibrarySync(message.sync) && message.sync.active && !message.sync.result;
  // 本 fork 新增可选 sync 字段。注意 exact() 要求字段数完全相等，
  // 所以不能把它混在固定列表里：后端只在同步时附带它。
  // 本 fork 新增可选 sync / lists 字段。注意 exact() 要求字段数完全相等，
  // 所以不能把它们混进固定列表：后端只在需要时附带。
  const base = ['version','type','revision','loaded','error','total','offset','limit','tracks'];
  const keys = [...base];
  if (message && Object.hasOwn(message, 'sync')) keys.push('sync');
  if (message && Object.hasOwn(message, 'lists')) keys.push('lists');
  if (message && Object.hasOwn(message, 'lxResolver')) keys.push('lxResolver');
  const optionalSync = message?.sync === undefined || validLibrarySync(message.sync);
  // 歌单列表：{error?, lists:[{id,name,songs}]}
  const optionalLists = message?.lists === undefined || validLibraryLists(message.lists);
  return exact(message, keys) &&
    optionalSync &&
    optionalLists &&
    (message.lxResolver===undefined||text(message.lxResolver,2048)) &&
    message.version===1&&message.type==='music-library-state'&&integer(message.revision,0,Number.MAX_SAFE_INTEGER)&&
    typeof message.loaded==='boolean'&&text(message.error,128)&&integer(message.total,0,4096)&&
    integer(message.offset,0,65536)&&integer(message.limit,1,4096)&&Array.isArray(message.tracks)&&
    message.tracks.length<=message.limit&&new Set(message.tracks.map(track=>track.id)).size===message.tracks.length&&
    message.tracks.every(track=>{
      const fields=['id','title','artist','album','source','artwork','duration','available','error'];
      if(track && Object.hasOwn(track,'recordingId')){
        if(!id(track.recordingId)||!text(track.versionLabel,64))return false;
        fields.push('recordingId','versionLabel');
      }
      return exact(track,fields)&&
      id(track.id)&&['title','artist','album'].every(key=>displayText(track[key]))&&track.source===''&&artwork(track.artwork)&&
      Number.isFinite(track.duration)&&track.duration>=0&&track.duration<=1e9&&
      typeof track.available==='boolean'&&text(track.error,128);
    });
}
// 本 fork：LX 歌单列表的结构校验。
function validLibraryLists(value) {
  if (!value || typeof value !== 'object' || Array.isArray(value)) return false;
  const keys = Object.keys(value);
  if (!keys.every(key => ['error', 'lists'].includes(key))) return false;
  if (value.error !== undefined && !text(value.error, 128)) return false;
  if (value.lists !== undefined) {
    if (!Array.isArray(value.lists) || value.lists.length > 200) return false;
    if (!value.lists.every(row => row && typeof row === 'object' && !Array.isArray(row) &&
      Object.keys(row).length === 3 && typeof row.id === 'string' && row.id.length > 0 &&
      row.id.length <= 128 && typeof row.name === 'string' && row.name.length <= 200 &&
      Number.isInteger(row.songs) && row.songs >= 0)) return false;
  }
  return true;
}
// 同步进度：active 表示 helper 正在跑，stage/done/total 供页面显示进度。
export function validLibrarySync(sync) {
  const keys=['active','stage','done','total'];
  if(sync&&Object.hasOwn(sync,'activity')){
    if(!displayText(sync.activity))return false;
    keys.push('activity');
  }
  if(sync&&Object.hasOwn(sync,'result'))keys.push('result');
  if(sync&&Object.hasOwn(sync,'error'))keys.push('error');
  return exact(sync,keys) && (sync.result===undefined||validLxSyncResult(sync.result)) &&
    (sync.error===undefined||text(sync.error,128)) &&
    typeof sync.active==='boolean' &&
    text(sync.stage,32) && integer(sync.done,0,100000) && integer(sync.total,0,100000);
}
export const lxReasons = Object.freeze({
  'lyric-missing':'未找到匹配歌词','lyric-failed':'歌词写入失败','audio-failed':'音频传输失败',
  'audio-noid':'缺少歌曲标识','audio-resolve':'未获取到下载地址','audio-invalid':'音频格式或完整性异常',
  'audio-duration':'时长与歌单不符','audio-quality':'未达到指定音质','audio-write':'无法保存文件',
  'missing-ffprobe':'找不到 ffprobe，无法校验音频'
});
export function validLxSyncResult(value) {
  const keys=['ok','fail','skip','noid','converted','lyrics','details'];
  if(value && Object.hasOwn(value,'inLibrary')){
    if(!integer(value.inLibrary,0,value.skip))return false;
    keys.push('inLibrary');
  }
  if(value && Object.hasOwn(value,'quality')){
    keys.push('quality');
    if(!Array.isArray(value.quality)||value.quality.length>8||!value.quality.every(item=>
      exact(item,['format','count','low','high']) && text(item.format,16) && integer(item.count,1,100000) &&
      integer(item.low,0,100000) && integer(item.high,item.low,100000)))return false;
  }
  return exact(value,keys)&&
    ['ok','fail','skip','noid','converted'].every(key=>integer(value[key],0,100000))&&
    exact(value.lyrics,['saved','present','missing','failed','skipped'])&&
    Object.values(value.lyrics).every(count=>integer(count,0,100000))&&
    Array.isArray(value.details)&&value.details.length<=20&&value.details.every(detail=>
      exact(detail,['title','reason'])&&displayText(detail.title)&&
      typeof detail.reason==='string'&&Object.hasOwn(lxReasons,detail.reason));
}
export function lxSyncSummary(sync) {
  if(sync?.error)return `同步未完成：${lxSyncError(sync.error)}`;
  const r=sync?.result;
  if(!validLxSyncResult(r))return '同步已结束';
  const l=r.lyrics;
  const failures=r.fail+r.noid;
  const lyrics=`歌词新增 ${l.saved} 首，已有 ${l.present} 首，未找到 ${l.missing} 首，写入失败 ${l.failed} 首，无可用音频 ${l.skipped} 首。`;
  return sync.stage==='lyrics'?lyrics:`音频新增 ${r.ok} 首，跳过 ${r.skip} 首${r.inLibrary?`（其他目录已有 ${r.inLibrary} 首）`:''}，失败 ${failures} 首。${lyrics}`;
}
export function lxSyncError(error) {
  return ({'missing-lx-db':'未找到 LX 数据库，请先安装并打开 LX',
    'missing-python':'未找到 Python 运行环境','no-resolver':'尚未配置音频解析服务，可选择“只同步歌词”',
    'no-playlist':'歌单为空或不存在','sync-failed':'同步进程异常退出','sync-incomplete':'同步进程未返回结果',
    'invalid-lx-db':'LX 数据库版本不兼容或文件损坏', 'cancelled':'已取消选择',
    'output-unavailable':'音乐目录不可写，请选择其他文件夹',
    'folder-save-failed':'无法保存同步文件夹，请检查当前用户设置的写入权限',
    'resolver-save-failed':'解析服务地址无效或无法保存，请检查地址格式和程序目录权限',
    'audio-name-conflict':'已有同名音频无法区分版本，已停止以避免重复下载；请先核对文件名',
    'invalid-audio-index':'音频同步记录损坏或不可写，已停止以避免重复下载；请检查目录权限并保留原记录',
    'unavailable':'同步暂不可用'})[error]||error;
}
export function createMusicLibrary({send,onChange,onError,onProgress}={}) {
  let state={tracks:[],total:0,offset:0,limit:PAGE_SIZE,loaded:false,error:'',pending:false,lists:null,lxResolver:'',resolverStatus:''};
  let resolverRequest=null;
  let revision=-1,visible=false,disposed=false,pageQuery='';
  const emit=()=>onChange?.({...state,tracks:[...state.tracks]});
  function post(action,fields={}) {
    if(disposed||!validMusicLibraryCommand(action,fields))return false;
    if(action!=='visibility'){state={...state,pending:true,error:'',
      ...(action==='list-lists'?{lists:null}:{})};emit();}
    try {if(send?.(action,fields)===true)return true;}catch{}
    state={...state,pending:false,error:'unavailable'};emit();onError?.(state.error);return false;
  }
  return {
    get state(){return {...state,tracks:[...state.tracks]};},
    load:()=>post('snapshot'),
    // 本 fork 新增：LX 歌单同步与文件夹导入。
    importFolder:()=>post('import-folder'),
    syncLx:()=>post('sync-lx'),
    // 本 fork：列出 LX 里的歌单，以及按选定歌单同步。
    listLists:()=>post('list-lists'),
    chooseLxFolder:()=>post('choose-lx-folder'),
    syncLxList:(id,quality='auto',checkLibrary=true)=>post('sync-lx-list',{id,quality,checkLibrary}),
    syncLxLyrics:id=>post('sync-lx-lyrics',{id}),
    setLxResolver(resolver) {
      if(disposed||!validMusicLibraryCommand('set-lx-resolver',{resolver}))return false;
      resolverRequest=resolver;
      state={...state,pending:true,error:'',resolverStatus:'saving'};emit();
      try {if(send?.('set-lx-resolver',{resolver})===true)return true;}catch{}
      resolverRequest=null;state={...state,pending:false,error:'unavailable',resolverStatus:'failed'};
      emit();onError?.(state.error);return false;
    },
    // 本 fork：每页 100 首，分页条固定在底部随时可点。
    // Load the bounded local library once. The view sorts the whole result
    // before slicing it into 100-song pages, so sorting never stops at a page.
    page:(_offset,query='')=>{pageQuery=query;return post('page',query?{offset:0,limit:LOAD_LIMIT,query}:{offset:0,limit:LOAD_LIMIT});},
    play:id=>post('play',{id}),
    enqueue:(id,next=false)=>post(next?'insertNext':'enqueue',{id}),
    remove:id=>post('remove',{id}),
    setVisible(value) {
      if(disposed||visible===(value===true))return;
      visible=value===true;
      post('visibility',{visible});
      if(!visible){state={...state,pending:false,tracks:state.tracks.map(track=>({...track,artwork:''}))};emit();}
      // 本 fork：封面租约在隐藏时会被回收，回到前台后主动重取一次完整页。
      else if(state.loaded)post('page',pageQuery?{offset:0,limit:LOAD_LIMIT,query:pageQuery}:{offset:0,limit:LOAD_LIMIT});
    },
    releasePageData() {
      if(disposed)return;
      if(visible)this.setVisible(false);
      if(!state.loaded&&!state.tracks.length&&!state.total&&!state.error&&!state.pending)return;
      state={...state,tracks:[],total:0,offset:0,loaded:false,error:'',pending:false};
      emit();
    },
    receive(message) {
      if(disposed||!validMusicLibraryMessage(message)||message.revision<=revision)return false;
      revision=message.revision;
      if(message.type==='music-library-progress'){
        const started=state.sync?.active!==true;
        state.sync=message.sync;
        if(started)emit();
        else onProgress?.(message.sync);
        return true;
      }
      const {tracks,total,offset,limit,loaded,error,sync,lists,lxResolver}=message;
      // A running sync only disables LX actions. Reading and playing local tracks remains available.
      // lists 只在「读取歌单」这一轮出现；没有它时保留上一份，
      // 否则同步过程中的状态更新会把手上的选择框清空。
      const nextLists=lists===undefined?state.lists:lists;
      let resolverStatus=state.resolverStatus;
      if(resolverRequest!==null) {
        if(error) {resolverStatus='failed';resolverRequest=null;}
        else if(lxResolver!==undefined&&lxResolver===resolverRequest) {
          resolverStatus=lxResolver?'saved':'cleared';resolverRequest=null;
        }
      }
      state={tracks,total,offset,limit,loaded,error,pending:resolverRequest!==null,sync:sync??null,lists:nextLists??null,
        lxResolver:lxResolver===undefined?state.lxResolver:lxResolver,resolverStatus};
      emit();
      if(error)onError?.(error);
      return true;
    },
    dispose(){if(disposed)return;this.setVisible(false);disposed=true;state={...state,tracks:[]};},
  };
}
