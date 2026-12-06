import {escapeHTML as h,toggle} from './dom.js';
import {settingsFrame,settingsSelect,syncSettingsSelect,syncSettingsControlBusy} from './settings-frame.js';
import {t} from './localization.js';
import {settingsRange,syncSettingsRange} from './settings-range.js';
import {shortcutFromEvent,shortcutLabel,validRadialShortcut} from './radial.js';

// The control center at the Dock's right end (protocol key "systemTray"), paired with dock::SystemTrayAvailable.
const systemTrayAvailable=true;

const materials=()=>[['liquid-glass',t('液态玻璃','Liquid glass')],['frosted-glass',t('磨砂玻璃','Frosted glass')],['none',t('无','None')]];
export const dockSummonShortcutDefault=2093;
export const dockSummonModeDefault='shortcut';
export const validDockSummonMode=mode=>mode==='shortcut'||mode==='edge';
export const dockIconScales=Array.from({length:71},(_,index)=>50+index);
export const dockPositions=Array.from({length:101},(_,index)=>index);
export const dockBottomOffsets=Array.from({length:161},(_,index)=>index);
export const dockIconSpacings=Array.from({length:21},(_,index)=>4+index);
const busy=state=>['loading','saving'].includes(state.dockStatus);
const count=value=>Number.isSafeInteger(value)&&value>=0&&value<=1000;
const rangeControl=(id,label,value,min,max,unit,disabled)=>{
  const key={'dock-icon-scale':'iconScale','dock-bottom-offset':'bottomOffset','dock-icon-spacing':'iconSpacing',
    'dock-launchpad-scale':'launchpadScale','dock-launchpad-icon-scale':'launchpadIconScale'}[id];
  return settingsRange(id,label,Number(value),min,max,unit,disabled,'dock',key);
};
const inRange=(value,min,max)=>Number.isInteger(value)&&value>=min&&value<=max;

export function validDockState(message) {
  const keys=['version','type','enabled','running','material','reflection','systemTray','iconScale','position','bottomOffset','iconSpacing','pinned','added',
    'materialStatus','loadStatus','error','result','saved'];
  const optional=['showRunning','visibleItems','layersVisible','missingIcons','iconCachePaths','launchpadScale','launchpadIconScale','launchpadMaximized','launchpadRemoved',
    'summonEnabled','summonMode','summonShortcutCode','summonHotkeyRegistered'];
  return !!message&&typeof message==='object'&&!Array.isArray(message)&&
    keys.every(key=>Object.hasOwn(message,key))&&Object.keys(message).every(key=>keys.includes(key)||optional.includes(key))&&
    message.version===1&&message.type==='dock-state'&&
    ['enabled','running','saved','reflection','systemTray'].every(key=>typeof message[key]==='boolean')&&
    (!Object.hasOwn(message,'showRunning')||typeof message.showRunning==='boolean')&&
    (!Object.hasOwn(message,'summonEnabled')||typeof message.summonEnabled==='boolean')&&
    (!Object.hasOwn(message,'summonMode')||validDockSummonMode(message.summonMode))&&
    (!Object.hasOwn(message,'summonHotkeyRegistered')||typeof message.summonHotkeyRegistered==='boolean')&&
    (message.summonShortcutCode===undefined||validDockSummonShortcut(message.summonShortcutCode))&&
    ['liquid-glass','frosted-glass','none'].includes(message.material)&&inRange(message.iconScale,50,120)&&
    (message.launchpadScale===undefined||inRange(message.launchpadScale,60,140))&&
    (message.launchpadIconScale===undefined||inRange(message.launchpadIconScale,50,120))&&
    (message.launchpadMaximized===undefined||typeof message.launchpadMaximized==='boolean')&&
    (message.launchpadRemoved===undefined||count(message.launchpadRemoved))&&
    inRange(message.position,0,100)&&inRange(message.bottomOffset,0,160)&&inRange(message.iconSpacing,4,24)&&
    count(message.pinned)&&count(message.added)&&
    (message.visibleItems===undefined||count(message.visibleItems)) &&
    (message.layersVisible===undefined||typeof message.layersVisible==='boolean') &&
    (message.missingIcons===undefined||count(message.missingIcons)) &&
    (message.iconCachePaths===undefined||inRange(message.iconCachePaths,0,256)) &&
    ['inactive','native-ready','native-starting','transparent-fallback'].includes(message.materialStatus)&&
    ['fresh','loaded','recovered','failed'].includes(message.loadStatus)&&
    ['','runtime','save','rollback','launchpad','collection-popup','limit'].includes(message.error)&&['snapshot','applied'].includes(message.result)&&
    (!message.saved||(message.result==='applied'&&message.error===''&&message.loadStatus==='loaded'));
}

