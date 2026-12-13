import {t} from './localization.js';
import {settingsFrame} from './settings-frame.js';
import {shortcutFromEvent,shortcutLabel} from './radial.js';

// 本 fork：轻雪（SnowAir）是第三方工具，Lume 只在用户点按钮时把它当一次性子进程
// 拉起，用完即退。所以这一页没有开关：没有"启用/禁用"的常驻状态可保存，
// 每一行就是一次动作。

const modes=[
  ['capture',()=>t('截图','Screenshot'),()=>t('框选屏幕区域并标注','Select a screen region and annotate it')],
  ['long',()=>t('长截图','Long screenshot'),()=>t('滚动拼接整页','Scroll and stitch a full page')],
  ['video',()=>t('录屏','Screen recording'),()=>t('录制屏幕并保存为 GIF 或 MP4','Record the screen to GIF or MP4')],
  ['ocr',()=>t('文字识别','Text recognition'),()=>t('识别屏幕上的文字','Recognise text on screen')],
  ['qr',()=>t('二维码识别','QR code'),()=>t('识别屏幕上的二维码','Read a QR code on screen')],
  ['pin',()=>t('贴图','Pin to screen'),()=>t('把画面钉在屏幕最上层','Pin a region on top of the screen')],
  ['demo',()=>t('演示画布','Presentation canvas'),()=>t('在实时桌面上书写演示','Draw on the live desktop')],
  ['edit',()=>t('图片编辑','Image editor'),()=>t('打开图片编辑器','Open the image editor')],
];
// 每个功能都有自己的快捷键，所以不再需要"选一个动作"的下拉。

export function externalToolsStatus(state) {
  const tool=state.externalTools;
  if(state.externalToolsStatus==='loading')return t('正在检查轻雪是否安装...','Checking whether SnowAir is installed...');
  if(state.externalToolsStatus==='unavailable')return t('未检测到轻雪（SnowAir）。安装后重新打开此页面即可使用。','SnowAir was not found. Install it, then reopen this page.');
  if(state.externalToolsStatus==='saving')return t('正在运行轻雪...','Running SnowAir...');
  if(state.externalToolsStatus==='error')return {
    'missing-executable':t('轻雪的可执行文件已不存在，请重新安装','The SnowAir executable is missing. Reinstall it.'),
    launch:t('无法启动轻雪，请检查安装文件','Could not start SnowAir. Check the installation files.'),
    busy:t('轻雪正在运行，请等它结束后再试','SnowAir is already running. Wait for it to finish.'),
    'timed-out':t('轻雪运行超时，已结束它','SnowAir timed out and was closed.'),
    'exited-nonzero':t('轻雪异常退出','SnowAir exited with an error.'),
    cancelled:t('操作已取消','The operation was cancelled.'),
    'not-configured':t('未配置轻雪的路径','The SnowAir path is not configured.'),
  }[tool.error]||t('轻雪运行失败','SnowAir failed to run.');
  if(state.externalToolsStatus==='applied')return t('轻雪已完成本次操作','SnowAir finished.');
  return '';
}

export function externalToolsNotice(state,{previousStatus,hasInlineStatus=false}={}) {
  if(hasInlineStatus)return null;
  if(['error','unavailable'].includes(state.externalToolsStatus))return externalToolsStatus(state);
  if(state.externalToolsStatus==='applied'&&previousStatus==='saving')return t('轻雪已完成本次操作','SnowAir finished.');
  return null;
}

export function externalToolsPage(state,tab='settings') {
  const tool=state.externalTools,available=tool.available;
  // 没装时运行按钮全部禁用，而不是隐藏：让用户看见有哪些能力，并知道需要先安装。
  const busy=state.externalToolsStatus==='saving'||!available;
  const row=([mode,label,help])=>{
    // 每个功能自带一个快捷键：右侧两个按钮，左边运行、右边录快捷键。
    const code=(tool.shortcuts||{})[mode]||0;
    const shortcutText=code?shortcutLabel(code):t('设快捷键','Set shortcut');
    return `<div class="setting-row"><div><label>${label()}</label><p class="setting-help">${help()}</p></div>`+
      `<div class="external-tool-actions">`+
      `<button class="reset" data-action="externalTool-${mode}" ${busy?'disabled':''}>${t('运行','Run')}</button>`+
      `<button type="button" class="radial-shortcut" data-tool-shortcut data-tool-mode="${mode}" `+
      `title="${shortcutText}" aria-label="${shortcutText}" aria-pressed="false">${shortcutText}</button>`+
      `</div></div>`;
  };
  // 产物目录：路径由轻雪自己管理，Lume 只展示和跳转，避免两个程序争同一份配置。
  const pathRow=(label,path,action)=>
    `<div class="setting-row"><div><label>${label}</label><p class="setting-help" data-external-path="${action}">${path||t('（未解析）','(not resolved)')}</p></div>`+
    `<button class="reset" data-action="externalTool-${action}" ${path?'':'disabled'}>${t('打开目录','Open folder')}</button></div>`;
  // 快捷键已并入每一行；这里只保留一句总说明和冲突提示。
  const shortcutNote=
    `<p class="setting-help">${t('右侧按钮可以给每个功能单独设一个全局快捷键，不用打开 Lume 就能用。轻雪自己的快捷键不受影响。','Each row has its own global shortcut, usable without opening Lume. SnowAir’s own hotkeys are left untouched.')}</p>`+
    (tool.shortcutError==='shortcut-unavailable'
      ?`<p class="setting-help" role="alert">${t('这组快捷键已被其他程序占用，请换一组。','Another program already uses this combination. Choose another.')}</p>`:'');
  const body=tab==='settings'?
    (available?'':
      `<p class="setting-help">${t('Lume 会在自身目录、%LOCALAPPDATA%\\Programs\\SnowAir 和 %ProgramFiles%\\SnowAir 中查找轻雪。','Lume looks for SnowAir beside itself, in %LOCALAPPDATA%\\Programs\\SnowAir and in %ProgramFiles%\\SnowAir.')}</p>`)+
    modes.map(row).join('')+
    shortcutNote+
    pathRow(t('截图保存位置','Screenshots folder'),tool.capturesDirectory,'open-captures')+
    pathRow(t('录屏保存位置','Recordings folder'),tool.recordingsDirectory,'open-recordings')+
    `<p class="setting-help">${t('这两个位置由轻雪自己决定，在轻雪「设置 → 输出」里可以修改；Lume 不会覆盖它。','SnowAir decides these locations; change them in SnowAir under Settings → Output. Lume never overrides them.')}</p>`:
    `<p>${t('轻雪是独立的第三方程序，Lume 只在点击“运行”时启动它一次，用完就退出，不会常驻，也不会接管它的热键或剪贴板历史。','SnowAir is a separate third-party program. Lume starts it once per click and lets it exit; it never stays resident and does not take over its hotkeys or clipboard history.')}</p>`+
    `<p>${t('这些能力 Lume 自己没有实现（长截图、录屏、本地 OCR、二维码、贴图），所以借轻雪来完成。截图与标注 Lume 已有内置版本。','Lume does not implement these itself (long screenshots, screen recording, local OCR, QR codes, pinning), so it borrows SnowAir for them. Screenshots and annotation already have built-in versions.')}</p>`;
  return settingsFrame({title:t('轻雪工具','SnowAir tools'),
    description:t('按需调用轻雪完成 Lume 没有的截图与识别能力。','Use SnowAir on demand for capture and recognition Lume does not implement.'),
    tab,body,scope:'externalTools',status:externalToolsStatus(state),
    error:state.externalToolsStatus==='error',backLabel:t('返回桌面美化','Back to desktop styles')});
}

