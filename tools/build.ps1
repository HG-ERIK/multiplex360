# Builds Xbox 360 projects with VS2010's 32-bit MSBuild and prints any errors.
#   .\tools\build.ps1                         -> PlexClient (Multiplex, CPU decoding), Release
#   .\tools\build.ps1 -Project MultiplexGpu   -> one project (GpuPlayer, SimplePlayer, SmartGlass, ...)
#   .\tools\build.ps1 -Project Media          -> MultiplexGpu, PlexClient, GpuPlayer, SimplePlayer (shared player code)
#   .\tools\build.ps1 Debug
param([ValidateSet('Debug', 'Release')] [string]$Configuration = 'Release', [string]$Project = 'PlexClient')

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$msbuild = "$env:WINDIR\Microsoft.NET\Framework\v4.0.30319\MSBuild.exe"
$projects = if ($Project -eq 'Media') {
    'MultiplexGpu', 'PlexClient', 'GpuPlayer', 'SimplePlayer' |
        Where-Object { Test-Path -LiteralPath (Join-Path $root "$_.vcxproj") }
} else {
    @($Project)
}
foreach ($p in $projects) {
    if (!(Test-Path -LiteralPath (Join-Path $root "$p.vcxproj"))) {
        throw "Project '$p' is absent from this checkout. Use PlexClient or MultiplexGpu."
    }
}

if (!(Test-Path -LiteralPath $msbuild)) {
    throw 'The 32-bit .NET Framework 4 MSBuild is missing. Verify the Visual Studio 2010 SP1 installation.'
}
$vcTargets = $env:VCTargetsPath
if (!$vcTargets) {
    $vcTargets = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'MSBuild\Microsoft.Cpp\v4.0'
}
if (!(Test-Path -LiteralPath (Join-Path $vcTargets 'Microsoft.Cpp.Default.props'))) {
    throw 'Visual C++ targets are missing. Install Visual C++ with Visual Studio 2010 SP1.'
}
if (!(Test-Path -LiteralPath (Join-Path $vcTargets 'Platforms\Xbox 360\Microsoft.Cpp.Xbox 360.targets'))) {
    throw 'Xbox 360 platform targets are missing. Verify Xbox 360 XDK 2.0.21256 integration with VS2010.'
}
if (!$env:XEDK) {
    throw 'XEDK is unset. Verify the Xbox 360 XDK installation and open a new PowerShell session.'
}
foreach ($file in 'bin\win32\cl.exe', 'bin\win32\link.exe', 'bin\win32\imagexex.exe', 'include\xbox\xbox.h') {
    if (!(Test-Path -LiteralPath (Join-Path $env:XEDK $file))) {
        throw "XEDK is missing $file. Verify the Xbox 360 XDK 2.0.21256 installation."
    }
}

$ffmpeg = Join-Path $root 'external\ffmpeg360\vcproj'
# avformat builds codec, swscale and util through project references. Codec references zlib.
$ffmpegProject = Join-Path $ffmpeg 'libavformat\libavformat.vcxproj'
if (!(Test-Path -LiteralPath $ffmpegProject)) {
    throw "Vendored FFmpeg project missing at $ffmpegProject. Restore external\ffmpeg360 from this checkout."
}
& $msbuild $ffmpegProject /nologo /v:minimal /m "/p:Configuration=$Configuration" '/p:Platform=Xbox 360'
if ($LASTEXITCODE -ne 0) {
    throw "Vendored FFmpeg build failed ($LASTEXITCODE). See MSBuild diagnostics above."
}
foreach ($library in 'libavformat', 'libavcodec', 'libswscale', 'libavutil', 'external\zlib') {
    $name = Split-Path $library -Leaf
    $output = Join-Path $ffmpeg "$library\Xbox 360\$Configuration\$name.lib"
    if (!(Test-Path -LiteralPath $output)) {
        throw "FFmpeg build did not produce $output. Check the $Configuration Xbox 360 dependency build diagnostics."
    }
}

foreach ($p in $projects) {
    $start = Get-Date
    & $msbuild "$root\$p.vcxproj" /nologo /v:minimal /m "/p:Configuration=$Configuration" "/p:Platform=Xbox 360"
    $code = $LASTEXITCODE
    if ($code -ne 0) { throw "$p build failed ($code)" }
    # The xex written by this build (none = nothing changed, it was up to date)
    $xex = Get-ChildItem "$root\build" -Recurse -Filter *.xex | Where-Object { $_.LastWriteTime -ge $start } |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($xex) { Write-Host "$p OK: $($xex.FullName) ($([math]::Round($xex.Length / 1KB)) KB)" } else { Write-Host "$p OK (up to date)" }
}