export function validDockSummonShortcut(code) {
  if(code===0)return true;
  if(!validRadialShortcut(code))return false;
  const modifiers=Math.floor(code/256),control=!!(modifiers&2),alt=!!(modifiers&1),win=!!(modifiers&8);
  const key=code%256;
  return (control||alt||win)&&key!==123&&!(win&&[68,69,76,82].includes(key))&&
    !(win&&key===9)&&!(alt&&key===115)&&!(control&&!!(modifiers&4)&&key===27);
}

export function dockSummonShortcutFromEvent(event) {
  const code=shortcutFromEvent(event);
  return code!==null&&validDockSummonShortcut(code)?code:null;
}

const summonLabel=code=>shortcutLabel(code)||t('点击设置快捷键','Click to set shortcut');
const usesSummonShortcut=dock=>dock.summonEnabled&&(dock.summonMode??dockSummonModeDefault)==='shortcut';
const summonConflict=state=>state.dock.enabled&&usesSummonShortcut(state.dock)&&state.dock.summonShortcutCode&&
  !busy(state)&&state.dock.summonHotkeyRegistered===false?t('快捷键不可用，请换一组','Shortcut unavailable. Choose another.') : '';
function summonShortcutRow(state){
  const {summonShortcutCode:code}=state.dock, visible=usesSummonShortcut(state.dock), disabled=busy(state)||!visible;
  const clear=t('清除快捷键','Clear shortcut'),error=summonConflict(state);
  return `<div class="setting-row dock-summon-shortcut-row"${visible?'':' hidden'}><label for="dock-summon-key">${t('唤出快捷键','Summon shortcut')}</label>`+
    `<div class="dock-shortcut-field"><button id="dock-summon-key" class="dock-shortcut-record" type="button" data-dock-summon-shortcut aria-pressed="false" aria-describedby="dock-key-error" ${code?'':'data-empty'} ${disabled?'disabled':''}>${h(summonLabel(code))}</button>`+
    `<button type="button" class="dock-shortcut-clear" data-action="dock-summon-clear" title="${h(clear)}" aria-label="${h(clear)}" ${code?'':'hidden'} ${disabled?'disabled':''}><span aria-hidden="true">×</span></button></div>`+
    `<span id="dock-key-error" class="dock-shortcut-error" data-dock-summon-status role="status" ${error?'':'hidden'}>${h(error)}</span></div>`;
}
function summonModeRows(dock,disabled){
  const mode=dock.summonMode??dockSummonModeDefault;
  const options=[['shortcut',t('快捷键唤出','Keyboard shortcut')],['edge',t('滑动唤出','Screen edge')]];
  return `<div class="setting-row dock-summon-mode-row" data-dock-summon-mode-row${dock.summonEnabled?'':' hidden'}>`+
    `<label id="dock-summon-mode-label">${t('唤出方式','Summon method')}</label>`+
    `<div class="dock-summon-segments" role="group" aria-labelledby="dock-summon-mode-label">${options.map(([value,label])=>
      `<button type="button" data-dock-summon-mode="${value}" aria-pressed="${mode===value}" ${disabled||!dock.summonEnabled?'disabled':''}>${label}</button>`).join('')}</div></div>`+
    `<p class="dock-summon-edge-hint" data-dock-summon-edge-hint${dock.summonEnabled&&mode==='edge'?'':' hidden'}>${t('鼠标滑到 Dock 所在的屏幕底边即可唤出。','Move the pointer to the bottom screen edge where the Dock sits to show it.')}</p>`;
}

