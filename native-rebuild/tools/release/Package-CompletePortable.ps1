[CmdletBinding()]
param([string]$OutputDirectory = '')
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$source = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$repository = Split-Path -Parent $source
$build = Join-Path $repository 'build-artifacts\native-rebuild\release'
$runtime = Join-Path $repository 'build-artifacts\native-rebuild\wallpaper-runtime-official'
$dependencies = Join-Path $repository 'build-artifacts\dependencies'
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $repository 'build-artifacts\distributions' }
$output = [IO.Path]::GetFullPath($OutputDirectory)
$commit = (& git -C $repository rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0) { throw 'Cannot resolve source revision' }
if (& git -C $repository status --porcelain) { throw 'Commit reviewed changes before producing a complete package' }
$short = $commit.Substring(0, 8)
$name = 'Lume-Complete-x64-1.1.6-' + $short
$stage = Join-Path $output $name
$zip = $stage + '.zip'
if ((Test-Path -LiteralPath $stage) -or (Test-Path -LiteralPath $zip)) { throw "Output already exists: $stage" }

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
Copy-Item -LiteralPath (Join-Path $build 'ui') -Destination (Join-Path $stage 'ui-recovery') -Recurse
$wallpaper = Join-Path $stage 'wallpaper-runtime'
New-Item -ItemType Directory -Path $wallpaper | Out-Null
foreach ($file in $runtimeHashes.Keys) { Copy-Item -LiteralPath (Join-Path $runtime $file) -Destination (Join-Path $wallpaper $file) }
Copy-Item -LiteralPath (Join-Path $build 'lume-mpv-stream.dll') -Destination (Join-Path $wallpaper 'lume-mpv-stream.dll')

foreach ($file in @('LICENSE','PROVENANCE.md','THIRD-PARTY.md')) {
    Copy-Item -LiteralPath (Join-Path $repository $file) -Destination (Join-Path $stage $file)
}
Copy-Item -LiteralPath (Join-Path $source 'licenses') -Destination (Join-Path $stage 'licenses') -Recurse
$runtimeLicenses = Join-Path $stage 'licenses\mpv-runtime'
New-Item -ItemType Directory -Path $runtimeLicenses -Force | Out-Null
foreach ($file in @('mpv-Copyright.txt','ffmpeg-COPYING.GPLv2','ffmpeg-COPYING.LGPLv2.1','libplacebo-LICENSE')) {
    Copy-Item -LiteralPath (Join-Path $dependencies $file) -Destination (Join-Path $runtimeLicenses $file)
}
@"
Lume 1.1.6 Windows x64 完整便携版

解压全部文件后运行 LumeLauncher.exe。请勿只复制单个 EXE。
本包已包含 mpv 动态壁纸运行时、任务栏运行时、WebView2 Loader 和 LX 歌词同步 Python 运行时。
若系统没有 Microsoft Edge WebView2 Runtime，请从 Microsoft 官方安装后再启动。

本包不含个人账号、设置、歌词、音乐、壁纸或 LX Music 数据库。
源码：https://github.com/afawfawffaf/lume-desktop
对应提交：$commit
"@ | Set-Content -LiteralPath (Join-Path $stage '开始使用.txt') -Encoding utf8
@"
mpv Windows x64 runtime provenance

Binary builder: shinchiro/mpv-winbuild-cmake, listed by https://mpv.io/installation/
Release: 20261111
Archive: mpv-x86_64-20261111-git-bcde6b93cc.7z
URL: https://github.com/shinchiro/mpv-winbuild-cmake/releases/download/20261111/mpv-x86_64-20261111-git-bcde6b93cc.7z
Archive SHA-256: F259B5FD4B5C395617C948A4FADCDF55BBA1C5282FB7C13E88626B3F71072BAF
mpv: v0.42.0-38-gbcde6b93c
FFmpeg: N-128766-gcd4e96eb3
libplacebo: v7.391.0 (v7.387.0-37-gc2cf6e7)
mpv.exe SHA-256: $($runtimeHashes['mpv.exe'])
d3dcompiler_43.dll SHA-256: $($runtimeHashes['d3dcompiler_43.dll'])

Corresponding sources:
https://github.com/mpv-player/mpv/tree/bcde6b93cc
https://github.com/FFmpeg/FFmpeg/tree/cd4e96eb3
https://github.com/haasn/libplacebo/tree/c2cf6e7
https://github.com/shinchiro/mpv-winbuild-cmake/tree/20261111

License texts are stored in licenses/mpv-runtime.
"@ | Set-Content -LiteralPath (Join-Path $runtimeLicenses 'SOURCES.txt') -Encoding utf8

& (Join-Path $source 'tests\scripts\lx-sync-packaging-test.ps1') -PayloadDirectory $stage -RepositoryRoot $repository
$version = (& (Join-Path $wallpaper 'mpv.exe') --version | Out-String)
if ($LASTEXITCODE -ne 0 -or $version -notmatch 'mpv v0\.42\.0-38-gbcde6b93c') { throw 'Packaged mpv runtime did not start with the pinned version' }
$records = @(Get-ChildItem -LiteralPath $stage -File -Recurse | ForEach-Object {
    [ordered]@{path=$_.FullName.Substring($stage.Length+1).Replace('\','/');sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()}
})
$records | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $stage 'payload-sha256.json') -Encoding utf8
# Release gate: a binary carrying developer-machine artifacts must never reach
# an end user. The 1.1.6 portable package shipped LumeGlass.dll with an
# E:\ceshi\sbc.trace debug trace and fast-failed on every machine.
Write-Host '[gate] Scanning staged payload for developer artifacts'
$node = (Get-Command node -ErrorAction Stop).Source
& $node (Join-Path $source 'tools\release\release-gate.mjs') $stage
if ($LASTEXITCODE -ne 0) { throw 'Release gate rejected the staged payload (see findings above)' }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal
$verification = Join-Path $output ($name + '-verification')
Expand-Archive -LiteralPath $zip -DestinationPath $verification
foreach ($record in $records) {
    if ((Get-FileHash -LiteralPath (Join-Path $verification $record.path) -Algorithm SHA256).Hash.ToLowerInvariant() -ne $record.sha256) {
        throw "Archive payload mismatch: $($record.path)"
    }
}
& (Join-Path $source 'tests\scripts\lx-sync-packaging-test.ps1') -PayloadDirectory $verification -RepositoryRoot $repository
$probe = Start-Process -FilePath (Join-Path $verification 'wallpaper-runtime\mpv.exe') -ArgumentList @('--no-config','--idle=yes','--force-window=no') -WindowStyle Hidden -PassThru
try {
    Start-Sleep -Milliseconds 800
    if ($probe.HasExited) { throw "Packaged mpv smoke test exited early: $($probe.ExitCode)" }
} finally {
    if (-not $probe.HasExited) { Stop-Process -Id $probe.Id -Force }
}
$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  $([IO.Path]::GetFileName($zip))" | Set-Content -LiteralPath ($zip + '.sha256') -Encoding ascii
Write-Host "Verified complete package: $zip"
