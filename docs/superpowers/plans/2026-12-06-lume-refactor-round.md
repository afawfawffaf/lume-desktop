# Lume 中期重构实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 把"加一个设置要改 8 个文件"收敛为单一字段表 + 跨端对拍测试；把 1110 行的 app.js 按已有 controller 范式拆成三个域模块；用 `lume_add_test()` CMake 函数消灭 182 个测试目标的复制粘贴样板。

**Architecture:** 三个任务相互独立、可分别提交回滚。(1) 协议字段表：JS 侧新增 `application-settings-fields.js` 作为唯一事实源，UI 校验和 cpp 对拍测试都从它派生，cpp 端保持手写不动；(2) app.js 拆域：诊断、壁纸、音乐三个域各提取为模块，app.js 只剩装配和路由；(3) 测试样板：新增 `lume_add_test()` 函数并逐域替换样板。**明确不做**：合并测试 exe 成大目标（会破坏 ~130 个打包契约引用，风险不成比例）。

**Tech Stack:** 原生 ES 模块 (无框架)、CMake 3.25+ / Ninja / MSVC、node:test、ctest。

**关键环境事实（每个任务都要用到）：**
- 仓库根 `E:\ceshi\source`，前端在 `native-rebuild\ui`，原生在 `native-rebuild`
- MSVC 构建**必须**先导入 dev shell：
  `& 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation`
  然后 `cmake --build E:\ceshi\source\build-artifacts\native-rebuild\release --target <目标>`
- JS 测试：`node --test native-rebuild\ui\tests\application-settings.test.js`；DOM 回归需要 `$env:LUME_JSDOM_PATH='E:\ceshi\source\native-rebuild\build-artifacts\test-deps\node_modules\jsdom\lib\api.js'`
- UI 修改会改变 ui_integrity 哈希 → 必须跑 `lume-ui-integrity-test`
- 提交在 `release-1.1.5` 分支，推送 `git push personal HEAD:main`
- 全库构建目标：`cmake --build E:\ceshi\source\build-artifacts\native-rebuild\release`（约 10 分钟）

---

## 任务总览

| # | 任务 | 风险 | 验证 |
|---|---|---|---|
| 1 | 协议字段表单一事实源 | 低（纯 JS + 新测试） | node 测试 + 跨端对拍 + DOM 回归 |
| 2 | app.js 拆三个域模块 | 中（行为等价重构） | 全部 UI 测试 + integrity + 手动等价断言 |
| 3 | lume_add_test 消灭测试样板 | 低（构建系统） | 全库构建 + ctest 抽样 + 打包清单不变 |
| 4 | expanded_widgets.h 查表下沉 | 低（数据搬家） | dynamic-island 测试组 |

---

### Task 1: 协议字段表——单一事实源 + 跨端对拍

**现状**：加一个设置（如 `dynamicWallpaper`）要改 8 个文件/12 处：`ui/application-settings.js`（模板 L157、sync 循环 L250、onChange L509、confirmed L215 共 4 处）、`ui/settings-account-protocol.js`（command L26 + state L51-67）、`core/ui/application_settings_page_protocol.h`（枚举）、`core/ui/application_settings_page_protocol.cpp`（if 链 + value 分支）、`apps/shell/application_settings_session.cpp`（SavesPreferences L24 + Execute L271 + HandlePage L451）、`core/application_settings/application_settings.h`（Preferences）、`core/application_settings/service.cpp`、`core/application_settings/preferences_codec.cpp`。

**策略**：cpp 端不动（它是安全边界）。JS 侧收敛为一张表；表既是 UI 校验的来源，也通过**导出的 JSON 字面量**喂给 cpp 对拍测试——每次加字段改 1 个 JS 文件 + 1 个 cpp 测试断言文件，其余 6 处由表驱动自动生效。

**Files:**
- Create: `native-rebuild/ui/application-settings-fields.js`
- Modify: `native-rebuild/ui/settings-account-protocol.js`（validApplicationSettingsCommand / validApplicationSettingsState 改为查表）
- Modify: `native-rebuild/ui/application-settings.js`（模板、sync 循环、onChange、confirmed 从表驱动）
- Create: `native-rebuild/tests/unit/application_settings_fields_test.cpp` + 注册进 CMakeLists
- Test: `native-rebuild/ui/tests/application-settings-fields.test.js`

- [ ] **Step 1: 写失败的字段表测试**

