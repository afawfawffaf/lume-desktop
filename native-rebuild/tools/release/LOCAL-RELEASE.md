# 本地发布

在 PowerShell 中执行：

```powershell
& D:\_Lume\work\native-rebuild\tools\release\Publish-Local.ps1
```

默认仅编译、运行回归测试、生成完整安装目录并校验文件，不停止正式版。
产物及报告放在 `work\build-artifacts\local-release\时间戳`。

确认需要更新当前安装时：

```powershell
& D:\_Lume\work\native-rebuild\tools\release\Publish-Local.ps1 -Deploy
```

脚本正常退出旧版，备份整个安装目录及顶层用户配置，再替换并启动新版。
安装目录默认 `D:\Lume`，可通过 `-InstallDirectory` 指定已有安装。
旧目录位于 `D:\_Lume\_rollback`，启动校验失败时自动还原旧目录。
脚本保留现有安装中的个人文件、壁纸、运行时和同步配置；不删除备份。

## 输入诊断

鼠标逐帧命中和滚动日志默认关闭。排查点击问题时，在启动 Lume 前设置
`LUME_ISLAND_INPUT_LOG=1`，退出 Lume 并去掉该变量后恢复默认。

## 剪贴板写入

界面先更新内存记录，后台在操作停止 350 毫秒后合并保存；持续操作最多等 1.5 秒。
正常退出会等待尚未完成的保存。强制终止可能丢失最后约 1.5 秒内的变更。
