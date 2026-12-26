# Only redistribute the pinned x64 Gyan 8.1.1 full build and its own notices.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$PayloadDirectory)
$ErrorActionPreference = 'Stop'
$root = $env:LUME_FFMPEG_ROOT
if (-not $root) {
    $binary = (Get-Command ffprobe.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
    $root = Split-Path -Parent (Split-Path -Parent $binary)
}
$target = Join-Path $PayloadDirectory 'python-runtime'
# Keep the file check independent of the optional LX runtime suite.
foreach ($file in @('lxsync.py', 'python-runtime\python.exe', 'python-runtime\LICENSE.txt', 'python-runtime\_sqlite3.pyd', 'python-runtime\sqlite3.dll')) {
    if (-not (Test-Path -LiteralPath (Join-Path $PayloadDirectory $file) -PathType Leaf)) {
        throw "Missing LX sync payload: $file"
    }
}
$inputs = @(
    @('bin\ffprobe.exe', 'ffprobe.exe', 'A6618E99BB58869DED3C6F37B53AA1A8D701C3591DBB7B5B317D47369C112BE2'),
    @('LICENSE', 'ffprobe-LICENSE.txt', '8CEB4B9EE5ADEDDE47B31E975C1D90C73AD27B6B165A1DCD80C7C545EB65B903'),
    @('README.txt', 'ffprobe-SOURCES.txt', '35EF02F329D062A1B49397A2869718264B5F12776517791C02126F0EFD323528')
)
foreach ($entry in $inputs) {
    $sourceFile = Join-Path $root $entry[0]
    $destination = Join-Path $target $entry[1]
    if ((Get-FileHash -LiteralPath $sourceFile -Algorithm SHA256).Hash -ne $entry[2]) {
        throw "Unexpected FFmpeg input $sourceFile. Set LUME_FFMPEG_ROOT to the unpacked Gyan 8.1.1 full build."
    }
    Copy-Item -LiteralPath $sourceFile -Destination $destination
    if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $entry[2]) {
        throw "FFmpeg staging mismatch: $destination"
    }
}
