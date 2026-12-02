# Builds Xbox 360 projects with VS2010's 32-bit MSBuild and prints any errors.
#   .\tools\build.ps1                         -> PlexClient (Multiplex, CPU decoding), Release
#   .\tools\build.ps1 -Project MultiplexGpu   -> one project (GpuPlayer, SimplePlayer, SmartGlass, ...)
#   .\tools\build.ps1 -Project Media          -> MultiplexGpu, PlexClient, GpuPlayer, SimplePlayer (shared player code)
#   .\tools\build.ps1 Debug
param([ValidateSet('Debug', 'Release')] [string]$Configuration = 'Release', [string]$Project = 'PlexClient')

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$msbuild = "$env:WINDIR\Microsoft.NET\Framework\v4.0.30319\MSBuild.exe"
$projects = if ($Project -eq 'Media') { 'MultiplexGpu', 'PlexClient', 'GpuPlayer', 'SimplePlayer' } else { @($Project) }

# FFmpeg and zlib libraries the apps link (built once; a fresh clone has none)
$ff = "$root\external\ffmpeg360\vcproj"
foreach ($lib in 'external\zlib\zlib', 'libavutil\libavutil', 'libavcodec\libavcodec', 'libavformat\libavformat', 'libswscale\libswscale') {
    $dir = Split-Path "$ff\$lib" -Parent
    if (Test-Path "$dir\Xbox 360\$Configuration\$(Split-Path $lib -Leaf).lib") { continue }
    Write-Host "Building $(Split-Path $lib -Leaf) ($Configuration)"
    $out = & $msbuild "$ff\$lib.vcxproj" /nologo /v:minimal /m "/p:Configuration=$Configuration" "/p:Platform=Xbox 360" /p:BuildProjectReferences=false
    $code = $LASTEXITCODE
    $out | Select-String ' error ' | ForEach-Object { Write-Host $_.Line }
    if ($code -ne 0) { throw "$lib build failed ($code)" }
}

foreach ($p in $projects) {
    $start = Get-Date
    $out = & $msbuild "$root\$p.vcxproj" /nologo /v:minimal /m "/p:Configuration=$Configuration" "/p:Platform=Xbox 360"
    $code = $LASTEXITCODE
    $out | Select-String ' error ' | ForEach-Object { Write-Host $_.Line }
    if ($code -ne 0) { throw "$p build failed ($code)" }
    # The xex written by this build (none = nothing changed, it was up to date)
    $xex = Get-ChildItem "$root\build" -Recurse -Filter *.xex | Where-Object { $_.LastWriteTime -ge $start } |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($xex) { Write-Host "$p OK: $($xex.FullName) ($([math]::Round($xex.Length / 1KB)) KB)" } else { Write-Host "$p OK (up to date)" }
}