export function mountDockSummonShortcut(root,{getState,onShortcut,onCaptureChange}) {
  let active=null,candidate=null;
  const feedback=text=>{
    const status=root.querySelector('[data-dock-summon-status]');
    if(status){status.textContent=text;status.hidden=!text;}
  };
  const cancel=()=>{
    const wasActive=active!==null;
    if(active){active.setAttribute('aria-pressed','false');active.textContent=summonLabel(getState().dock.summonShortcutCode);}
    active=null;candidate=null;feedback(summonConflict(getState()));
    if(wasActive)onCaptureChange?.(false);
  };
  const start=()=>{
    cancel();
    const state=getState();
    const recorder=root.querySelector('[data-dock-summon-shortcut]');
    if(!recorder||busy(state)||!usesSummonShortcut(state.dock))return false;
    recorder.focus();
    if(root.ownerDocument.activeElement!==recorder)return false;
    active=recorder;recorder.setAttribute('aria-pressed','true');
    recorder.textContent=t('按下组合键','Press shortcut');feedback('');
    onCaptureChange?.(true);return true;
  };
  const click=event=>{if(event.target.closest('[data-dock-summon-shortcut]'))start();};
  const keydown=event=>{
    if(!active||event.target!==active||root.ownerDocument.activeElement!==active)return;
    if(busy(getState())){cancel();return;}
    event.preventDefault();event.stopPropagation();
    if(event.key==='Escape'){cancel();return;}
    if(event.repeat||['Alt','Control','Shift','Meta'].includes(event.key))return;
    const code=dockSummonShortcutFromEvent(event);
    candidate=code===null?null:{key:event.code,code};
    feedback(code===null?t('此组合键不可用','This key combination is unavailable'): '');
    active.textContent=code===null?t('按下组合键','Press shortcut'):shortcutLabel(code);
  };
  const keyup=event=>{
    if(!active||event.target!==active||root.ownerDocument.activeElement!==active)return;
    event.preventDefault();event.stopPropagation();
    if(!candidate||candidate.key!==event.code||busy(getState()))return;
    const code=candidate.code;cancel();onShortcut(code);
  };
  const blur=event=>{if(event.target===active)cancel();};
  const composition=event=>{if(event.target===active)cancel();};
  root.addEventListener('click',click);root.addEventListener('keydown',keydown);
  root.addEventListener('keyup',keyup);root.addEventListener('blur',blur,true);
  root.addEventListener('compositionstart',composition);
  root.ownerDocument.defaultView.addEventListener('blur',cancel);
  return {start,cancel,sync(){
    const state=getState(),recorder=root.querySelector('[data-dock-summon-shortcut]');
    const disabled=busy(state)||!usesSummonShortcut(state.dock);
    if(active&&(disabled||active!==recorder))cancel();
    if(recorder&&recorder!==active){
      recorder.textContent=summonLabel(state.dock.summonShortcutCode);
      recorder.toggleAttribute('data-empty',!state.dock.summonShortcutCode);
      syncSettingsControlBusy(recorder,disabled);
    }
    const clear=root.querySelector('[data-action="dock-summon-clear"]');
    if(clear){clear.hidden=!state.dock.summonShortcutCode;clear.disabled=disabled;}
    if(!active)feedback(summonConflict(state));
  },dispose(){cancel();root.removeEventListener('click',click);
    root.removeEventListener('keydown',keydown);root.removeEventListener('keyup',keyup);
    root.removeEventListener('blur',blur,true);root.removeEventListener('compositionstart',composition);
    root.ownerDocument.defaultView.removeEventListener('blur',cancel);}};
}