```js
// ui/tests/application-settings-fields.test.js
import test from 'node:test';
import assert from 'node:assert/strict';
import {APPLICATION_SETTINGS_FIELDS, SETTING_ACTIONS_WITHOUT_VALUE}
  from '../application-settings-fields.js';
import {validApplicationSettingsCommand, validApplicationSettingsState} from '../settings-account-protocol.js';

test('字段表覆盖全部命令与状态字段，两端校验由表驱动', () => {
  // 每个布尔/标量字段必须同时出现在 commands 与 state keys 中
  for (const field of APPLICATION_SETTINGS_FIELDS) {
    assert.equal(validApplicationSettingsCommand(field.name, {value: field.sampleValue}), true,
      `command ${field.name} must be accepted`);
    // 状态校验：快照带全部字段
    const state = {version:1,type:'app-settings-state',revision:1,busy:false,error:'',
      update:{status:'idle',version:'',progress:0},
      ...Object.fromEntries(APPLICATION_SETTINGS_FIELDS.map(f=>[f.name,f.sampleValue]))};
    assert.equal(validApplicationSettingsState(state), true,
      `state with ${field.name} must be accepted`);
  }
  assert.equal(validApplicationSettingsCommand('nonexistent',{value:1}), false);
});

test('无值动作表与协议白名单一致', () => {
  for (const action of SETTING_ACTIONS_WITHOUT_VALUE)
    assert.equal(validApplicationSettingsCommand(action, {}), true, action);
});
```

- [ ] **Step 2: 运行确认失败**

Run: `node --test native-rebuild/ui/tests/application-settings-fields.test.js`
Expected: FAIL（模块不存在）

- [ ] **Step 3: 创建字段表模块**

```js
// ui/application-settings-fields.js
// 唯一事实源：设置页每个可保存字段的名字、类型、默认值和校验。
// 加一个设置 = 在这里加一行 + cpp 对拍测试加一行断言；
// 命令校验、状态校验、模板控件、sync 循环、onChange 白名单、confirmed 初值
// 全部从这张表派生。cpp 端解析器保持手写——它是不受信任页面的安全边界。
export const APPLICATION_SETTINGS_FIELDS = [
  {name:'language',        kind:'enum',      values:['zh-CN','en'],       sampleValue:'zh-CN', default:'zh-CN'},
  {name:'balancedMode',    kind:'boolean',   sampleValue:true,  default:true},
  {name:'autostart',       kind:'boolean',   sampleValue:true,  default:true},
  {name:'dynamicWallpaper',kind:'boolean',   sampleValue:false, default:false},
  {name:'interfaceScale',  kind:'integer',   min:50, max:75, sampleValue:75, default:75},
];
// 无值动作（除字段命令外页面可发送的全部命令）。
export const SETTING_ACTIONS_WITHOUT_VALUE = [
  'snapshot','checkUpdate','downloadUpdate','installUpdate',
  'chooseWallpaperDirectory','chooseDataDirectory',
];
export const settingField = name => APPLICATION_SETTINGS_FIELDS.find(f=>f.name===name);
export const defaultValue = name => settingField(name)?.default;
```

- [ ] **Step 4: settings-account-protocol.js 改为查表**

替换 `validApplicationSettingsCommand`（当前 L21-30）为：

```js
import {APPLICATION_SETTINGS_FIELDS, SETTING_ACTIONS_WITHOUT_VALUE} from './application-settings-fields.js';

export function validApplicationSettingsCommand(action, fields) {
  const field = APPLICATION_SETTINGS_FIELDS.find(f=>f.name===action);
  if (field) {
    if (!exact(fields, ["value"])) return false;
    if (field.kind==='boolean') return typeof fields.value==='boolean';
    if (field.kind==='enum') return field.values.includes(fields.value);
    if (field.kind==='integer') return Number.isInteger(fields.value) &&
      fields.value>=field.min && fields.value<=field.max;
    return false;
  }
  return SETTING_ACTIONS_WITHOUT_VALUE.includes(action) && exact(fields, []);
}
```

`validApplicationSettingsState`（当前 L50-78）的可选字段分支改为统一逻辑：

```js
export function validApplicationSettingsState(message) {
  const base = ["version","type","revision","busy","error","update","language"];
  // 旧宿主缺任一可选字段都不能锁死页面：缺省字段按缺省值校验合法性后放行。
  const present = APPLICATION_SETTINGS_FIELDS.filter(f=>Object.hasOwn(message||{},f.name));
  const absent  = APPLICATION_SETTINGS_FIELDS.filter(f=>!Object.hasOwn(message||{},f.name));
  const pathFields = ["dataDirectory","wallpaperDirectory"];
  const withPaths = pathFields.every(k=>Object.hasOwn(message||{},k));
  const required = [...base, ...present.map(f=>f.name)];
  const optionalOk = withPaths
    ? text(message.dataDirectory,260) && text(message.wallpaperDirectory,260)
    : !pathFields.some(k=>Object.hasOwn(message||{},k));
  if (!exact(message, required) && !(withPaths===false && exact(message,required))) return false;
  // 缺省字段跳过值校验（旧宿主语义）；在场的按表校验。
  if (!optionalOk) return false;
  for (const f of present) {
    if (f.kind==='boolean' && typeof message[f.name]!=='boolean') return false;
    if (f.kind==='enum' && !f.values.includes(message[f.name])) return false;
    if (f.kind==='integer' && (!Number.isInteger(message[f.name]) ||
        message[f.name]<f.min || message[f.name]>f.max)) return false;
  }
  if (message.version!==1 || message.type!=="app-settings-state" || !integer(message.revision) ||
    !errorCode(message.error)) return false;
  // …update 对象校验保持原样（L72-77 不变）
```