export function syncExternalToolsControls(root,state) {
  const tool=state.externalTools,busy=state.externalToolsStatus==='saving'||!tool.available;
  for(const [mode] of modes) {
    root.querySelectorAll(`[data-action="externalTool-${mode}"]`).forEach(button=>{
      button.disabled=busy;
      // 运行中的那一行显示进度，其余保持可读。
      if(tool.running&&tool.mode===mode)button.setAttribute('aria-busy','true');
      else button.removeAttribute('aria-busy');
    });
  }
  // 产物目录只随宿主快照变化；路径没解析出来时按钮保持禁用。
  for(const [action,path] of [['open-captures',tool.capturesDirectory],['open-recordings',tool.recordingsDirectory]]) {
    const button=root.querySelector(`[data-action="externalTool-${action}"]`);
    if(button)button.disabled=!path;
    const text=root.querySelector(`[data-external-path="${action}"]`);
    if(text)text.textContent=path||t('（未解析）','(not resolved)');
  }
  // 录制中不覆盖用户刚按下的组合，只在非录制时回填宿主确认值。
  root.querySelectorAll('[data-tool-shortcut]').forEach(recorder=>{
    if(recorder.getAttribute('aria-pressed')==='true')return;
    const mode=recorder.dataset.toolMode;
    const code=(tool.shortcuts||{})[mode]||0;
    const label=code?shortcutLabel(code):t('设快捷键','Set shortcut');
    recorder.textContent=label;recorder.title=label;recorder.setAttribute('aria-label',label);
  });
  const status=root.querySelector('[data-settings-scope="externalTools"] .status');
  if(status) {
    status.textContent=externalToolsStatus(state);status.hidden=!status.textContent;
    status.setAttribute('role',state.externalToolsStatus==='error'?'alert':'status');
    status.classList.toggle('error',state.externalToolsStatus==='error');
  }
}

// 录制器：点击某一行的快捷键按钮进入录制，按下组合键后提交给该行的模式。
// 编码与轮盘菜单同一套（vk + 256*mods），所以两边认的键完全一致。
export function createExternalToolShortcutRecorder({getState,send,showNotice}) {
  let active=null;
  const labelFor=mode=>{
    const code=(getState().externalTools.shortcuts||{})[mode]||0;
    return code?shortcutLabel(code):t('设快捷键','Set shortcut');
  };
  const finish=()=>{
    if(!active)return;
    const button=active;active=null;
    button.setAttribute('aria-pressed','false');
    button.textContent=labelFor(button.dataset.toolMode);
  };
  const key=event=>{
    if(!active)return false;
    event.preventDefault();event.stopPropagation();
    if(event.type==='keydown'&&event.key==='Escape'){finish();return true;}
    const code=shortcutFromEvent(event);
    if(code===null){
      // 只按了修饰键：提示还缺主键，不提交。
      if(event.type==='keydown')active.textContent=t('再按一个键...','Press a key...');
      return true;
    }
    const mode=active.dataset.toolMode;
    // send 就是 bridge.sendExternalTool，形状是 (action, ...rest)。
    if(!send('shortcut',code,mode))
      showNotice(t('快捷键未能注册','Could not register the shortcut'));
    finish();
    return true;
  };
  return {
    click(button) {
      // 用纯小写属性名，避开 HTML 属性大小写规范化的坑。
      if(!button.hasAttribute('data-tool-shortcut'))return false;
      if(active===button){
        // 再点一次已录制的按钮 = 清除该行的快捷键。
        const mode=button.dataset.toolMode;
        if((getState().externalTools.shortcuts||{})[mode])send('shortcut',0,mode);
        finish();return true;
      }
      finish();active=button;
      button.setAttribute('aria-pressed','true');
      button.textContent=t('录制中...','Recording...');
      return true;
    },
    key,
    stop:finish,
  };
}