export function dockStatus(state) {
  if(state.dockStatus==='loading')return t('正在读取设置...','Loading settings...');
  if(state.dockStatus==='saving')return '';
  if(state.dockStatus==='unavailable')return t('桌面宿主未连接，Dock 设置未保存','Desktop host disconnected. Dock settings were not saved.');
  if(state.dockStatus==='error')return {
    runtime:t('Dock 启动失败，请检查安装文件','Could not start the Dock. Check the installation files.'),
    save:t('Dock 设置保存失败，请重试','Could not save Dock settings. Please try again.'),
    rollback:t('Dock 恢复失败，请重新启用','Could not restore the Dock. Enable it again.'),
    launchpad:t('启动台打开失败，请确认屏幕空间足够','Could not open the launchpad. Make sure the screen has enough space.'),
    'collection-popup':t('收纳组打开失败，请重试','Could not open the group. Please try again.'),
    limit:t('数量已达上限：Dock 最多固定 32 项，启动台最多添加 200 项','Limit reached: up to 32 Dock items and 200 added launchpad items.'),
  }[state.dockError]||t('Dock 配置读取失败，当前使用默认设置；尚未保存','Could not load Dock settings. Using defaults; not yet saved.');
  if(state.dockLoadStatus==='recovered')return t('已从备份恢复 Dock 配置，尚未保存到主配置','Dock settings restored from backup; not yet saved to the main configuration.');
  if(state.dockMaterialStatus==='transparent-fallback')return t('材质暂不可用，当前为透明显示','Material unavailable. Using a transparent fallback.');
  if(state.dockMaterialStatus==='native-starting')return t('正在准备 Dock 材质...','Preparing the Dock material...');
  return '';
}

export function dockNotice(state,{previousStatus,hasInlineStatus=false}={}) {
  if(hasInlineStatus)return null;
  if(['error','unavailable','recovered'].includes(state.dockStatus))return dockStatus(state);
  if(state.dockStatus==='saved'&&previousStatus==='saving')return t('Dock 设置已应用并保存','Dock settings applied and saved');
  return null;
}