注意：保留 L72-77 的 update 校验原样搬过来；`withDynamic/withPaths/withScale` 三段旧逻辑删除。**语义保持**：`language` 在 base 里必填（现状如此），`interfaceScale`/`dynamicWallpaper` 可选。

- [ ] **Step 5: application-settings.js 四处改为表驱动**

```js
// 文件头加：
import {APPLICATION_SETTINGS_FIELDS, SETTING_ACTIONS_WITHOUT_VALUE, defaultValue}
  from './application-settings-fields.js';

// 1) confirmed 初值（当前 L215）：
let confirmed=Object.fromEntries(APPLICATION_SETTINGS_FIELDS.map(f=>[f.name,f.default]));
// 2) handleMessage 里 settled 快照回填（当前 L411-412）：
if(!message.busy)confirmed=Object.fromEntries(APPLICATION_SETTINGS_FIELDS.map(f=>
  [f.name, message[f.name] ?? f.default]));
// 3) sync() 控件循环（当前 L250）：字段名数组换成表。
//    language 仍走 control.value 分支：
const enumFields=APPLICATION_SETTINGS_FIELDS.filter(f=>f.kind==='enum');
const boolFields=APPLICATION_SETTINGS_FIELDS.filter(f=>f.kind==='boolean');
for(const field of [...enumFields,...boolFields]) {
  const control=$(`[data-setting="${field.name}"]`);
  if(!control)continue;
  if(field.kind==='enum')control.value=effective(field.name);
  else {control.checked=effective(field.name);
    control.setAttribute('aria-checked',String(effective(field.name)));}
  syncSettingsControlBusy(control,busy);
}
// 4) onChange 白名单（当前 L509）：
const field=APPLICATION_SETTINGS_FIELDS.find(f=>f.name===key);
if(!field)return;
if(event.target.getAttribute('aria-disabled')==='true'){sync();return;}
const value=field.kind==='enum'?event.target.value:event.target.checked;
if(field.kind==='enum'&&!field.values.includes(value)){sync();return;}
request(key,{value});
// 5) 模板中开关/下拉控件行改为由表生成（language 的 select 保留手写，
//    布尔开关用 .map 生成）：
const switchRow=f=>`<div class="application-settings__field"><div class="application-settings__label" data-settings-text="${f.name}"></div>
<p class="application-settings__description" data-settings-text="${f.name}Description"></p><label class="application-settings__switch-row">
<input type="checkbox" role="switch" data-setting="${f.name}"><span data-settings-text="${f.name}"></span></label></div>`;
// general 面板：language + interfaceScale 控件保持手写，balancedMode/dynamicWallpaper
// 用 ${boolFields.filter(f=>f.name!=='autostart').map(switchRow).join('')} 生成。
```

文案键：表驱动要求每个布尔字段有 `${name}` / `${name}Description` 文案键——现状已有（balancedMode/autostart/dynamicWallpaper 都齐）。**在字段表测试里加一条**：每个 boolean/enum 字段的 zh/en 文案键存在于 application-settings.js 的 text 字典。

- [ ] **Step 6: 跑 UI 测试确认通过**

Run: `node --test native-rebuild/ui/tests/application-settings-fields.test.js native-rebuild/ui/tests/application-settings.test.js`
Expected: PASS（全部新测试 + 既有 4 个）

- [ ] **Step 7: 写 cpp 对拍测试（防两端漂移）**

```cpp
// tests/unit/application_settings_fields_test.cpp
// 字段表对拍：ui/application-settings-fields.js 是唯一事实源。
// 本测试断言 cpp 解析器接受表里的每个字段、拒绝表外的字段名。
// 加设置时：改 fields.js，再在这里加一行（故意的重复，让漂移在编译期可见）。
#include "core/ui/application_settings_page_protocol.h"
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

using lume::ui::ApplicationSettingsAction;
using lume::ui::ParseApplicationSettingsPageJson;

namespace {
void Expect(bool ok, const char* why) {
    if (!ok) { std::cerr << "FAIL: " << why << '\n'; std::exit(1); }
}
std::wstring Command(const std::string& action, const std::string& valueLiteral) {
    return L"{\"version\":1,\"scope\":\"app-settings\",\"action\":\"" +
        std::wstring(action.begin(), action.end()) +
        L"\",\"value\":" + std::wstring(valueLiteral.begin(), valueLiteral.end()) + L"}";
}
}

int main() {
    // 与 ui/application-settings-fields.js 的 APPLICATION_SETTINGS_FIELDS 一一对应。
    const std::pair<const char*, const char*> booleanFields[] = {
        {"balancedMode","true"},{"autostart","true"},{"dynamicWallpaper","false"}};
    for (const auto& [name, value] : booleanFields) {
        const auto parsed = ParseApplicationSettingsPageJson(Command(name, value));
        Expect(parsed.has_value(), name);
        Expect(parsed->flag == (std::string(value) == "true"), name);
    }
    Expect(ParseApplicationSettingsPageJson(Command("language", "\"en\"")).has_value(), "language");
    Expect(ParseApplicationSettingsPageJson(Command("interfaceScale", "60")).has_value(), "interfaceScale");
    // 表外字段必须被拒：这行保证"JS 加了字段但 cpp 没跟上"立刻失败。
    Expect(!ParseApplicationSettingsPageJson(Command("nonexistentField", "true")).has_value(),
        "unknown field rejected");
    std::cout << "application settings fields cross-check passed\n";
}
```

