#requires -Version 7
[CmdletBinding()]
param([string]$OutputDirectory = '')
$ErrorActionPreference = 'Stop'
$source = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$repository = Split-Path -Parent $source
$build = Join-Path $repository 'build-artifacts\native-rebuild\release'
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $repository 'build-artifacts\distributions' }
$output = [IO.Path]::GetFullPath($OutputDirectory)
$commit = (& git -C $repository rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0) { throw 'Cannot resolve source revision' }
if (& git -C $repository status --porcelain) { throw 'Commit reviewed changes before producing a shareable update' }
$name = 'Lume-LX-lyrics-update-x64-' + $commit.Substring(0, 8)
$stage = Join-Path $output $name
$zip = $stage + '.zip'
if ((Test-Path -LiteralPath $stage) -or (Test-Path -LiteralPath $zip)) { throw "Output already exists: $stage" }
New-Item -ItemType Directory -Force -Path $stage | Out-Null
# Explicit payload from the build only. Never reads a personal installation.
foreach ($file in @('LumeShell.exe', 'lxsync.py')) {
    Copy-Item -LiteralPath (Join-Path $build $file) -Destination (Join-Path $stage $file)
}
foreach ($directory in @('ui', 'python-runtime')) {
    Copy-Item -LiteralPath (Join-Path $build $directory) -Destination (Join-Path $stage $directory) -Recurse
}
& (Join-Path $PSScriptRoot 'Copy-LxProbe.ps1') -PayloadDirectory $stage
Copy-Item -LiteralPath (Join-Path $build 'ui') -Destination (Join-Path $stage 'ui-recovery') -Recurse
foreach ($file in @('LICENSE', 'PROVENANCE.md', 'THIRD-PARTY.md')) {
    Copy-Item -LiteralPath (Join-Path $repository $file) -Destination (Join-Path $stage $file)
}
Copy-Item -LiteralPath (Join-Path $source 'licenses') -Destination (Join-Path $stage 'licenses') -Recurse
@"
Lume 1.1.8 x64 — LX 歌词同步更新包

本包用于更新已有的 Lume 1.1.8 x64，不是完整安装程序。
1. 完全退出 Lume，备份原安装目录。
2. 将本包内的 LumeShell.exe、ui、ui-recovery、python-runtime、lxsync.py 等
   文件/目录复制到原安装目录，与原来的 LumeShell.exe 放在一起，允许覆盖。
3. 启动 Lume，打开音乐页 → 同步 LX 歌词 → 选择歌单 → 选择已有音乐目录。
   仅匹配所选目录中“歌名 - 歌手.mp3 / .flac / .m4a / .aac / .ogg”，不递归查找。
4. LX 便携版或未自动找到数据库时，选择 LX 的 LxDatas/lx.data.db。
音乐文件夹只需首次选择，重启后自动使用；可点“更换同步文件夹”调整。

无需另装 Python，无需音频解析服务；只同步歌词不下载或转码音频。
LX 中已缓存的逐字时间、翻译、音译会一起保留；已有有效 .lrc 不替换。
缺少音频、没有匹配歌词、写入失败会分别显示，不保证每首歌均有歌词。
“下载 LX 歌单音频”仍需用户自行配置可用的解析服务，与歌词入口分开。
音频同步记录 .lume-lx-audio-index.json 用于防止切换歌单后重复下载，请保留。
本包不含个人设置、LX 数据库、歌单、音乐文件、壁纸或壁纸播放器；沿用已有安装。
本次是独立分支的更新，来源与贡献见 PROVENANCE.md，许可见 LICENSE、THIRD-PARTY.md。

源码：https://github.com/afawfawffaf/lume-desktop
对应提交：$commit
"@ | Set-Content -LiteralPath (Join-Path $stage '更新说明.txt') -Encoding utf8
& (Join-Path $source 'tests\scripts\lx-sync-packaging-test.ps1') -PayloadDirectory $stage -RepositoryRoot $repository
$records = @(Get-ChildItem -LiteralPath $stage -File -Recurse | ForEach-Object {
    [ordered]@{path=$_.FullName.Substring($stage.Length+1).Replace('\','/'); sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()}
})
$records | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $stage 'payload-sha256.json') -Encoding utf8
# Release gate: an update package must not carry a binary built with developer
# artifacts. See tools/release/release-gate.mjs for the 1.1.6 incident.
Write-Host '[gate] Scanning staged payload for developer artifacts'
$node = (Get-Command node -ErrorAction Stop).Source
& $node (Join-Path $source 'tools\release\release-gate.mjs') $stage
if ($LASTEXITCODE -ne 0) { throw 'Release gate rejected the staged payload (see findings above)' }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal
# Verify the actual archive, including the embedded runtime, after extraction.
$verification = Join-Path $output ($name + '-verification')
Expand-Archive -LiteralPath $zip -DestinationPath $verification
foreach ($record in $records) {
    $actual = (Get-FileHash -LiteralPath (Join-Path $verification $record.path) -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -ne $record.sha256) { throw "Archive payload mismatch: $($record.path)" }
}
& (Join-Path $source 'tests\scripts\lx-sync-packaging-test.ps1') -PayloadDirectory $verification -RepositoryRoot $repository
$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  $([IO.Path]::GetFileName($zip))" | Set-Content -LiteralPath ($zip + '.sha256') -Encoding ascii
Write-Host "Verified update: $zip"