export function dockPage(state,tab='dock') {
  if(!['dock','launchpad','control-center','settings','details'].includes(tab))tab='dock';
  const title=t('Dock栏美化','Dock');
  const description=t('启动台与常用应用','Launchpad and favourite apps');
  const disabled=busy(state),resetLabel=t('恢复默认','Restore defaults');
  const summary=t(`已固定 ${state.dock.pinned} 项，启动台已添加 ${state.dock.added} 项`,
    `${state.dock.pinned} pinned, ${state.dock.added} added to the launchpad`);
  const body=tab==='dock'?
    `<div class="setting-row"><div><label>${t('图标大小','Icon size')}</label><p class="setting-help">${t('按 1% 微调 Dock 的整体大小','Adjust the Dock size in 1% steps')}</p></div>${rangeControl('dock-icon-scale',t('图标大小','Icon size'),state.dock.iconScale,50,120,'%',disabled)}</div>`+
    `<div class="setting-row"><div><label>${t('图标位置','Icon position')}</label><p class="setting-help">${t('调整 Dock 距屏幕底部的高度，每次 1 px','Raise the Dock from the bottom in 1 px steps')}</p></div>${rangeControl('dock-bottom-offset',t('距底部上移','Move up from the bottom'),state.dock.bottomOffset??0,0,160,' px',disabled)}</div>`+
    `<div class="setting-row"><div><label>${t('图标间距','Icon spacing')}</label><p class="setting-help">${t('按 1 px 微调图标之间的距离','Adjust the gap in 1 px steps')}</p></div>${rangeControl('dock-icon-spacing',t('图标间距','Icon spacing'),state.dock.iconSpacing??10,4,24,' px',disabled)}</div>`:
    tab==='settings'?
    `<div class="setting-row"><label for="dock-material">${t('材质设置','Material')}</label>${settingsSelect('dock-material',t('材质设置','Material'),state.dock.material,materials(),disabled)}</div>`+
    `<div class="setting-row"><div><label>${t('图标倒影','Icon reflection')}</label><p class="setting-help">${t('在 Dock 图标下方显示镜面倒影','Show a mirrored reflection under the Dock icons')}</p></div>${toggle(state.dock.reflection,t('图标倒影','Icon reflection'),'dock-reflection',disabled)}</div>`+
    `<div class="setting-row"><div><label>${t('运行区','Running apps')}</label><p class="setting-help">${t('在 Dock 中显示正在运行的应用','Show running apps in the Dock')}</p></div>${toggle(state.dock.showRunning??true,t('运行区','Running apps'),'dock-show-running',disabled)}</div>`+
    `<div class="setting-row"><div><label>${t('启用唤出','Enable summon')}</label><p class="setting-help">${t('用快捷键或屏幕底边把已隐藏的 Dock 临时唤出到最前','Raise the resident Dock to the front with a shortcut or the bottom screen edge')}</p></div>${toggle(state.dock.summonEnabled,t('Dock 栏唤出','Summon Dock'),'dock-summon-enabled',disabled)}</div>`+
    summonModeRows(state.dock,disabled)+summonShortcutRow(state)+
    `<div class="reset-row"><button type="button" class="reset" data-action="dock-reset" title="${h(resetLabel)}" ${disabled?'disabled':''}>${resetLabel}</button></div>`:
    tab==='launchpad'?
    `<div class="setting-row">${rangeControl('dock-launchpad-scale',t('启动台大小','Launchpad size'),state.dock.launchpadScale??100,60,140,'%',disabled)}</div>`+
    `<div class="setting-row">${rangeControl('dock-launchpad-icon-scale',t('启动台图标大小','Launchpad icon size'),state.dock.launchpadIconScale??100,50,120,'%',disabled)}</div>`+
    `<div class="setting-row"><label>${t('项目','Items')}</label><span class="dock-summary" data-dock-summary>${h(summary)}</span></div>`:
    tab==='control-center'?
    (systemTrayAvailable?`<div class="setting-row"><div><label>${t('控制中心','Control center')}</label><p class="setting-help">${t('在 Dock 最右侧显示控制中心：Wi-Fi、蓝牙、热点、飞行模式、音量、亮度与托盘图标，隐藏任务栏时也能使用','Show a control center at the right end of the Dock: Wi-Fi, Bluetooth, hotspot, airplane mode, volume, brightness and notification icons, even with the taskbar hidden')}</p></div>${toggle(state.dock.systemTray,t('控制中心','Control center'),'dock-system-tray',disabled)}</div>`:''):
    `<div class="settings-details"><h3>${t('功能说明','About the Dock')}</h3>`+
    `<p>${t('Dock 显示在屏幕底部，第一个是启动台，第二个是 Lume，之后是固定的应用和正在运行的程序（下方圆点表示正在运行）。','The Dock sits at the bottom of the screen: the launchpad, Lume, then pinned apps and running programs (a dot marks running ones).')}</p>`+
    `<p>${t('启动台显示桌面上的图标（桌面本身不变），可以搜索，也可以用“添加”加入文件和文件夹。在启动台或 Dock 上右键可以固定或取消固定。','The launchpad shows your desktop icons (the desktop itself is unchanged); search them or use Add for files and folders. Right-click to pin or unpin.')}</p></div>`;
  return settingsFrame({title,description,tab,body,status:dockStatus(state),error:state.dockStatus==='error',
    scope:'dock',backLabel:t('返回桌面美化','Back to desktop styles'),
    navigationPages:[['dock',t('Dock','Dock')],['launchpad',t('启动台','Launchpad')],
      ['control-center',t('控制中心','Control center')],['settings',t('设置','Settings')],['details',t('详情','Details')]],
    pageTitle:tab==='launchpad'?t('启动台','Launchpad'):tab==='control-center'?t('控制中心','Control center'):title});
}

