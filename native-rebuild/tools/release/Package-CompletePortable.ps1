[CmdletBinding()]
param([string]$OutputDirectory = '')
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$source = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$repository = Split-Path -Parent $source
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $repository 'build-artifacts\distributions' }
$output = [IO.Path]::GetFullPath($OutputDirectory)
$commit = (& git -C $repository rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0) { throw 'Cannot resolve source revision' }
if (& git -C $repository status --porcelain) { throw 'Commit reviewed changes before producing a complete package' }
$short = $commit.Substring(0, 8)
$name = 'Lume-Complete-x64-1.1.8-' + $short
$stage = Join-Path $output $name
$zip = $stage + '.zip'
if ((Test-Path -LiteralPath $stage) -or (Test-Path -LiteralPath $zip)) { throw "Output already exists: $stage" }

& (Join-Path $PSScriptRoot 'Stage-CompletePayload.ps1') -Stage $stage -Commit $commit
$wallpaper = Join-Path $stage 'wallpaper-runtime'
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