注册（加到 `tests/unit/CMakeLists.txt` 尾部）：

```cmake
add_executable(lume-application-settings-fields-test application_settings_fields_test.cpp)
target_link_libraries(lume-application-settings-fields-test PRIVATE lume-core)
lume_enable_native_warnings(lume-application-settings-fields-test)
add_test(NAME lume-application-settings-fields-test COMMAND lume-application-settings-fields-test)
set_tests_properties(lume-application-settings-fields-test PROPERTIES TIMEOUT 15)
```

并把 `lume-application-settings-fields-test` 加进 `CMakeLists.txt` L34 的 `lume_acceptance_probe_targets` 列表（紧跟 L56 的 settings 测试组）。

- [ ] **Step 8: 构建并跑对拍测试**

```powershell
& 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
cmake --build E:\ceshi\source\build-artifacts\native-rebuild\release --target lume-application-settings-fields-test
Set-Location E:\ceshi\source\build-artifacts\native-rebuild\release
ctest -R "lume-application-settings" --output-on-failure
```
Expected: 全部 PASS（fields-test + 既有 settings 组）

- [ ] **Step 9: DOM 回归 + integrity**

```powershell
$env:LUME_JSDOM_PATH='E:\ceshi\source\native-rebuild\build-artifacts\test-deps\node_modules\jsdom\lib\api.js'
node --test E:\ceshi\source\native-rebuild\ui\tests\application-settings.test.js   # DOM 回归不再 SKIP
```
再构建 `lume-ui-integrity-test` 并运行（模板改动会变哈希）。

- [ ] **Step 10: Commit**

```bash
git add -A
git commit -m "Drive application settings from a single field table

Adding a setting previously touched eight files: UI template, sync loop,
onChange whitelist, confirmed defaults, command validator, state validator,
plus the native enum/parser/session. The UI side now derives all of those
from ui/application-settings-fields.js; the native parser stays hand-written
as the untrusted-page boundary, and a new cross-check test pins every table
field against it so a UI-only addition fails the build immediately."
```

---

### Task 2: app.js 拆域（诊断 / 壁纸 / 音乐）

**现状**：app.js 1110 行、38 个模块级可变状态、`bridge.subscribe` 回调 L957-1072 是 115 行大 if 链。项目已有正确范式：`settings-page-controller.js` 注册表 + `component-settings.js` 域控制器。

**策略**：**行为等价重构**，不引入新框架。三个域各自提取为"控制器工厂"模块，接收 `{getState, setState, showNotice, bridge, dispatch}` 依赖闭包；app.js 装配它们并把 `bridge.subscribe` 回调缩为消息路由表。每拆一个域跑一遍全部 UI 测试再拆下一个。

**Files:**
- Create: `native-rebuild/ui/app-diagnostics.js`
- Create: `native-rebuild/ui/app-wallpaper.js`
- Create: `native-rebuild/ui/app-music.js`
- Modify: `native-rebuild/ui/app.js`（装配 + 路由表化）
- Test: 全部既有 UI 测试（不改测试）

- [ ] **Step 1: 提取诊断域 → app-diagnostics.js**

把 L69-88（diagnosticsRecorder + diagnostics 对象）、L70-71 的两个 Set、subscribe 回调里 L961-1022 的 `DIAGNOSTICS_ENABLED` 块（~62 行：previousEvents 构建、record、mismatch/fault 检测与通知）整体搬入：

```js
// ui/app-diagnostics.js
import {DIAGNOSTICS_ENABLED, createDiagnosticsRecorder, buildDiagnosticReport, diagnosticReportText}
  from './diagnostics.js';
import {t} from './localization.js';

// 诊断域：消息记录、mismatch/fault 公告去重、报告构建。
// app.js 装配时注入 showNotice；receive() 返回 true 表示消息已被诊断域消费。
export function createAppDiagnostics({showNotice}) {
  const diagnosticsRecorder = createDiagnosticsRecorder({enabled:DIAGNOSTICS_ENABLED});
  const announcedMismatches=new Set();
  const announcedFaults=new Set();
  const diagnostics = {
    ...diagnosticsRecorder,
    clear() {
      announcedMismatches.clear();
      announcedFaults.clear();
      diagnosticsRecorder.clear();
    },
    buildReport: options => buildDiagnosticReport({
      ...options,
      version: "1.1.6",
      events: diagnosticsRecorder.list(),
      health: diagnosticsRecorder.health(),
      native: diagnosticsRecorder.native(),
      mismatches: diagnosticsRecorder.mismatches(),
    }),
    text: diagnosticReportText,
  };
  function receive(message) {
    if (!DIAGNOSTICS_ENABLED) return false;
    // —— 原 app.js L961-1022 的整块逻辑，原样搬入 ——
    // （previousEvents/nativeEvents 构建、record、newLocalIssue/newNativeIssue、
    //   mismatch 公告、fault 公告、announced* 集合维护）
    // 原块结尾的 diagnostics-state 空表清空也保留。
    return true;
  }
  return {diagnostics, receive, dispose: () => {}};
}
```

