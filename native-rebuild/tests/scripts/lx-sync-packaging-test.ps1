[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$PayloadDirectory,
    [string]$RepositoryRoot = (Join-Path $PSScriptRoot '..\..\..')
)
$ErrorActionPreference = 'Stop'
$payload = (Resolve-Path -LiteralPath $PayloadDirectory).Path
$python = Join-Path $payload 'python-runtime\python.exe'
$helper = Join-Path $payload 'lxsync.py'
foreach ($file in @($python, $helper, (Join-Path $payload 'python-runtime\LICENSE.txt'))) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing LX sync payload: $file" }
}
$savedPath = $env:PATH
$savedHelper = $env:LUME_LX_SYNC_HELPER
try {
    # The fixture launches the shipped helper against a temporary LX database,
    # with an empty PATH and an unrelated APPDATA. Never reads the user's songs.
    $env:PATH = ''
    $env:LUME_LX_SYNC_HELPER = $helper
    # The helper writes LVP progress lines to stderr. Under 'Stop', Windows
    # PowerShell treats native stderr as a terminating error and aborts on the
    # first progress line even though the tests pass. Lower the preference for
    # this one call and rely on the process exit code; stdout stays visible.
    $savedPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $python -I -B -m unittest discover -s (Join-Path $RepositoryRoot 'native-rebuild\tests\python') -p test_lxsync.py -v
        if ($LASTEXITCODE -ne 0) { throw 'Shipped LX runtime/helper regression failed' }
    } finally {
        $ErrorActionPreference = $savedPreference
    }
} finally {
    $env:PATH = $savedPath
    $env:LUME_LX_SYNC_HELPER = $savedHelper
}
Write-Host 'PASS LX payload: bundled Python, SQLite, Unicode paths and lyric-only CLI without system dependencies'
