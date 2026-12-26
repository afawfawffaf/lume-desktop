import {mountMusicView} from './music-view.js';
import {createMusicPreferences} from './music-preferences.js';
import {createMusicBackground,createMusicBackgroundCatalogQuery} from './music-background.js';
import {createMusicProviderAccount} from './music-provider-account.js';
import {createMusicOnline,musicOnlineError} from './music-online.js';
import {createMusicLibrary,lxSyncError} from './music-library.js';
import {createMusicDesktop} from './music-desktop.js';
import {createMusicComponentControls,musicComponentControls} from './music-component-controls.js';
import {createMusicFontQuery} from './music-font-query.js';
import {createMusicFontAssetQuery} from './music-font-asset-query.js';
import {createMusicFontAssets} from './music-font-assets.js';
import {musicCommand} from './music-runtime-state.js';
import {receive as receiveBilibiliAccount, snapshot as bilibiliAccountSnapshot} from './bilibili-account-protocol.js';

export function createMusicRuntime({
  bridge, content, showNotice, translate, getDefaultBackground, syncDesktopControls,
  initialDesktopState,initialViewState, onExitFullscreen, onImmersiveChange,
} = {}) {
  let musicViewState=initialViewState?{...initialViewState}:null, musicViewOpen=false, musicView=null, musicNativeVisible=null;
  // The view validates commands against the newest host snapshot. Each new
  // queue bumps the session, so a mount-time snapshot would reject every
  // later toggle/seek/next as "unavailable" while playback continues.
  let latestMusicState=null;
  let musicLyricsRequestKey='';
  // The B站 frame can arrive before the music view is mounted (the shell pushes
  // it every pump tick). Holding the snapshot here means a late mount still
  // paints the signed-in state instead of falling back to "未登录".
  let latestBilibili=null;
  const queryMusicFonts=createMusicFontQuery(bridge);
  const queryMusicBackgrounds=createMusicBackgroundCatalogQuery(bridge);
  const musicFontAssets=createMusicFontAssets();
  const musicFontAssetQuery=createMusicFontAssetQuery(bridge,{onAssets:assets=>{
    musicFontAssets.setAssets(assets);
    musicView?.refreshFontLabels();
  }});
  const queryAvailableMusicFonts=async options=>{
    const [system,imported]=await Promise.allSettled([queryMusicFonts(options),musicFontAssetQuery.load()]);
    if(options?.signal?.aborted)throw new DOMException('Font query cancelled','AbortError');
    const fonts=[...musicFontAssets.listAssets(),...(system.status==='fulfilled'?system.value:[])];
    if(!fonts.length && (system.status==='rejected'||imported.status==='rejected'))
      throw system.status==='rejected'?system.reason:imported.reason;
    return fonts;
  };
  const ensureMusicFont=(document,family,options)=>musicFontAssetQuery.loaded?
    musicFontAssets.ensureFont(document,family,options):
    musicFontAssetQuery.load().then(()=>musicFontAssets.ensureFont(document,family,options));
  const uploadMusicFont=async({signal}={})=>{
    const candidate=await musicFontAssetQuery.choose({signal});
    if(!candidate)return null;
    try {
      await musicFontAssets.ensureFont(content?.ownerDocument || globalThis.document,candidate.family,{signal});
      return candidate.family;
    } catch(error) {
      void musicFontAssetQuery.drop(candidate.id).catch(()=>{});
      throw error;
    }
  };
  const musicProviderAccount=createMusicProviderAccount({
    send:(action,fields)=>bridge.musicProviderAccount(action,fields),
  });
  const musicOnline=createMusicOnline({
    send:(action,fields)=>bridge.musicOnline(action,fields),
    cache:true,
    onChange:()=>refreshMusicLibrary(),
    // 本 fork：在线模块的错误不再弹提示。用户只用 LX 同步下来的本地曲库，
    // 未登录时任何在线请求都会失败，弹出“音乐平台返回的数据无法读取”
    // 只会干扰本地操作 —— 本地页的搜索早就改走本地了。
    onError:()=>{},
  });
  let lastResolverStatus='';
  const musicLibrary=createMusicLibrary({
    send:(action,fields)=>bridge.musicLibrary(action,fields),
    onProgress:sync=>musicView?.updateLxProgress(sync),
    onChange:()=>{
      refreshMusicLibrary();
      const status=musicLibrary.state.resolverStatus;
      if(status===lastResolverStatus)return;
      lastResolverStatus=status;
      if(status==='saved')showNotice?.('格式正确，解析服务地址已保存');
      else if(status==='cleared')showNotice?.('已清除音频解析服务');
      else if(status==='failed')showNotice?.('解析服务地址保存失败');
    },
    onError:error=>showNotice?.(lxSyncError(error)),
  });
  const musicDesktop=createMusicDesktop({
    send:(action,fields)=>bridge.musicDesktop(action,fields),
    onChange:value=>{syncDesktopControls?.(value);musicView?.updateDesktopControls?.();},
    onError:error=>showNotice?.(error==='smtc'
      ? '系统媒体控制暂不可用，应用内播放不受影响' : '桌面音乐组件操作失败，请重试'),
  });
  if(initialDesktopState?.type==='music-desktop-state')musicDesktop.receive(initialDesktopState);
  const componentControls=createMusicComponentControls({send:(action,fields)=>bridge.musicComponents?.(action,fields),
    onChange:()=>musicView?.updateDesktopControls?.()});
  const musicPreferences=createMusicPreferences({
    send:(action,fields)=>bridge.musicPreferences(action,fields),
    onChange:value=>musicView?.updatePreferences(value),
    onError:error=>showNotice?.(error==='load'
      ? translate?.('音乐设置读取失败','Could not load music settings')
      : translate?.('音乐设置保存失败，已恢复此前设置','Could not save music settings. Previous settings restored.')),
  });
  const musicBackground=createMusicBackground({
    send:(action,fields)=>bridge.musicBackground(action,fields),
    onChange:value=>musicView?.updateBackground(value),
    onError:error=>showNotice?.(error==='unsupported'
      ? translate?.('不支持此背景文件','Unsupported background file')
      : error==='too-large' ? translate?.('背景文件过大','Background file is too large')
      : error==='load' ? translate?.('音乐背景读取失败','Could not load music background')
      : error==='conflict' ? translate?.('音乐背景已更改，请重试','Music background changed. Please try again.')
      : translate?.('音乐背景保存失败，已保留此前背景','Could not save music background. Previous background retained.')),
  });
  musicProviderAccount.subscribe(value=>musicOnline.accounts(value));

  function musicLibraryView() {
    const local=musicLibrary.state;
    return {...musicOnline.snapshot(),localTracks:local.tracks,localTotal:local.total,nativeLocalSearch:true,
      localOffset:local.offset,localMore:local.offset+local.tracks.length<local.total,
      localError:local.error===local.sync?.error?'':local.error,localLoading:local.pending,
      // 本 fork：同步状态与歌单列表随数据一起送。
      // updateLibrary 读的是这个对象，不是 pageLibrary()，
      // 少了这两个字段页面就看不到同步进度，也弹不出歌单选择框。
      localSyncing:local.sync?.active===true,
      localSync:local.sync??null,
      lxLists:local.lists??null};
  }
  function refreshMusicLibrary(){musicView?.updateLibrary(musicLibraryView());}
  function sendMusic(action,fields={},musicState) {
    const command=musicCommand(action,fields,musicState);
    if(!command)return false;
    const {version:_version,scope:_scope,action:wireAction,...payload}=command;
    return bridge.music(wireAction,payload);
  }
  function open(musicState) {
    if(musicViewOpen)return;
    musicViewOpen=true;
    sendMusic('open',{},musicState);
    sendMusic('load-home',{},musicState);
    musicPreferences.load();
    musicBackground.load();
    musicProviderAccount.load();
    musicOnline.setVisible(true);
    musicLibrary.setVisible(true);
    musicLibrary.load();
    if(!musicDesktop.state.pending)musicDesktop.load();
    componentControls.load();
  }
  function close(musicState) {
    const captured=musicView?.captureView();
    if(captured)musicViewState=captured;
    musicView?.dispose();
    musicView=null;
    musicOnline.setVisible(false);
    musicLibrary.setVisible(false);
    musicLibrary.releasePageData();
    if(!musicViewOpen)return;
    sendMusic('close',{},musicState);
    musicViewOpen=false;
    musicLyricsRequestKey='';
    musicNativeVisible=null;
    return musicViewState;
  }
  function render(musicState) {
    latestMusicState=musicState;
    open(musicState);
    if(musicView)musicView.update(musicState,{syncClock:false});
    else musicView=mountMusicView(content,{
      snapshot:musicState,providerAccount:musicProviderAccount,library:musicLibraryView(),
      online:musicOnline,localLibrary:musicLibrary,desktopControls:musicDesktop,
      getComponentControls:()=>musicComponentControls(componentControls.state),onComponentToggle:id=>componentControls.toggle(id),
      onDesktopBack:()=>closeAndNavigate?.(),onExitFullscreen,onImmersiveChange,
      queryFonts:queryAvailableMusicFonts,getFontLabel:family=>musicFontAssets.labelFor(family),
      ensureFont:ensureMusicFont,onFontUpload:uploadMusicFont,queryBackgrounds:queryMusicBackgrounds,
      onBackgroundSelect:id=>musicBackground.select(id),viewState:musicViewState,
      send:(action,fields)=>sendMusic(action,fields,latestMusicState||musicState),
      sendMv:(action,fields)=>bridge.musicMv?.(action,fields),
      sendBilibili:(action,fields)=>bridge.bilibiliAccount?.(action,fields),
      onImport:files=>bridge.musicDropFiles(files),onNotice:text=>showNotice?.(text),
      preferences:musicPreferences.snapshot(),onPreferencePreview:patch=>musicPreferences.preview(patch),
      onPreferenceCommit:patch=>musicPreferences.commit(patch),background:musicBackground.snapshot(),
      bilibili:latestBilibili||bilibiliAccountSnapshot(),
      defaultBackground:getDefaultBackground?.(),
      onBackgroundAction:action=>action==='choose'?musicBackground.choose():
        action==='clear'&&musicBackground.clear(),
    });
  }
  let closeAndNavigate=null;
  return {
    setViewState(next){musicViewState={...next};musicView?.navigate(musicViewState);},
    setCloseAndNavigate(callback){closeAndNavigate=callback;},
    render,
    close,
    setVisible(visible,musicState) {
      musicView?.setVisible(visible);
      musicOnline.setVisible(musicViewOpen&&visible);
      musicLibrary.setVisible(musicViewOpen&&visible);
      if(musicViewOpen&&musicNativeVisible!==visible) {
        musicNativeVisible=visible;
        if(!visible)musicLyricsRequestKey='';
        sendMusic('visibility',{visible},musicState);
      }
    },
    receive(message) {
      if(message.type==='music-preferences-state')return musicPreferences.receive(message);
      if(message.type==='music-background-state')return musicBackground.receive(message);
      if(message.type==='music-provider-account-state')return musicProviderAccount.receive(message);
      if(message.type==='music-online-state')return musicOnline.receive(message);
      if(message.type==='music-library-state'||message.type==='music-library-progress')return musicLibrary.receive(message);
      if(message.type==='music-desktop-state')return musicDesktop.receive(message);
      if(message.type==='music-components-state')return componentControls.receive(message);
      // The MV layer is its own scope: the shell pushes it whenever the pin, the
      // resolved URL or the mode changes, and the view owns nothing of it.
      if(message.type==='music-mv-state'){musicView?.updateMv?.(message);return true;}
      // B站扫码登录：只影响 MV 画质。开着面板时由视图负责重绘，关着则只留状态。
      if(message.type==='bilibili-account-state'){
        if(!receiveBilibiliAccount(message))return false;
        latestBilibili=bilibiliAccountSnapshot();
        musicView?.updateBilibili?.(latestBilibili);
        return true;
      }
      if(['music-fonts-state','music-font-assets-state','music-background-catalog'].includes(message.type))return true;
      return false;
    },
    updateMusicState(next){latestMusicState=next;musicView?.update(next);},
    updateDefaultBackground(media){musicView?.updateDefaultBackground?.(media);},
    desktopState(){return musicDesktop.state;},
    updateComponentControls(){musicView?.updateDesktopControls?.();},
    setDesktopEnabled(value){return musicDesktop.setEnabled(value);},
    dispose() {
      close();
      musicProviderAccount.dispose();
      musicOnline.dispose();
      musicLibrary.dispose();
      musicDesktop.dispose();
      musicBackground.dispose();
      musicFontAssetQuery.dispose();
      musicFontAssets.dispose();
    },
  };
}