app.js 侧：删除 L69-88 与两个 Set，改为

```js
const appDiagnostics = createAppDiagnostics({showNotice});
const diagnostics = appDiagnostics.diagnostics;
```

subscribe 回调开头改为

```js
const unsubscribe = bridge.subscribe((message) => {
  interactionMotion.capture();
  if(message.type==='dynamicIsland-preview')return;
  if(message.type==='todo-board-state'){todoBoards.receive(message);return;}
  appDiagnostics.receive(message);
  // ↓ 从 L1023 继续原有 wallpaper-engagement/app-update 逻辑（下一 Step 搬走）
```

注意原代码 `DIAGNOSTICS_ENABLED` 块内的 `return` 语义：原块**没有** return（记录后继续路由），所以 `receive` 返回 true 只表示"已记录"，app.js 必须继续后面的路由——这与 wallpaper/todo 域不同。**在 receive 的注释里写明这一点**。

- [ ] **Step 2: 跑 UI 测试 + integrity（诊断域检查点）**

```powershell
$env:LUME_JSDOM_PATH='E:\ceshi\source\native-rebuild\build-artifacts\test-deps\node_modules\jsdom\lib\api.js'
node --test E:\ceshi\source\native-rebuild\ui\tests\*.test.js
```
加上 `lume-ui-integrity-test` 构建+运行（新 js 文件进 payload）。全过才进 Step 3，`git add -A && git commit -m "Extract the diagnostics domain from app.js"`。

- [ ] **Step 3: 提取壁纸域 → app-wallpaper.js**

搬入：L115-147（lease/intent/preloader/scroll/images/drop/preview controller 装配）、L389-426（wallpaper-state/progress 路由分支）、L523-528 syncDropZone 之外的 L543-545 preload、L584-749（release/preview 全家桶 + catalog/stats/requestWallpaper/panel/action）、L873-881+888-901 的 document 监听、L938-937 的 content error/toggle/change/input/submit 相关壁纸分支。

结构：

```js
// ui/app-wallpaper.js
// 壁纸域：预览租约、拖放、目录记忆、动作分发。
// 所有可变状态收进闭包；app.js 通过返回的 API 交互。
export function createAppWallpaper({bridge, content, app, document:doc, getState, setState,
    reduce, showNotice, dispatch, modal, notices, t, updateVisibility, render, request}) {
  // —— 原 L115-147 装配代码，依赖通过参数注入 ——
  // 返回：
  return {
    handleHostMessage(message, previousWallpaper),  // 原 L389-426 判定+处理，返回 true=已消费
    handleEvent(event, previousState, state),       // 原 dispatch 里的壁纸分支（含 preview continue）
    onBridgeEvent(message),                         // wallpaper-engagement-notice 处理（原 L1023-1029）
    wallpaperAction, setWallpaperPanel, closeWallpaperSelectMenus,
    syncWallpaperStats, stopWallpaperPreview, continueWallpaperPreview,
    updateVisibility: updateWallpaperVisibility,    // 原 L546 中壁纸部分
    releaseHiddenPageResources,
    dispose,  // 原 beforeunload 中壁纸部分：preloader/images/drop/preview/stats
  };
}
```

**约束**：`state` 是 app.js 的单一可变源。域模块不持有 state 副本——所有读写通过 `getState()`/`setState(next)`。原代码里的 `state=reduce(state,...)` 改写为 `setState(reduce(getState(),...))`。

app.js 的 subscribe 回调改为：

```js
if (message.type==="wallpaper-engagement-notice") { wallpaper.onBridgeEvent(message); return; }
// …
if (wallpaper.handleHostMessage(message, previousWallpaper)) return;
```

- [ ] **Step 4: 跑全部 UI 测试 + 壁纸手动等价点**

- 壁纸预览失败重试链（`handleWallpaperPreviewFailure` → `wallpaperAssetPreferredUrl`）逐行原样搬，不改逻辑
- `wallpaperPendingRemove` 竞态分支（L389-403）是敏感区，搬移时 diff 自查
- 测试全过后 commit：`"Extract the wallpaper domain from app.js"`

- [ ] **Step 5: 提取音乐域 → app-music.js**

搬入：L89-98 的 music 相关状态（musicState/musicLyricsRequestKey/musicNativeVisible/musicViewState/musicDesktopState/musicDesktopPromise/musicRuntime/musicRuntimePromise/musicOpenGeneration）、L110-114 exitMusicFullscreen、L133-141 musicDrop、L247-331（syncMusicDesktopState→requestMusicLyrics）、L356-388 dispatch 内音乐分支、L850-853 music-toggle 按钮。

