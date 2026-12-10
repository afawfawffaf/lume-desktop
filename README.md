<div align="center">

<img src="native-rebuild/packaging/notification-identity/Assets/Square150x150Logo.png" alt="Lume 标志" width="96" />

# Lume

**让壁纸、音乐与日常工具，共同成为你的桌面。**

为 Windows 打造的桌面美化与效率工具，集动态壁纸、灵动岛、Dock、桌面组件和音乐歌词于一体。

[![Windows](https://img.shields.io/badge/Windows-10%20%2F%2011-0078D4?logo=windows&logoColor=white)](#开始使用)
[![C++](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)](#开发与构建)
[![License](https://img.shields.io/badge/License-AGPL--3.0-blue)](LICENSE)

[**下载 Lume**](https://afawfawffaf.github.io/lume-desktop/) · [了解功能](#让桌面按你的习惯工作) · [开始使用](#开始使用) · [从源码构建](BUILDING.md) · [反馈问题](https://github.com/afawfawffaf/lume-desktop/issues)

</div>

---

> **项目来源与维护者**：本仓库是基于 [Lume 上游项目](https://github.com/HloongDev/lume-desktop) 开发的衍生版本，由 [@afawfawffaf](https://github.com/afawfawffaf) 维护。上游原作者与第三方贡献者保留各自代码及资源的版权；本仓库的维护者负责后续改进与发布，不代表上游官方。详细来源、基线和改动记录见 [来源与贡献说明](PROVENANCE.md)。

Lume 把经常需要打开窗口查看的信息，放回桌面：一眼看到时间和待办，在灵动岛切换歌曲，从 Dock 打开常用应用，也可以让歌词浮在正在播放的壁纸上。

你可以只开一个时钟，也可以搭配一整套桌面布局。组件按需启用，位置、样式和显示方式由你选择。

## 让桌面按你的习惯工作

| 想做什么 | Lume 提供什么 |
| --- | --- |
| 给桌面换一种氛围 | 静态与动态壁纸，搭配透明、磨砂和玻璃材质 |
| 少切换几个窗口 | 灵动岛展示音乐、时间与状态信息，提供播放控制和剪贴板入口 |
| 更快找到常用应用 | Dock、启动台与桌面图标收纳 |
| 让音乐融入桌面 | 音乐卡片、13 种歌词样式、自选背景与全屏桌面歌词 |
| 把日常信息放在眼前 | 时钟、日历、天气、黄历、待办清单、性能监测与音频频谱 |
| 保持自己的桌面布局 | 按需开启组件，调整外观，在全屏歌词中单独控制组件显示 |

### 灵动岛：随手可用的小空间

灵动岛将常看的信息和常用操作集中在桌面上的一个小区域。

- **音乐控制**：查看歌曲与播放状态，切歌、暂停，调整进度和音量。
- **信息组合**：选择左右两侧显示的信息，搭配不同的展开组件与样式。
- **剪贴板与文件暂存**：查看剪贴板历史、固定或移除条目，暂存文件并查看路径。
- **外观调整**：选择尺寸、形状、材质和动画效果，配置悬停展开等交互。
- **歌词常驻**：钉住小灵动岛，让紧凑的歌词区域保持可见。
- **音乐颜文字**：播放音乐时，紧凑胶囊会用随机轮换的颜文字代替频谱条，表达歌曲的能量；暂停时换成困倦脸。

### 音乐：从一张卡片，到整个桌面

播放音乐时，可以用小卡片查看歌曲，也可以双击展开为歌词大卡片。大卡片的右键菜单集中提供样式、字体、颜色、特效和背景设置。

**13 种歌词样式**

云阶 · 浮名 · 商籁 · 画境 · 3D · 绘光 · 心象 · 倾诉 · 群唱 · 镜台 · 时计 · 流光 · 凝彩

不同样式保留各自的排版、动画与视觉表现；还可以搭配雨窗、雪天、星河等特效，调整字体、颜色与动画强度。

**背景由你选择**

- 从电脑选择图片或视频。
- 使用 Lume 本地壁纸。
- 将背景设为「无」，透出桌面上正在显示的壁纸。

**全屏桌面歌词**

在歌词大卡片上右键，选择「全屏桌面歌词」，歌词会铺开到桌面；按 `Esc` 或通过右键菜单恢复卡片。恢复时保留原来的卡片位置、大小与背景选择。

透明歌词可以叠加在 Wallpaper Engine 等壁纸软件显示的壁纸上。这里通过透明窗口呈现桌面背景，不需要把壁纸导入 Lume，也不代表与 Wallpaper Engine 的接口进行了集成。

全屏歌词显示时，Dock 仍可用于打开应用。音乐设置中的「全屏歌词中的桌面组件」可以独立控制 Dock、时钟、天气等**已启用组件**在此模式下是否显示；退出全屏后恢复原来的显示安排，不改动组件原有设置。

### 桌面组件：需要什么，就留下什么

| 组件 | 用途 |
| --- | --- |
| 时钟与日历 | 查看时间、日期与月视图 |
| 天气与黄历 | 查看天气、农历和每日宜忌 |
| 待办清单 | 在桌面记录、编辑和完成任务 |
| 性能监测 | 查看 CPU、GPU、内存与网络状态 |
| 音频频谱 | 跟随电脑正在播放的声音显示频谱 |
| 图标收纳 | 集中整理快捷方式、文件和文件夹 |
| Dock 与启动台 | 打开常用应用，组织应用入口 |

桌面卡片采用简洁外观，关闭组件等操作可从右键菜单进入。

### 同步 LX 歌词

1. 在 LX Music 电脑版中打开需要同步的歌单。LX 已播放并缓存的歌词可以直接读取。
2. 打开 Lume 的音乐页，点击左侧「同步 LX 歌词」，选择自己的歌单。
3. 选择已有音乐的文件夹，音频文件按 `歌名 - 歌手.mp3` 等命名与歌单匹配。
   例如 `Song - Singer.flac` 对应同名 `.lrc`；当前只查所选目录，不递归匹配任意文件名。
4. 同步结束后查看新增、已有、未找到、写入失败、无可用音频的数量及未完成曲目。

音乐文件夹只需首次选择，重启后仍会自动使用；目录不存在时会重新询问。
如需调整，在音乐页点击「更换同步文件夹」。歌词同步和歌单音频下载共用此目录。

只同步歌词不下载或转码音频，无需配置音频解析服务，也无需另装 Python。
程序自动查找当前用户的 LX 数据；便携版或找不到数据库时，可选择 `LxDatas/lx.data.db`。
有效的已有 `.lrc` 会保留，空文件和无效歌词会补齐；LX 缓存中的逐字时间、翻译、音译另存为
`.lx.lrc`、`.t.lrc`、`.r.lrc`，由 Lume 一并读取。当前播放的本地歌曲也会刷新歌词。
音频缺少内嵌封面时，会尝试从 LX 的歌曲信息补齐同名 `.cover.jpg` / `.cover.png`，
同步结束后刷新列表封面，无需重新下载或改写音频文件。
没有缓存时尝试联网匹配歌名、歌手和时长；网络不可用或没有匹配内容时会如实报告，无法保证每首歌都有歌词。

「下载 LX 歌单音频」用于下载缺少的音频，需要用户自行配置可用的音频解析服务。
歌词入口固定只补歌词，不会下载音频或重新导入整个目录。音频下载会在所选目录保存
`.lume-lx-audio-index.json` 来复用同一录音，切换歌单或调整顺序后也不会另起文件名；请保留此文件。
`lxsync-config.json` 可放在程序旁，支持 `resolver`、`db`、`out`、`list`；命令行参数优先，
界面中选择的数据库和音乐目录也优先于配置。同步歌词不会修改 LX 的数据库。

## 开始使用

### 下载与版本

前往 [Releases](https://github.com/afawfawffaf/lume-desktop/releases) 查看已发布的安装包或便携包，并阅读对应版本说明。

> **1.1.6 用户请注意**：首次发布的 `LumeSetup-1.1.6.exe` 与 `Lume-Complete-x64-1.1.6-8b1c0266.zip` 内含一个会导致启动崩溃的 `LumeGlass.dll`，已从 release 撤下。请下载带 **`-fixed`** 后缀的修复版（`LumeSetup-1.1.6-fixed.exe` / `Lume-Complete-x64-1.1.6-fixed.zip`）。修复版与原始 1.1.6 功能一致，仅替换了该 DLL。

**`main` 是当前开发源码，发布包按各自的版本提供功能。** 源码更新与安装包发布分开进行，仓库中的新功能不一定已经进入已有发布包。已有的 [v1.0.8 便携包](https://github.com/afawfawffaf/lume-desktop/releases/tag/v1.0.8-portable) 是较早版本，不包含本文所述的全部改进。

- 支持环境：Windows 10 / 11 x64。具体视觉效果取决于 Windows 版本、显卡与运行环境。
- WebView2 界面需要 Microsoft Edge WebView2 Runtime。
- 动态壁纸需要 mpv 运行时。上述旧版便携包不含 `mpv.exe`，相关补充方式以其发布说明为准。
- **玻璃/磨砂材质需要 Windows Graphics Capture 能抓取桌面窗口。** 若同时运行 TranslucentTB、ExplorerPatcher 等接管任务栏或桌面层的工具，捕获会被系统拒绝，材质将退化为透明。同一时刻只能有一个程序接管任务栏，请二选一。

大多数 Windows 10 / 11 电脑已经安装 WebView2 Runtime。如果启动 Lume 后界面空白、无法加载，
或系统提示缺少 WebView2，请打开[微软 WebView2 官方下载页](https://developer.microsoft.com/microsoft-edge/webview2/consumer/)，
下载并安装 **Evergreen Standalone Installer · x64**。安装完成后重新运行 `LumeLauncher.exe`；仍无法加载时重启一次电脑。

### 第一次打开，建议这样体验

1. **先设置壁纸。** 选择喜欢的背景，确定桌面的整体风格。
2. **开启 Dock 和灵动岛。** 放入常用应用，选择想在灵动岛中看到的信息。
3. **添加两三个组件。** 从时钟、天气或待办开始，再按需要调整位置与样式。
4. **播放一首歌。** 打开音乐卡片，双击展开，右键切换歌词样式与背景。
5. **试试透明歌词。** 将大卡片背景设为「无」，或进入全屏桌面歌词，让歌词与当前壁纸一起呈现。

不需要一次开启全部功能；从自己每天会用到的部分开始即可。

## 开发与构建

Lume 使用 **C++17 原生 Windows 宿主 + WebView2 界面**。窗口管理、桌面交互与系统能力位于原生层，设置和部分音乐界面由 HTML、CSS 与 JavaScript 实现。

### 快速构建

准备 Visual Studio 2022 Build Tools（C++ 桌面开发）、Windows SDK、CMake 3.25+ 和 Ninja。在 **x64 Native Tools Command Prompt for VS 2022** 中执行：

```bat
git clone https://github.com/afawfawffaf/lume-desktop.git
cd lume-desktop\native-rebuild
chcp 65001
cmake --preset windows-release
cmake --build --preset windows-release
```

产物位于仓库根目录下的 `build-artifacts/native-rebuild/release/`。首次配置需要联网获取 WebView2 SDK；动态壁纸还需要单独准备 mpv 运行时。

环境版本、运行时准备、测试与打包步骤请阅读 **[完整构建指南](BUILDING.md)**。

### 代码在哪里

| 路径 | 内容 |
| --- | --- |
| [`native-rebuild/apps/`](native-rebuild/apps/) | 主程序、启动器和辅助进程；功能协调与会话管理 |
| [`native-rebuild/core/`](native-rebuild/core/) | 模型、状态、协议与业务逻辑 |
| [`native-rebuild/platform/windows/`](native-rebuild/platform/windows/) | Windows 窗口、桌面交互、壁纸、材质与系统集成 |
| [`native-rebuild/ui/`](native-rebuild/ui/) | 设置页面、音乐界面、歌词与视觉资源 |
| [`native-rebuild/tests/`](native-rebuild/tests/) | 原生测试、集成验证与打包脚本 |
| [`native-rebuild/ui/tests/`](native-rebuild/ui/tests/) | JavaScript 与浏览器测试 |
| [`native-rebuild/tools/`](native-rebuild/tools/) | 资源生成、诊断与本地发布工具 |
| [`native-rebuild/packaging/`](native-rebuild/packaging/) | 安装程序与通知身份打包 |

本地构建、备份、替换安装与启动校验流程见 [本地发布说明](native-rebuild/tools/release/LOCAL-RELEASE.md)。该流程需要已有完整安装；首次构建请从上面的构建指南开始。

仓库包含客户端源码，不包含账号、壁纸目录、下载与更新等服务端实现。构建客户端不会同时部署这些服务。

## 来源与本仓库的改进

桌面框架、壁纸、Dock、灵动岛、桌面组件与音乐等基础能力来自 Lume 上游；歌词样式、音乐视觉效果及其他依赖的来源另见 [THIRD-PARTY.md](THIRD-PARTY.md)。上面的功能介绍描述当前版本的使用体验，不表示所有功能均由本仓库原创。

本仓库在这些基础上进行了以下改进：

- **灵动岛交互**：扩展剪贴板历史与文件暂存，改进分页、固定、单项移除和失效文件提示，修正紧凑歌词常驻行为。紧凑胶囊新增随机音乐颜文字：播放中每几秒从百余个兴奋表情池里随机换一个，暂停时显示困倦脸，颜色与展开页频谱条同步扫过彩虹色环。
- **音乐频谱**：音频分析改用对数分频（50Hz 至采样率上限），自动增益随音量平滑，展开页频谱条按彩虹色相渐变，胶囊里的颜文字与频谱共用同一色相公式。
- **音乐卡片与背景**：修复自选背景在不同歌词样式中的呈现，接入 Lume 本地壁纸，并保留复用样式原有的视觉效果。
- **全屏桌面歌词**：增加全屏与还原交互，修复透明窗口遮挡 Dock 点击的问题。
- **独立组件显示控制**：单独保存全屏歌词下的组件显示选择，不覆盖组件原有设置。
- **验证与发布流程**：补充相关原生、前端和浏览器测试，完善本地安装备份、替换与启动校验。

对应提交和实现位置见 [PROVENANCE.md](PROVENANCE.md)。

## 反馈与贡献

欢迎通过 [Issues](https://github.com/afawfawffaf/lume-desktop/issues) 报告问题或提出建议，也欢迎提交 Pull Request。

报告问题时，请尽量附上：

- Lume 版本或源码提交号，以及 Windows 版本。
- 从哪一步开始出现问题，预期结果和实际表现分别是什么。
- 必要的截图或日志；涉及壁纸、歌词、缩放或多屏时，补充对应设置。

**排查任务栏与材质问题前，先确认没有同类工具在运行。** TranslucentTB、ExplorerPatcher、TaskbarX 等程序会接管 Windows 的任务栏或桌面层，与 Lume 的透明任务栏和玻璃材质互斥。请退出这类程序（或关闭其开机自启）后重启 Lume 再观察；设置 → 问题反馈中的自检会列出检测到的冲突程序。

提交日志和截图前，请移除账号令牌、个人文件路径及其他不希望公开的信息。涉及界面或交互的修改，附上前后对比会更便于讨论。

## 开源与致谢

Copyright (C) 2026 Lume 作者。

以上保留上游版权声明。本仓库由 [@afawfawffaf](https://github.com/afawfawffaf) 维护，后续修改的记录见 [来源与贡献说明](PROVENANCE.md) 和 Git 历史；原有版权声明与署名继续保留。

本衍生版本沿用 **GNU Affero General Public License v3.0（AGPL-3.0）**，完整条款见 [LICENSE](LICENSE)。第三方代码与资源保留各自许可；来源、许可和再分发说明见 [THIRD-PARTY.md](THIRD-PARTY.md) 及对应目录的许可文件。

特别感谢 Folia Major 提供的歌词、音乐视觉效果与相关实现，Mineradio 的星河粒子效果，以及 TranslucentTB、mpv、Three.js、PixiJS、React 等开源项目。

代码许可不包含使用「Lume」名称、标志和图标的权利。分发修改版时，请使用自己的名称和图标。部分字体与皮肤资源有独立授权要求，请在再分发前查看对应说明。

在线音乐应在本人第三方账号已有的合法权限范围内使用，并遵守相关平台规则。本项目不提供或接受破解、解锁会员、绕过付费或下载、导出受保护内容的功能；与相关音乐平台无合作、授权或从属关系。歌曲、歌词、封面等内容的权利归各自权利人所有。

本程序按「现状」提供，不作任何担保，详见 [LICENSE](LICENSE)。
