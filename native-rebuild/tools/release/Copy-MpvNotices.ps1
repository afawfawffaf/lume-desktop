[CmdletBinding()]
param([Parameter(Mandatory)][string]$Stage, [Parameter(Mandatory)][hashtable]$RuntimeHashes)
$ErrorActionPreference = 'Stop'
$dependencies = Join-Path $PSScriptRoot '..\..\..\build-artifacts\dependencies'
$runtimeLicenses = Join-Path $stage 'licenses\mpv-runtime'
New-Item -ItemType Directory -Path $runtimeLicenses -Force | Out-Null
foreach ($file in @('mpv-Copyright.txt','ffmpeg-COPYING.GPLv2','ffmpeg-COPYING.LGPLv2.1','libplacebo-LICENSE')) {
    Copy-Item -LiteralPath (Join-Path $dependencies $file) -Destination (Join-Path $runtimeLicenses $file)
}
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
