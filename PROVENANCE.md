# 来源与贡献说明

本文件区分上游源码、第三方组件与本仓库后续修改，便于使用者和贡献者核查来源。功能名称、文件名和仓库归属本身不代表原创归属。

## 仓库身份

| 项目 | 说明 |
| --- | --- |
| 当前仓库 | [afawfawffaf/lume-desktop](https://github.com/afawfawffaf/lume-desktop) |
| 当前维护者 | [@afawfawffaf](https://github.com/afawfawffaf) |
| 项目性质 | 基于 Lume 上游源码开发和维护的衍生版本，不代表上游官方发布 |
| Lume 上游 | [HloongDev/lume-desktop](https://github.com/HloongDev/lume-desktop)；本地 Git 原记录地址为 `github.com/haloweem/lume-desktop`，该地址目前重定向到前述仓库 |
| 许可记录 | 根目录 [LICENSE](LICENSE)、[THIRD-PARTY.md](THIRD-PARTY.md) 及各组件随附的许可和来源文件 |

本文件截至 2026-12-03，根据仓库文件、Git 历史和上游地址整理。后续引入或替换代码与资源时，应同步更新相应来源记录。

## 上游基线与历史

当前开发线保留了上游源码历史。[SOURCE-REVISION.txt](SOURCE-REVISION.txt) 记录了所用 Lume 1.1.3 源码快照，其上游源码提交标识为 `e9eeb0fce69cda2c18d0a50e4ec4e44c680bea00`；公开源码仓库中的对应导出提交为 [c562298](https://github.com/HloongDev/lume-desktop/commit/c562298)。

这两个标识分别来自源码快照记录和公开仓库导出历史，不应混作同一个 Git 提交。`SOURCE-REVISION.txt` 用于保留基线出处，也不表示当前仓库仍与该快照完全一致；当前版本以本仓库具体提交为准。

本仓库原有 `main` 与后续开发线采用不同历史。提交 [feb2606](https://github.com/afawfawffaf/lume-desktop/commit/feb2606) 将已验证开发版本的文件发布到 `main`，并保留了两条历史。此操作用于整合发布，不代表整棵代码树均由当前维护者原创。

Lume 上游提供了桌面框架、壁纸、Dock、灵动岛、组件、音乐及其相关基础实现。本仓库继续使用和修改这些实现，原有署名及许可仍然适用。

## 第三方实现与资源

下面列出与主要展示功能直接相关的来源；完整清单以 [THIRD-PARTY.md](THIRD-PARTY.md) 及各目录随附记录为准。

| 来源 | 复用范围 | 核查位置 |
| --- | --- | --- |
| [Folia Major](https://github.com/chthollyphile/folia-major) | 歌词样式、音乐视觉效果、背景和材质，以及部分在线音乐协议 | [`native-rebuild/ui/music-visualizers/`](native-rebuild/ui/music-visualizers/)、相关目录的 `source/` 与 `manifest.json` |
| Mineradio，经 Folia 引入 | 星河粒子效果 | [`native-rebuild/ui/music-effects/`](native-rebuild/ui/music-effects/) 及第三方清单 |
| TranslucentTB | Windows 11 任务栏核心及相关补丁基础 | [`native-rebuild/vendor/taskbar-runtime/2026.1/`](native-rebuild/vendor/taskbar-runtime/2026.1/) |
| mpv 及其依赖 | 动态壁纸播放运行时 | [THIRD-PARTY.md](THIRD-PARTY.md)；预编译的 `mpv.exe` 不在本源码仓库中 |
| 其他库、字体、图标与皮肤 | 渲染、界面、数据处理与视觉资源 | [THIRD-PARTY.md](THIRD-PARTY.md) 和各自许可文件 |

例如，新增歌词样式的构建记录位于 [`reference-next/manifest.json`](native-rebuild/ui/music-visualizers/reference-next/manifest.json)，其中记录 Folia 版本 `0.7.21` 和提交 `bf7f24a527e52490b3e2852c7b379ba3552543d0`。该记录仅对应这一组资源，不代表所有 Folia 相关代码均来自同一版本。

当前展示的 13 种歌词样式包含这些复用实现。本仓库对背景适配、窗口交互和集成行为的改进，应与样式本身的来源区分。

## 本仓库的后续改进

下列条目记录本仓库开发线中的修改，不对所涉模块的全部代码主张原创。提交详情用于核查具体差异；表格并非完整贡献者名单。

| 改进 | 代表提交 | 主要实现位置 |
| --- | --- | --- |
| 剪贴板历史持久化 | [2323c0e](https://github.com/afawfawffaf/lume-desktop/commit/2323c0e) | 灵动岛与剪贴板相关实现 |
| 剪贴板及文件暂存交互，包括固定、分页与双击操作 | [8f46d9b](https://github.com/afawfawffaf/lume-desktop/commit/8f46d9b)、[a2a07cf](https://github.com/afawfawffaf/lume-desktop/commit/a2a07cf) | [`apps/shell/`](native-rebuild/apps/shell/)、[`platform/windows/dynamic_island/`](native-rebuild/platform/windows/dynamic_island/) |
| 音乐库封面和搜索修复 | [32f0714](https://github.com/afawfawffaf/lume-desktop/commit/32f0714) | 音乐库及其界面 |
| LX 歌单选择、同步状态与失败反馈 | [a2d643a](https://github.com/afawfawffaf/lume-desktop/commit/a2d643a)、[a9ba79e](https://github.com/afawfawffaf/lume-desktop/commit/a9ba79e) | [`tools/lxsync.py`](native-rebuild/tools/lxsync.py) 及音乐集成 |
| 歌词背景适配、本地壁纸、全屏与还原、Dock 点击修复、独立组件显示控制、紧凑歌词固定和卡片关闭按钮调整 | [362503c](https://github.com/afawfawffaf/lume-desktop/commit/362503c) | [`music_page_window.cpp`](native-rebuild/platform/windows/music/music_page_window.cpp)、[`music_page_session.cpp`](native-rebuild/apps/shell/music_page_session.cpp)、[`ui/`](native-rebuild/ui/) |
| 本地构建、回归验证、备份部署和启动校验 | [a2a07cf](https://github.com/afawfawffaf/lume-desktop/commit/a2a07cf)、[362503c](https://github.com/afawfawffaf/lume-desktop/commit/362503c) | [`tools/release/`](native-rebuild/tools/release/)、[`tests/`](native-rebuild/tests/)、[`ui/tests/`](native-rebuild/ui/tests/) |

上述提交中的维护者署名为 `afawfawffaf`。具体作者、提交者、时间和逐文件修改以 Git 历史为准；未来其他贡献者的署名同样应保留。

## 署名与发布说明

- 保留上游已有的版权声明、许可证、第三方来源及资源署名。
- 本仓库维护者身份不意味着获得上游代码、品牌或第三方资源的全部权利。
- 新增或修改代码时，记录实际修改范围、作者与日期；不要用维护者署名批量替换原作者署名。
- 对外介绍可使用：**“基于 Lume 开源项目开发，由 @afawfawffaf 维护，改进了灵动岛交互、歌词背景、全屏桌面歌词及组件显示控制。”**
- 本次文档修订不变更产品名、图标或任何现有许可证，也不表示已取得 Lume 名称、标志和图标的额外授权。