export function syncDockControls(root,state) {
  const disabled=busy(state);
  root.querySelectorAll('[data-action="dock-toggle"]').forEach(button=>{
    button.classList.toggle('checked',state.dock.enabled);
    button.setAttribute('aria-checked',String(state.dock.enabled));button.disabled=disabled;
    button.title=t('Dock栏美化','Dock');
  });
  syncSettingsSelect(root,'dock-material',state.dock.material,materials(),disabled,true);
  const material=root.querySelector('#dock-material');
  if(material)material.title=t('材质设置','Material');
  const syncRange=(id,value,min,max,unit)=>{
    syncSettingsRange(root,id,Number(value),min,max,unit,disabled);
  };
  syncRange('dock-icon-scale',state.dock.iconScale,50,120,'%');
  syncRange('dock-bottom-offset',state.dock.bottomOffset??0,0,160,' px');
  syncRange('dock-icon-spacing',state.dock.iconSpacing??10,4,24,' px');
  syncRange('dock-launchpad-scale',state.dock.launchpadScale??100,60,140,'%');
  syncRange('dock-launchpad-icon-scale',state.dock.launchpadIconScale??100,50,120,'%');
  root.querySelectorAll('[data-action="dock-reflection"]').forEach(button=>{
    button.classList.toggle('checked',state.dock.reflection);
    button.setAttribute('aria-checked',String(state.dock.reflection));syncSettingsControlBusy(button,disabled);
  });
  root.querySelectorAll('[data-action="dock-show-running"]').forEach(button=>{
    const shown=state.dock.showRunning??true;
    button.classList.toggle('checked',shown);
    button.setAttribute('aria-checked',String(shown));syncSettingsControlBusy(button,disabled);
  });
  root.querySelectorAll('[data-action="dock-system-tray"]').forEach(button=>{
    button.classList.toggle('checked',state.dock.systemTray);
    button.setAttribute('aria-checked',String(state.dock.systemTray));syncSettingsControlBusy(button,disabled);
  });
  root.querySelectorAll('[data-action="dock-summon-enabled"]').forEach(button=>{
    button.classList.toggle('checked',state.dock.summonEnabled);
    button.setAttribute('aria-checked',String(state.dock.summonEnabled));syncSettingsControlBusy(button,disabled);
  });
  const summonEnabled=state.dock.summonEnabled,summonMode=state.dock.summonMode??dockSummonModeDefault;
  const summonModeRow=root.querySelector('[data-dock-summon-mode-row]');
  if(summonModeRow)summonModeRow.hidden=!summonEnabled;
  root.querySelectorAll('[data-dock-summon-mode]').forEach(button=>{
    button.setAttribute('aria-pressed',String(button.dataset.dockSummonMode===summonMode));
    syncSettingsControlBusy(button,disabled||!summonEnabled);
  });
  const edgeHint=root.querySelector('[data-dock-summon-edge-hint]');
  if(edgeHint)edgeHint.hidden=!summonEnabled||summonMode!=='edge';
  const shortcutRow=root.querySelector('.dock-summon-shortcut-row');
  if(shortcutRow)shortcutRow.hidden=!usesSummonShortcut(state.dock);
  const reset=root.querySelector('[data-action="dock-reset"]');if(reset)syncSettingsControlBusy(reset,disabled);
  const summary=root.querySelector('[data-dock-summary]');
  if(summary)summary.textContent=t(`已固定 ${state.dock.pinned} 项，启动台已添加 ${state.dock.added} 项`,
    `${state.dock.pinned} pinned, ${state.dock.added} added to the launchpad`);
  const status=root.querySelector('[data-settings-scope="dock"] .status');
  if(status) {
    status.textContent=dockStatus(state);status.hidden=!status.textContent;
    status.setAttribute('role',state.dockStatus==='error'?'alert':'status');
    status.classList.toggle('error',state.dockStatus==='error');
  }
  root.querySelectorAll('[data-settings-scope="dock"] button').forEach(button=>{
    if(!button.title)button.title=button.getAttribute('aria-label')||button.textContent.trim();
  });
}