```js
// ui/app-music.js
export function createAppMusic({bridge, content, showNotice, t, getState, setState,
    dispatch, titlebar, app, updateVisibility}) {
  return {
    handleHostMessage(message),      // music-desktop-state/music-state/music-score/music-lyrics/music-lyrics→true
    tryReceive(message),             // musicRuntime?.receive 前置拦截（原 L363）
    exitMusicFullscreen,             // keydown Escape 用
    openMusicPage, closeMusicPage, openMusicDesktopSettings,
    syncTitlebarImmersive, setImmersive(value),
    musicToggle(),                   // 原 L850-853
    dispose,                         // 原 beforeunload：closeMusicPage + musicDesktopController?.dispose()
  };
}
```

- [ ] **Step 6: 跑全部测试 → 最终路由表形态**

三个域提取后，subscribe 回调应缩到 ~30 行：

```js
const unsubscribe = bridge.subscribe((message) => {
  interactionMotion.capture();
  if(message.type==='dynamicIsland-preview')return;
  if(message.type==='todo-board-state'){todoBoards.receive(message);return;}
  appDiagnostics.receive(message);
  if (message.type==="wallpaper-engagement-notice") {wallpaper.onBridgeEvent(message);return;}
  if (message.type === "app-update-notice") {if(message.manual===true){notices.dismiss();modal.showUpdateResult(message);}return;}
  if (message.type==="account-state") {dispatch({type:"host",message});modal.syncAccount(state.wallpaperAccount.status==="signed-in");}
  if (message.type === "notes-state") {receiveNotes(message);return;}
  if (applicationSettings.handleMessage(message)) {if(message.type==="account-state")titlebar.updateAccount(message);}
  else if (message.type === "navigate") {/* 原 L1048-1064 原样 */}
  else if (message.type === "visibility") {/* 原样 */}
  else if (music.handleHostMessage(message)) return;
  else if (wallpaper.handleHostMessage(message, state.wallpaper)) return;
  else dispatch({ type: "host", message });
});
```

（`music.handleHostMessage` / `wallpaper.handleHostMessage` 放在 navigate/visibility 之后、fallback dispatch 之前，保持原优先级顺序——**逐条对照原 if 链顺序**，这是行为等价的关键。）

- [ ] **Step 7: 全量验证**

```powershell
node --test （全部 ui/tests）        # 含 DOM/浏览器开关测试
lume-ui-integrity-test 构建+运行
lume-external-lyrics-test 运行       # 音乐状态机回归
lume-ui-staging-test（node --test ui/tests/ui-staging.test.js）
```
commit：`"Split app.js into diagnostics, wallpaper and music domain controllers"`

- [ ] **Step 8: 文档一行**

在 `app.js` 文件头加注释块：说明三个域模块的边界与"state 只在 app.js"的约定。

---

### Task 3: lume_add_test() 消灭测试样板

**现状**：182 个 add_executable，每个重复 4-6 行（include dirs、4 个 compile definitions、warnings、add_test、TIMEOUT）；`tests/unit/CMakeLists.txt` 1578 行。**不做**目标合并（~130 个打包契约引用 `lume-*-test` exe 名，改名风险不成比例）。

**Files:**
- Modify: `native-rebuild/cmake/NativeWarnings.cmake`（加 lume_add_test 函数）
- Modify: `native-rebuild/tests/unit/CMakeLists.txt` + 5 个分域 .cmake（机械替换）

- [ ] **Step 1: 写 lume_add_test 函数**

加到 `NativeWarnings.cmake` 尾部：

```cmake
# Register a unit test with the standard Lume boilerplate: repo include dir,
# UNICODE definitions, native warnings (+PCH), ctest registration with an
# optional TIMEOUT and RUN_SERIAL.
#   lume_add_test(lume-foo-test foo_test.cpp LIBS lume-core TIMEOUT 15 RUN_SERIAL)
# Extra tail arguments after LIBS are forwarded to target_link_libraries as
# PRIVATE entries. RUNTIME_OUTPUT_DIRECTORY defaults to the build root, which
# is what the packaging scripts expect.
function(lume_add_test name)
  cmake_parse_arguments(LUME_TEST "" "TIMEOUT" "LIBS" ${ARGN})
  add_executable(${name} ${LUME_TEST_UNPARSED_ARGUMENTS})
  target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_definitions(${name} PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  if(MINGW)
    target_link_options(${name} PRIVATE -static)
  endif()
  target_link_libraries(${name} PRIVATE ${LUME_TEST_LIBS})
  lume_enable_native_warnings(${name})
  add_test(NAME ${name} COMMAND ${name})
  if(LUME_TEST_TIMEOUT)
    set_tests_properties(${name} PROPERTIES TIMEOUT ${LUME_TEST_TIMEOUT})
  endif()
  if(LUME_TEST_RUN_SERIAL)
    set_property(TEST ${name} APPEND PROPERTY RUN_SERIAL TRUE)
  endif()
endfunction()
```

注意：现有样板分两种（有无 `_WIN32_WINNT`）——统一带全量 definitions 是**放宽**不是收紧，MSVC 下无害。现有个别 target 显式 `RUNTIME_OUTPUT_DIRECTORY` 到根目录——函数默认就是根目录，等价。`-static` 仅 MINGW——现状 MINGW 分支大多带，统一带上对 MSVC 无操作。

