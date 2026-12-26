[CmdletBinding()]
param([Parameter(Mandatory)][string]$Stage, [Parameter(Mandatory)][string]$Commit)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$source = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$repository = Split-Path -Parent $source
$build = Join-Path $repository 'build-artifacts\native-rebuild\release'
$runtime = Join-Path $repository 'build-artifacts\native-rebuild\wallpaper-runtime-official'
if (Test-Path -LiteralPath $stage) { throw "Staging directory already exists: $stage" }
$runtimeHashes = @{
    'mpv.exe' = '3EA89FE7A4284B25DFF3C72E1BDE83E27324C90CFC4A074FE679293D19EE7C85'
    'd3dcompiler_43.dll' = '4B074A3976399DC735484F5D43D04B519B7BDEE8AC719D9AB8ED6BD4E6BE0345'
}
foreach ($entry in $runtimeHashes.GetEnumerator()) {
    $path = Join-Path $runtime $entry.Key
    if (-not (Test-Path -LiteralPath $path -PathType Leaf) -or
        (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $entry.Value) {
        throw "Missing or unexpected official mpv runtime: $($entry.Key)"
    }
}

New-Item -ItemType Directory -Force -Path $stage | Out-Null
$files = @('LumeShell.exe','LumeLauncher.exe','LumeMusicHost.exe','LumeIconHost.exe',
    'LumeMinimizeHost32.exe','LumeMinimizeHost64.exe','LumeMinimizeHook32.dll','LumeMinimizeHook64.dll',
    'LumeGlass.dll','LumeGlass.NOTICE','LumeMinimize.NOTICE.md','LumeMinimize.SOURCES.md',
    'WebView2Loader.dll','WebView2-LICENSE.txt','WebView2-NOTICE.txt','lxsync.py')
foreach ($file in $files) {
    $from = Join-Path $build $file
    if (-not (Test-Path -LiteralPath $from -PathType Leaf)) { throw "Missing complete-package input: $from" }
    Copy-Item -LiteralPath $from -Destination (Join-Path $stage $file)
}
foreach ($directory in @('ui','Assets','taskbar-runtime','python-runtime')) {
    Copy-Item -LiteralPath (Join-Path $build $directory) -Destination (Join-Path $stage $directory) -Recurse
}
& (Join-Path $PSScriptRoot 'Copy-LxProbe.ps1') -PayloadDirectory $stage
Copy-Item -LiteralPath (Join-Path $build 'ui') -Destination (Join-Path $stage 'ui-recovery') -Recurse
$wallpaper = Join-Path $stage 'wallpaper-runtime'
New-Item -ItemType Directory -Path $wallpaper | Out-Null
foreach ($file in $runtimeHashes.Keys) { Copy-Item -LiteralPath (Join-Path $runtime $file) -Destination (Join-Path $wallpaper $file) }
Copy-Item -LiteralPath (Join-Path $build 'lume-mpv-stream.dll') -Destination (Join-Path $wallpaper 'lume-mpv-stream.dll')

foreach ($file in @('LICENSE','PROVENANCE.md','THIRD-PARTY.md')) {
    Copy-Item -LiteralPath (Join-Path $repository $file) -Destination (Join-Path $stage $file)
}
Copy-Item -LiteralPath (Join-Path $source 'licenses') -Destination (Join-Path $stage 'licenses') -Recurse
Copy-Item -LiteralPath (Join-Path $source 'platform\windows\widget_ui\LICENSE') -Destination (Join-Path $stage 'WidgetUI-LICENSE.txt')
Copy-Item -LiteralPath (Join-Path $source 'platform\windows\widget_ui\SOURCES.md') -Destination (Join-Path $stage 'WidgetUI-SOURCES.md')
$musicLicenses = Join-Path $stage 'licenses\music-online'
New-Item -ItemType Directory -Path $musicLicenses | Out-Null
foreach ($file in @('ONLINE_PROVENANCE.md','FOLIA-PLAYBACK-SOURCES.md','NETEASE-API-LICENSE.txt')) {
    Copy-Item -LiteralPath (Join-Path $source "platform\windows\music_providers\$file") -Destination $musicLicenses
}
foreach ($file in @('Folia-AGPL-3.0.txt','Folia-NOTICE.md')) {
    Copy-Item -LiteralPath (Join-Path $source "ui\music-visualizers\vendor\licenses\$file") -Destination $musicLicenses
}
Copy-Item -LiteralPath (Join-Path $source 'vendor\miniz\LICENSE') -Destination (Join-Path $musicLicenses 'miniz-LICENSE.txt')
Copy-Item -LiteralPath (Join-Path $source 'vendor\miniz\SOURCES.md') -Destination (Join-Path $musicLicenses 'miniz-SOURCES.md')
& (Join-Path $PSScriptRoot 'Copy-MpvNotices.ps1') -Stage $stage -RuntimeHashes $runtimeHashes
@"
Lume 1.1.8 Windows x64 完整便携版

解压全部文件后运行 LumeLauncher.exe。请勿只复制单个 EXE。
本包已包含 mpv 动态壁纸运行时、任务栏运行时、WebView2 Loader 和 LX 同步所需的 Python 和 ffprobe。
若系统没有 Microsoft Edge WebView2 Runtime，请从 Microsoft 官方安装后再启动。

本包不含个人账号、设置、歌词、音乐、壁纸或 LX Music 数据库。
源码：https://github.com/afawfawffaf/lume-desktop
对应提交：$commit
"@ | Set-Content -LiteralPath (Join-Path $stage '开始使用.txt') -Encoding utf8
