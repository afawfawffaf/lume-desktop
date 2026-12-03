# Lume 下载页

该目录可直接作为 GitHub Pages 站点发布。页面只会把符合以下条件的 Release 资源显示为主下载：

1. Release 不是草稿或预发布版本；
2. Release 说明中包含 `<!-- lume-complete-runtime: mpv -->`；
3. 资源名为 `LumeSetup*.exe`、`Lume-Complete-x64*.zip`、`Lume-Full-x64*.zip` 或 `Lume-Portable-x64*.zip`；
4. 文件名不包含 `update`、`hotfix`、`source` 或 `sha256`。

这个约束用于避免将旧便携包或增量更新包误标为完整版。只有完整包通过 mpv 运行时、许可和干净目录启动验证后，才能在 Release 说明中加入上述标记。

正式发布后同时更新 `release.json`。下载页优先读取这个同源清单，避免 GitHub API 的匿名访问限额导致下载按钮不可用；API 仅作为未配置清单时的后备发现方式。