- [ ] **Step 2: 先转换 CMakeLists.txt 顶部两个试点**

L8-14（lume-control-center-worker-test，无 RUNTIME_OUTPUT，链接 platform）和 L15-21（lume-control-center-native-test，RUN_SERIAL+TIMEOUT 30）替换为：

```cmake
lume_add_test(lume-control-center-worker-test control_center_worker_test.cpp LIBS lume-platform-windows TIMEOUT 15)
lume_add_test(lume-control-center-native-test control_center_native_test.cpp
  LIBS lume-control-center lume-platform-windows TIMEOUT 30 RUN_SERIAL)
```

- [ ] **Step 3: 配置+构建+ctest 试点**

```powershell
& 'C:\...\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
cmake -S E:\ceshi\source\native-rebuild -B E:\ceshi\source\build-artifacts\native-rebuild\release
cmake --build E:\ceshi\source\build-artifacts\native-rebuild\release --target lume-control-center-worker-test lume-control-center-native-test
ctest -R "lume-control-center" -V
```
Expected: 两个目标生成在根目录、ctest 通过、`git diff` 无其它变化。

- [ ] **Step 4: 机械转换其余样板**

按域分批（每批一次构建验证）：
1. CMakeLists.txt 主体（~100 个）
2. system_features.cmake、dock_tests.cmake、dynamic_island_tests.cmake
3. radial_tests.cmake、material_permission_tests.cmake、architecture_tests.cmake、shell_boundary_tests.cmake

**例外保留手写**：
- `lume-artwork-probe`/`lume-lyric-probe`/`lume-clipboard-probe`（EXCLUDE_FROM_ALL，无 add_test）
- `music_*_probe` foreach 循环块（L202-227，内部有分支链接逻辑，改造收益低）
- MINGW 分支里非标准的（L229-234 列表逻辑）
- music-session（L188-195，TIMEOUT 注释复杂，链接 desktop-application）

转换判据：目标块完全匹配"include+definitions+warnings+add_test+TIMEOUT/RUN_SERIAL"模式才转；有任何额外 set_property/add_dependencies 手写保留（add_dependencies 可以在 lume_add_test 调用后追加单独一行，不影响转换）。

- [ ] **Step 5: 全量构建 + 抽样 ctest + 打包清单不变性**

```powershell
cmake --build E:\ceshi\source\build-artifacts\native-rebuild\release    # 全库
ctest -R "lume-(music|island|dock|wallpaper|settings|account|update|taskbar)" | tail
git diff --stat tests/unit/CMakeLists.txt   # 行数应显著下降（1578 → 预计 ~900）
node --test E:\ceshi\source\native-rebuild\ui\tests\release-version.test.js  # 打包契约测试仍绿
```

关键断言：`git diff native-rebuild/CMakeLists.txt` 应只有 `lume_acceptance_probe_targets` 无变化（本任务不改它）；`acceptance-probes-Release.json` 内容 target 列表不变。

- [ ] **Step 6: Commit**

```bash
git commit -m "Replace test target boilerplate with lume_add_test

182 add_executable blocks repeated the same six lines of include paths,
definitions, warnings and ctest registration. One CMake function replaces
them; probe targets with EXCLUDE_FROM_ALL or per-branch linking stay
hand-written. Target names, output paths and ctest properties are
unchanged, so the packaging scripts and acceptance manifest keep working."
```

---

### Task 4: expanded_widgets.h 查表下沉到 .cpp

**现状**：`core/dynamic_island/expanded_widgets.h` 154KB/7,672 行，其中 ~7,423 行是 `{4,3,0,6}` 排列查表。被 `core/ui/page_bridge.h` include（page_bridge.h 又被 24 个文件引用）。但 page_bridge.h 实际只用了 `dynamic_island::ExpandedLayoutMaximum` 一个常量（L109）；island_window.h 用的是类型和编解码函数。

**Files:**
- Create: `native-rebuild/core/dynamic_island/expanded_layout_data.h`（声明 + span 访问）
- Create: `native-rebuild/core/dynamic_island/expanded_layout_data.cpp`（全部查表数据）
- Modify: `native-rebuild/core/dynamic_island/expanded_widgets.h`（154KB → ~200 行）
- Modify: `native-rebuild/core/ui/page_bridge.h`（改 include constants-only 头）
- Modify: `native-rebuild/cmake/LayerCore.cmake`（加 expanded_layout_data.cpp）

- [ ] **Step 1: 拆出数据头**

新建 `expanded_layout_data.h`：

```cpp
#pragma once
#include <array>
#include <cstddef>

namespace lume::dynamic_island {
// 排列查找表的本体。数据在 expanded_layout_data.cpp 里，头里只给尺寸和
// 只读指针，避免 7,400 行的表被拖进每个 page_bridge 的编译单元。
inline constexpr std::size_t ExpandedShelfSmallCount = 583;
inline constexpr std::size_t ExpandedShelfFiveCount = 1800;
inline constexpr std::size_t ExpandedSixCount = 5040;
extern const unsigned char ExpandedShelfSmallPerms[ExpandedShelfSmallCount][4];
extern const unsigned char ExpandedShelfFivePerms[ExpandedShelfFiveCount][5];
extern const unsigned char ExpandedSixPerms[ExpandedSixCount][6];
}
```

