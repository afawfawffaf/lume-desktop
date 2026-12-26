<div align="center">

<img src="native-rebuild/packaging/notification-identity/Assets/Square150x150Logo.png" width="72" alt="Lume 标志" />

# Lume Desktop

**为 Windows 10 / 11 x64 打造的桌面工具**

用动态壁纸铺满屏幕，把常用应用放进 Dock，让歌词跟着音乐浮在桌面上。

[![下载 Lume](https://img.shields.io/badge/%E4%B8%8B%E8%BD%BD_Lume-5265DC?style=for-the-badge)](https://afawfawffaf.github.io/lume-desktop/)
[![所有版本](https://img.shields.io/badge/%E6%89%80%E6%9C%89%E7%89%88%E6%9C%AC-303747?style=for-the-badge&logo=github)](https://github.com/afawfawffaf/lume-desktop/releases)

[快速上手](#开始使用) · [功能一览](#功能一览) · [音乐设置](#音乐设置) · [构建指南](BUILDING.md) · [反馈问题](https://github.com/afawfawffaf/lume-desktop/issues)

<a href="https://afawfawffaf.github.io/lume-desktop/media/lume-tour.mp4">
  <img src="docs/media/lume-tour.gif" width="640" alt="从 Dock 打开 Lume，浏览壁纸库、桌面组件和本地音乐" />
</a>

<sub>Dock 启动 · 壁纸库 · 桌面组件 · 本地音乐　｜　<a href="https://afawfawffaf.github.io/lume-desktop/media/lume-tour.mp4">观看高清演示 ↗</a></sub>

</div>

本仓库由 [@afawfawffaf](https://github.com/afawfawffaf) 基于 [Lume 上游项目](https://github.com/HloongDev/lume-desktop) 继续开发，属于非官方衍生版本。[来源与贡献](PROVENANCE.md) · [AGPL-3.0](LICENSE)

## 开始使用

1. **安装并启动**　从 [下载页](https://afawfawffaf.github.io/lume-desktop/) 获取完整包。使用便携包时，解压后运行 `LumeLauncher.exe`。
2. **布置桌面**　选一张壁纸，开启 Dock 和灵动岛，再把时钟、天气或待办放到顺手的位置。
3. **试试桌面歌词**　播放音乐，双击音乐卡片展开歌词。右键把背景设为「无」，就能透过歌词看到当前壁纸。

> [!NOTE]
> 下方介绍的是 `main` 分支的功能。安装包与源码分开更新，具体功能以 [各版本说明](https://github.com/afawfawffaf/lume-desktop/releases) 为准。
>
> **使用 1.1.6 时请选文件名带 `-fixed` 的修复版**，原版可能在启动时崩溃。

<details>
<summary><strong>安装与排障 · 旧版下载、界面空白、动态壁纸与材质问题</strong></summary>

首次发布的 `LumeSetup-1.1.6.exe` 与 `Lume-Complete-x64-1.1.6-8b1c0266.zip` 内含一个会导致启动崩溃的 `LumeGlass.dll`，已从 release 撤下。请下载带 **`-fixed`** 后缀的修复版（`LumeSetup-1.1.6-fixed.exe` / `Lume-Complete-x64-1.1.6-fixed.zip`）。修复版与原始 1.1.6 功能一致，仅替换了该 DLL。

已有的 [v1.0.8 便携包](https://github.com/afawfawffaf/lume-desktop/releases/tag/v1.0.8-portable) 是较早版本，不包含本文所述的全部改进。

- 支持环境：Windows 10 / 11 x64。具体视觉效果取决于 Windows 版本、显卡与运行环境。
- WebView2 界面需要 Microsoft Edge WebView2 Runtime。
- 动态壁纸需要 mpv 运行时。上述旧版便携包不含 `mpv.exe`，相关补充方式以其发布说明为准。
- **玻璃/磨砂材质需要 Windows Graphics Capture 能抓取桌面窗口。** 若同时运行 TranslucentTB、ExplorerPatcher 等接管任务栏或桌面层的工具，捕获会被系统拒绝，材质将退化为透明。同一时刻只能有一个程序接管任务栏，请二选一。

大多数 Windows 10 / 11 电脑已经安装 WebView2 Runtime。如果启动 Lume 后界面空白、无法加载，
或系统提示缺少 WebView2，请打开[微软 WebView2 官方下载页](https://developer.microsoft.com/microsoft-edge/webview2/consumer/)，
下载并安装 **Evergreen Standalone Installer · x64**。安装完成后重新运行 `LumeLauncher.exe`；仍无法加载时重启一次电脑。

</details>

## 功能一览

| 功能 | 可以做什么 |
| :--- | :--- |
| 壁纸与材质 | 切换静态或动态壁纸，设置播放列表和轮换时间，浏览 Wallpaper Engine 本地创意工坊资源 |
| 灵动岛 | 悬停展开播放控制，钉住歌词，查看通知、剪贴板和暂存文件 |
| 音乐与歌词 | 在音乐卡片和全屏歌词之间切换，搭配 17 种歌词样式、自选背景或 B 站 MV |
| 桌面组件 | 添加时钟、日历、天气、黄历、待办、性能监测和音频频谱 |
| Dock 与启动台 | 启动常用应用，收纳桌面图标、文件和文件夹 |
| 任务栏与控制中心 | 设置任务栏透明和自动隐藏，调节音量、亮度，管理网络与蓝牙 |

<details>
<summary><strong>灵动岛 · 播放控制、剪贴板与文件暂存</strong></summary>

灵动岛展开后可以自由排列七个面板，包括音乐、日历天气、专注、系统、待办、时钟和 Shelf。

- **音乐**　切歌、暂停、调节进度和音量。钉住小灵动岛后，歌词会保持可见。播放时胶囊里的颜文字会随着音乐变化，暂停时换成困倦脸。
- **Shelf**　查看、固定或移除剪贴板记录。把文件拖入面板即可暂存，右键可复制或清空。
- **外观与交互**　选择两侧显示的信息，调整尺寸、形状、材质、动画和悬停展开方式。

</details>

<details>
<summary><strong>桌面组件 · 各组件用途与操作</strong></summary>

| 组件 | 用途 |
| --- | --- |
| 时钟与日历 | 查看时间、日期与月视图 |
| 天气与黄历 | 查看天气、农历和每日宜忌 |
| 待办清单 | 在桌面记录、编辑和完成任务 |
| 性能监测 | 查看 CPU、GPU、内存与网络状态 |
| 音频频谱 | 跟随电脑正在播放的声音显示频谱 |
| 图标收纳 | 集中整理快捷方式、文件和文件夹 |
| Dock 与启动台 | 打开常用应用，组织应用入口 |
| 通知与提醒 | 灵动岛展示系统通知，支持本地提醒 |

桌面卡片采用简洁外观，关闭组件等操作可从右键菜单进入。

</details>

## 音乐设置

<div align="center">

<img src="docs/media/fullscreen-lyrics-demo.gif" width="720" alt="全屏桌面歌词演示，从歌词卡片的右键菜单切换到桌面全景" />

<sub>全屏桌面歌词 · 右键点击歌词大卡片，选择「全屏桌面歌词」。按 Esc 返回卡片。</sub>

</div>

双击音乐卡片展开歌词，右键打开菜单，就能更换样式、字体、颜色、特效和背景。

<details>
<summary><strong>17 种歌词样式与背景</strong></summary>

云阶 · 浮名 · 商籁 · 画境 · 3D · 绘光 · 心象 · 倾诉 · 群唱 · 镜台 · 时计 · 流光 · 凝彩 · 回环 · 雾笺 · 花火 · 静止

不同样式保留各自的排版、动画与视觉表现；还可以搭配雨窗、雪天、星河等特效，调整字体、颜色与动画强度。其中回环、雾笺、花火、静止来自 Folia 0.8.2 的一组样式。

背景可以选电脑里的图片、视频或 Lume 本地壁纸。选择「无」会透出当前桌面，也能看到 Wallpaper Engine 等软件正在播放的壁纸。这种效果由透明窗口实现，无需导入壁纸或接入其他软件的接口。

</details>

<details>
<summary><strong>全屏歌词 · 保留 Dock 和指定组件</strong></summary>

选择「全屏桌面歌词」后，仍可通过 Dock 打开应用。按 `Esc` 或通过右键菜单返回卡片，原来的位置、大小和背景都会保留。

在音乐设置中打开「全屏歌词中的桌面组件」，可单独选择哪些已启用的组件继续显示。退出全屏后，Dock、时钟、天气等组件会恢复原来的显示状态。

</details>

<details>
<summary><strong>B 站 MV · 搜索、锁定、悬浮窗与画面同步</strong></summary>

开启 MV 背景后，Lume 会根据当前歌曲的歌名、UP 主、时长和播放量自动匹配 B 站视频。暂停音乐时，视频同步暂停。

| 想做什么 | 操作 |
| --- | --- |
| 手动选 MV | 搜索歌名，从前三条结果中选定视频。切歌后仍会自动匹配。 |
| 切歌时保留画面 | 点「锁定当前画面」。要恢复自动匹配，点「取消锁定（跟随歌曲）」。 |
| 置顶音乐卡片 | 在音乐设置的「悬浮卡片」中点「脱离应用悬浮显示」，再点「收回悬浮卡片」即可还原。无需开启 MV。 |
| 让画面跟上音乐 | 用「画面偏移」按 1 秒或 5 秒前后调整，范围为 ±60 秒。每个视频单独记忆。 |

</details>

<details>
<summary><strong>B 站账号 · 扫码登录与画质</strong></summary>

未登录时 B 站只提供 480P。扫码登录后可解锁更高画质：

1. 在音乐卡片右键菜单或音乐设置里点「B 站账号 · 画质设置」
2. 点「获取二维码」，用 B 站手机客户端扫码
3. 状态依次显示「等待扫码」→「已扫码」→「已登录」

登录态用 Windows DPAPI 加密保存在本机，重启 Lume 后自动恢复，不需要每次重新扫码。

可用画质（由高到低）：`8K / HDR / 4K / 1080P60 / 1080P+ / 1080P / 720P / 480P`。默认取最高档；某个视频本身没有那一档时，自动降级到该视频实际支持的最高画质。

> 登录凭据只保存在原生侧，不会进入页面、日志或任何状态帧；页面只读到「是否登录」和「画质上限」。B 站账号仅用于 MV 和画质设置，与音乐账号相互独立。

</details>

<details>
<summary><strong>LX Music · 同步歌词与管理本地音乐目录</strong></summary>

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

「下载 LX 歌单音频」需要自行配置可用的音频解析服务。1.1.8 完整包内附 ffprobe，用于检查新增音频的格式、时长和音质。仅同步歌词不依赖此工具。
歌词入口固定只补歌词，不会下载音频或重新导入整个目录。音频下载会在所选目录保存
`.lume-lx-audio-index.json` 来复用同一录音，切换歌单或调整顺序后也不会另起文件名；请保留此文件。
`lxsync-config.json` 可放在程序旁，支持 `resolver`、`db`、`out`、`list`；命令行参数优先，
界面中选择的数据库和音乐目录也优先于配置。同步歌词不会修改 LX 的数据库。

</details>

## 开发与构建

Lume 使用 **C++17 + WebView2**。原生层负责窗口管理、桌面交互和系统集成，设置页和部分音乐界面由 HTML、CSS 与 JavaScript 实现。

[完整构建指南](BUILDING.md) · [本地发布说明](native-rebuild/tools/release/LOCAL-RELEASE.md) · [来源与贡献](PROVENANCE.md)

仓库包含客户端源码，不包含账号、壁纸目录、下载与更新等服务端实现。

<details>
<summary><strong>快速构建 · Windows x64</strong></summary>

准备 Visual Studio 2022 Build Tools（C++ 桌面开发）、Windows SDK、CMake 3.25+ 和 Ninja。在 **x64 Native Tools Command Prompt for VS 2022** 中执行：

```bat
git clone https://github.com/afawfawffaf/lume-desktop.git
cd lume-desktop\native-rebuild
chcp 65001
cmake --preset windows-release
cmake --build --preset windows-release
```

产物位于仓库根目录下的 `build-artifacts/native-rebuild/release/`。首次配置需要联网获取 WebView2 SDK；动态壁纸还需要单独准备 mpv 运行时。

</details>

<details>
<summary><strong>源码目录</strong></summary>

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

</details>

<details>
<summary><strong>本仓库的改进与上游来源</strong></summary>

桌面框架、壁纸、Dock、灵动岛、桌面组件与音乐等基础能力来自 Lume 上游；歌词样式、音乐视觉效果及其他依赖的来源另见 [THIRD-PARTY.md](THIRD-PARTY.md)。上面的功能介绍描述当前版本的使用体验，不表示所有功能均由本仓库原创。

本仓库在这些基础上进行了以下改进：

- **灵动岛交互**：扩展剪贴板历史与文件暂存，改进分页、固定、单项移除和失效文件提示，修正紧凑歌词常驻行为。紧凑胶囊新增随机音乐颜文字：播放中每几秒从百余个兴奋表情池里随机换一个，暂停时显示困倦脸，颜色与展开页频谱条同步扫过彩虹色环。
- **音乐频谱**：音频分析改用对数分频（50Hz 至采样率上限），自动增益随音量平滑，展开页频谱条按彩虹色相渐变，胶囊里的颜文字与频谱共用同一色相公式。
- **音乐卡片与背景**：修复自选背景在不同歌词样式中的呈现，接入 Lume 本地壁纸，并保留复用样式原有的视觉效果。
- **全屏桌面歌词**：增加全屏与还原交互，修复透明窗口遮挡 Dock 点击的问题。
- **独立组件显示控制**：单独保存全屏歌词下的组件显示选择，不覆盖组件原有设置。
- **验证与发布流程**：补充相关原生、前端和浏览器测试，完善本地安装备份、替换与启动校验。

对应提交和实现位置见 [PROVENANCE.md](PROVENANCE.md)。

</details>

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
