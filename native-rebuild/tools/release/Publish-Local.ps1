#requires -Version 7
[CmdletBinding()]
param(
    [string]$InstallDirectory = 'D:\Lume',
    [switch]$Deploy,
    [switch]$RunRegression
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$source = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$repository = Split-Path -Parent $source
$build = Join-Path $repository 'build-artifacts\native-rebuild\release'
$releaseRoot = Join-Path $repository 'build-artifacts\local-release'
$stamp = [TimeZoneInfo]::ConvertTimeBySystemTimeZoneId([DateTime]::UtcNow, 'China Standard Time').ToString('yyyyMMdd-HHmmss')
$release = Join-Path $releaseRoot $stamp
$stage = Join-Path $release 'Lume'
$install = [IO.Path]::GetFullPath($InstallDirectory).TrimEnd('\')
$backupRoot = Join-Path (Split-Path -Parent $repository) '_rollback'
$backup = Join-Path $backupRoot ('Lume-' + $stamp)
$failed = Join-Path $release 'failed-install'

function Assert-ChildPath([string]$Path, [string]$Parent) {
    $absolute = [IO.Path]::GetFullPath($Path)
    $prefix = [IO.Path]::GetFullPath($Parent).TrimEnd('\') + '\'
    if (-not $absolute.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Path is outside the expected directory: $absolute"
    }
}
function Invoke-Checked([string]$Executable, [string[]]$Arguments) {
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Executable failed with exit code $LASTEXITCODE" }
}
function Copy-DirectoryContents([string]$From, [string]$To) {
    New-Item -ItemType Directory -Path $To -Force | Out-Null
    foreach ($item in Get-ChildItem -LiteralPath $From -Force) {
        Copy-Item -LiteralPath $item.FullName -Destination $To -Recurse -Force
    }
}
function Stop-Installed([string]$Directory) {
    $process = Start-Process -FilePath (Join-Path $build 'LumeSetupShutdown.exe') `
        -ArgumentList @('--directory', ('"' + $Directory + '"')) -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -notin @(0, 10)) { throw "Cannot stop installed Lume: $($process.ExitCode)" }
}
function Test-Ui([string]$Directory) {
    $manifest = Get-Content -LiteralPath (Join-Path $build 'generated\ui_integrity_manifest.h') -Raw
    $entries = [regex]::Matches($manifest, '\{L"([^"]+)",\s*(\d+)ULL,\s*"([a-f0-9]{64})"\}')
    if ($entries.Count -lt 100) { throw 'Invalid compiled UI manifest' }
    foreach ($entry in $entries) {
        $file = Join-Path $Directory $entry.Groups[1].Value
        Assert-ChildPath $file $Directory
        if ((Get-Item -LiteralPath $file).Length -ne [long]$entry.Groups[2].Value -or
            (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $entry.Groups[3].Value) {
            throw "UI checksum mismatch: $file"
        }
    }
    return $entries.Count
}
function Start-Installed([string]$Directory) {
    Start-Process -FilePath (Join-Path $Directory 'LumeShell.exe') -WorkingDirectory $Directory -WindowStyle Hidden -PassThru
}

if (-not (Test-Path -LiteralPath (Join-Path $install 'LumeShell.exe'))) { throw "Existing installation not found: $install" }
if ($install -eq [IO.Path]::GetPathRoot($install).TrimEnd('\')) { throw 'A drive root cannot be an installation directory' }
Assert-ChildPath $stage $releaseRoot
Assert-ChildPath $backup $backupRoot
Assert-ChildPath $failed $release
if ((Test-Path -LiteralPath $release) -or (Test-Path -LiteralPath $backup)) { throw 'Release or backup directory already exists' }
# 不沿链接复制到其他目录，安装数据仍由现有安装完整保留。
if (Get-ChildItem -LiteralPath $install -Force -Recurse -Attributes ReparsePoint) { throw 'Installation contains reparse points; resolve them before publishing' }

$cmake = (Get-Command cmake -ErrorAction Stop).Source
$node = (Get-Command node -ErrorAction Stop).Source
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual C++ Build Tools not found' }
$vcvars = Join-Path $visualStudio 'VC\Auxiliary\Build\vcvars64.bat'
$targets = @('lume-release-products')
if ($RunRegression) {
    $targets += @('lume-dynamic-island-test', 'lume-island-animation-updates-test',
    'lume-island-content-motion-test', 'lume-island-shape-mask-test', 'lume-desktop-dynamic-island-test',
    'lume-shelf-scroll-test', 'lume-clipboard-history-test', 'lume-island-drag-source-test', 'lume-island-drop-target-test',
    'lume-native-widget-window-test', 'lume-music-page-window-test',
    'lume-dock-application-layer-test', 'lume-dock-interaction-test', 'lume-music-lyrics-test',
    'lume-music-library_protocol-test', 'lume-music-library-coordinator-test', 'lume-lx-sync-runner-test', 'lume-music-session-test',
    'lume-music-metadata-test', 'lume-music-library_worker-test')
}
Push-Location $source
try {
    Write-Host '[1/4] Build release'
    $command = '"' + $vcvars + '" >nul && "' + $cmake + '" --preset windows-release && "' + $cmake +
        '" --build "' + $build + '" --target ' + ($targets -join ' ')
    Invoke-Checked $env:ComSpec @('/d', '/c', $command)
    if ($RunRegression) {
        $ctest = (Get-Command ctest -ErrorAction Stop).Source
        Write-Host 'Running optional native and frontend regressions'
        $tests = '^(lume-dynamic-island-test|lume-island-shelf-controls-test|lume-island-animation-updates-test|' +
            'lume-island-content-motion-test|lume-island-shape-mask-test|lume-desktop-dynamic-island-test|' +
            'lume-shelf-scroll-test|lume-clipboard-history-test|lume-island-drag-source-test|lume-island-drop-target-test|' +
            'lume-native-widget-window-test|lume-music-page-window-test|lume-dock-application-layer-test|lume-dock-interaction-test|lume-music-lyrics-test|lume-music-library_protocol-test|lume-music-library-coordinator-test|lume-lx-sync-runner-test|lume-lx-sync-python-test|lume-music-session-test|lume-music-metadata-test|lume-music-library_worker-test)$'
        Invoke-Checked $ctest @('--test-dir', $build, '--output-on-failure', '-R', $tests)
        Invoke-Checked $node @('--test', 'ui/tests/notice.test.js', 'ui/tests/dynamic-island.test.js', 'ui/tests/expanded-widgets.test.js',
            'ui/tests/music-reference-contract.test.js', 'ui/tests/music-reference-next-contract.test.js',
            'ui/tests/music-background.test.js', 'ui/tests/music-background-state.test.js', 'ui/tests/music-visualizer.test.js',
            'ui/tests/music-component-controls-browser.test.js', 'ui/tests/music-library.test.js', 'ui/tests/music-lx-sync-browser.test.js')
    }
} finally { Pop-Location }

Write-Host '[2/4] Stage complete installation and verify payload'
New-Item -ItemType Directory -Path $stage -Force | Out-Null
foreach ($item in Get-ChildItem -LiteralPath $install -Force) {
    if ($item.Name -notin @('ui', 'ui-recovery')) { Copy-Item -LiteralPath $item.FullName -Destination $stage -Recurse -Force }
}
foreach ($name in @('ui', 'ui-recovery')) { Copy-DirectoryContents (Join-Path $build 'ui') (Join-Path $stage $name) }
$payload = @('LumeShell.exe', 'LumeLauncher.exe', 'LumeMusicHost.exe', 'LumeIconHost.exe', 'LumeMinimizeHost32.exe',
    'LumeMinimizeHost64.exe', 'LumeMinimizeHook32.dll', 'LumeMinimizeHook64.dll', 'LumeGlass.dll', 'LumeGlass.NOTICE',
    'LumeMinimize.NOTICE.md', 'LumeMinimize.SOURCES.md', 'WebView2Loader.dll', 'WebView2-LICENSE.txt', 'WebView2-NOTICE.txt')
foreach ($name in $payload) {
    Copy-Item -LiteralPath (Join-Path $build $name) -Destination (Join-Path $stage $name) -Force
    if ((Get-FileHash -LiteralPath (Join-Path $build $name)).Hash -ne (Get-FileHash -LiteralPath (Join-Path $stage $name)).Hash) {
        throw "Executable checksum mismatch: $name"
    }
}
foreach ($name in @('Assets', 'taskbar-runtime')) { Copy-DirectoryContents (Join-Path $build $name) (Join-Path $stage $name) }
Copy-Item -LiteralPath (Join-Path $build 'lume-mpv-stream.dll') -Destination (Join-Path $stage 'wallpaper-runtime\lume-mpv-stream.dll') -Force
Copy-Item -LiteralPath (Join-Path $build 'lxsync.py') -Destination (Join-Path $stage 'lxsync.py') -Force
Copy-DirectoryContents (Join-Path $build 'python-runtime') (Join-Path $stage 'python-runtime')
& (Join-Path $PSScriptRoot 'Copy-LxProbe.ps1') -PayloadDirectory $stage
if ($RunRegression) {
    & (Join-Path $source 'tests\scripts\lx-sync-packaging-test.ps1') -PayloadDirectory $stage -RepositoryRoot $repository
}
# Release gate: refuse to publish a binary carrying developer-machine artifacts.
# The 1.1.6 build shipped LumeGlass.dll with an E:\ceshi\sbc.trace debug trace
# whose unchecked fopen() fast-failed the shell on every customer machine.
Write-Host '[gate] Scanning staged payload for developer artifacts'
& $node (Join-Path $source 'tools\release\release-gate.mjs') $stage
if ($LASTEXITCODE -ne 0) { throw 'Release gate rejected the staged payload (see findings above)' }
$uiCount = Test-Ui (Join-Path $stage 'ui')
[void](Test-Ui (Join-Path $stage 'ui-recovery'))
$record = [ordered]@{ stamp=$stamp; build=$build; install=$install; stage=$stage; backup=$backup; uiFiles=$uiCount; regressionRun=$RunRegression.IsPresent; status='staged' }
$recordFile = Join-Path $release 'deployment.json'
$record | ConvertTo-Json | Set-Content -LiteralPath $recordFile -Encoding utf8
if (-not $Deploy) { Write-Host "Package ready: $stage"; return }

Write-Host '[3/4] Stop, back up and replace installation'
Stop-Installed $install
# 关闭后再复制可变目录，保留停机前的最后一份文件。
foreach ($name in @('Data', 'Wallpapers')) {
    $data = Join-Path $install $name
    if (Test-Path -LiteralPath $data) { Copy-DirectoryContents $data (Join-Path $stage $name) }
}
New-Item -ItemType Directory -Path $backupRoot -Force | Out-Null
$configBackup = Join-Path $backupRoot ('Lume-config-' + $stamp)
New-Item -ItemType Directory -Path $configBackup | Out-Null
$localState = Join-Path $env:LOCALAPPDATA 'Lume'
if (Test-Path -LiteralPath $localState) {
    Get-ChildItem -LiteralPath $localState -File -Force | Copy-Item -Destination $configBackup -Force
}
Assert-ChildPath $backup $backupRoot
Move-Item -LiteralPath $install -Destination $backup
try {
    Move-Item -LiteralPath $stage -Destination $install
    Write-Host '[4/4] Restart and verify live startup'
    $process = Start-Installed $install
    $deadline = [DateTime]::UtcNow.AddSeconds(25)
    $verified = $false
    $logPath = Join-Path $localState 'Diagnostics\lume.log'
    do {
        Start-Sleep -Milliseconds 500
        $process.Refresh()
        if ($process.HasExited) { throw "New process exited: $($process.ExitCode)" }
        if (Test-Path -LiteralPath $logPath) {
            $log = (Get-Content -LiteralPath $logPath -Tail 300) -join "`n"
            $start = $log.LastIndexOf(('started, pid ' + $process.Id))
            if ($start -ge 0) {
                $current = $log.Substring($start)
                $verified = $current.Contains("ui-verified files=$uiCount damaged=0") -and $current.Contains('page-ready')
            }
        }
    } while (-not $verified -and [DateTime]::UtcNow -lt $deadline)
    if (-not $verified) { throw 'Startup verification timed out' }
    $record.status='verified';$record.processId=$process.Id;$record.configBackup=$configBackup
    Write-Host "Installed and verified: $install"
    Write-Host "Previous version: $backup"
} catch {
    $failure = $_
    if (Test-Path -LiteralPath $install) {
        Stop-Installed $install
        Assert-ChildPath $failed $release
        Move-Item -LiteralPath $install -Destination $failed
    }
    Move-Item -LiteralPath $backup -Destination $install
    [void](Start-Installed $install)
    $record.status='rolled-back';$record.error=$failure.ToString()
    throw $failure
} finally {
    $record | ConvertTo-Json | Set-Content -LiteralPath $recordFile -Encoding utf8
}