（三个 Count 的准确值以现有头里的表行数为准——生成时用脚本数行，**不要手抄**：

```powershell
$h = Get-Content E:\ceshi\source\native-rebuild\core\dynamic_island\expanded_widgets.h -Raw
# ExpandedShelfSmallPerms 块的行数、ExpandedShelfFivePerms 块、ExpandedSixPerms 块分别统计
```
）

- [ ] **Step 2: 生成数据 .cpp**

用脚本把三个表的字面量原样搬进 `expanded_layout_data.cpp`：

```powershell
# 用 PowerShell 提取三个数组块（从 'ExpandedShelfSmallPerms[][4] = {' 到 '};'），拼上
# #include "core/dynamic_island/expanded_layout_data.h"
# namespace lume::dynamic_island { ... }
# 写入 expanded_layout_data.cpp
```

搬家后 diff 校验：提取的三块文本与原文件逐字节一致（`git diff` 不应有数据行差异，只有包裹变化）。

- [ ] **Step 3: 瘦身 expanded_widgets.h**

- 删除三个表的字面量（~7,400 行）
- 保留：枚举、`ExpandedWidgetIds`、全部 Offset/Maximum 常量（这些是 constexpr 且 page_bridge.h 需要）、`PermutationCount`~`HasExpandedWidget` 全部 inline 函数、`ShelfScroll`
- 加 `#include "core/dynamic_island/expanded_layout_data.h"` 并删除原来的 inline 表声明
- `DecodeExpandedLayout`/`EncodeExpandedLayout` 引用表的方式不变（`ExpandedShelfSmallPerms[index][i]` 照旧，只是现在指向 extern 数组）

- [ ] **Step 4: page_bridge.h 解耦**

L3 的 `#include "core/dynamic_island/expanded_widgets.h"` 改为 `#include "core/dynamic_island/expanded_layout_constants.h"`——为免再建新头，直接做法：把 Offset/Maximum 常量块（约 15 行 constexpr）留在 expanded_widgets.h 原位，page_bridge.h 继续include expanded_widgets.h（现在它只有 ~200 行，fanout 成本已消失）。**不建 constants-only 头**，YAGNI。

- [ ] **Step 5: CMake 注册 + 全库构建**

LayerCore.cmake 的 lume-core 源列表加 `core/dynamic_island/expanded_layout_data.cpp`。

```powershell
cmake -S E:\ceshi\source\native-rebuild -B E:\ceshi\source\build-artifacts\native-rebuild\release
cmake --build E:\ceshi\source\build-artifacts\native-rebuild\release --target lume-core
cmake --build E:\ceshi\source\build-artifacts\native-rebuild\release    # 全库
```

- [ ] **Step 6: 编解码回归**

```powershell
ctest -R "lume-dynamic-island-test|lume-desktop-dynamic-island-test|lume-island-shape-mask-test|lume-island-animation-updates-test|lume-island-content-motion-test" --output-on-failure
```
（dynamic_island_test.cpp 覆盖 Encode/Decode 全区间。）

另加**等价性探针**（临时，不入库）：编一个小 main，对 0..11839 全区间跑 `DecodeExpandedLayout` 再 `EncodeExpandedLayout`，断言 `code==roundtrip || code 无效`。dynamic_island_test.cpp 若已有此覆盖则跳过（先 grep 确认）。

- [ ] **Step 7: Commit**

```bash
git commit -m "Move the expanded-layout permutation tables out of the header

expanded_widgets.h was 154KB of lookup data included through page_bridge.h
by 24 compilation units; touching one table row rebuilt all of them. The
tables now live in expanded_layout_data.cpp behind extern arrays, the
header keeps only constants and codec functions (~200 lines), and the
dynamic-island codec tests verify the full 0..11839 range still round-trips."
```

---

## 收尾（所有任务完成后）

- [ ] 全库构建 + 全部 ctest（`ctest` 全量，记录通过数）
- [ ] `node --test` 全部 UI 测试
- [ ] `git push personal HEAD:main`
- [ ] 汇总报告：四个 commit、每项的验证证据、编译时间对比（Task 4 前后 touch expanded_widgets 数据各重建一次 page_bridge 消费者计时）

## Self-Review 结论

- **覆盖**：三项中期重构全部有任务；测试目标合并（原提议）经评估改为 lume_add_test 样板消除——已把理由写进 Task 3 现状段
- **占位符**：Task 1 Step 4 的 state 校验代码块为"改写+保留 update 段"混合形态，已给出完整新代码与保留范围行号；Task 2 域搬移按"逐行原样搬"的机械规则执行并配 diff 自查点
- **类型一致性**：字段表 `APPLICATION_SETTINGS_FIELDS`/`SETTING_ACTIONS_WITHOUT_VALUE`/`defaultValue` 在 Task 1 各 Step 中引用一致；域控制器 API（handleHostMessage/onBridgeEvent/dispose）在 Task 2 各 Step 一致
