#requires -Version 5.1
<#
    Builds TinyASR Transcriber (C++20 / WinAPI / Direct2D) and the tinyasr-cli companion.
    Requirements:
      * Rust (stable, x86_64-pc-windows-gnu) with Cargo            https://rustup.rs
      * w64devkit (GCC / MinGW-w64)                               https://github.com/skeeto/w64devkit
    Set W64DEVKIT to the w64devkit root (the folder containing bin\g++.exe) if it is not in PATH.
#>
param(
    [switch]$RebuildAsr,
    [switch]$CliOnly,
    [switch]$NoCopy
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

# Locate w64devkit / g++.
if (-not $env:W64DEVKIT) {
    foreach ($candidate in @(
        'C:\Temp\opencode\w64devkit\w64devkit',
        (Join-Path $root 'tools\w64devkit'),
        'C:\w64devkit',
        'C:\msys64\ucrt64',
        'C:\msys64\mingw64'
    )) {
        if (Test-Path (Join-Path $candidate 'bin\g++.exe')) { $env:W64DEVKIT = $candidate; break }
    }
}
if (-not $env:W64DEVKIT -or -not (Test-Path (Join-Path $env:W64DEVKIT 'bin\g++.exe'))) {
    throw 'w64devkit not found. Set W64DEVKIT to the folder that contains bin\g++.exe.'
}
$gccBin = Join-Path $env:W64DEVKIT 'bin'
$cargoBin = Join-Path $env:USERPROFILE '.cargo\bin'
$env:Path = "$cargoBin;$gccBin;$env:Path"
$cxx = Join-Path $gccBin 'g++.exe'
$windres = Join-Path $gccBin 'windres.exe'
$cargo = Get-Command cargo -ErrorAction SilentlyContinue
if (-not $cargo) { throw 'cargo not found. Install Rust (x86_64-pc-windows-gnu) from https://rustup.rs.' }

New-Item -ItemType Directory -Force -Path (Join-Path $root 'build') | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $root 'dist') | Out-Null

function Invoke-Step([string]$label, [string]$exe, [string[]]$arguments) {
    Write-Host "==> $label" -ForegroundColor Cyan
    & $exe @arguments
    if ($LASTEXITCODE -ne 0) { throw "Step failed ($label), exit code $LASTEXITCODE" }
}

# 1. tinyasr static library (Rust, C API).
$tinyasrDir = Join-Path $root 'third_party\tinyasr'
$staticLib = Join-Path $tinyasrDir 'target\release\libtinyasr.a'
if ($RebuildAsr -or -not (Test-Path $staticLib)) {
    Push-Location $tinyasrDir
    try {
        Invoke-Step 'Building tinyasr (cargo, c-api, release)' $cargo.Source @('build', '--release', '--features', 'c-api')
    } finally { Pop-Location }
} else {
    Write-Host '==> Using existing tinyasr static library' -ForegroundColor DarkGray
}

$commonSources = @(
    'src/common.cpp', 'src/catalog.cpp', 'src/asr_events.cpp', 'src/transcript.cpp',
    'src/resampler.cpp', 'src/audio_capture.cpp', 'src/audio_decode.cpp', 'src/wav.cpp', 'src/engine.cpp',
    'src/ui_icons.cpp'
)
$guiSources = $commonSources + @('src/app.cpp', 'src/app_render.cpp', 'src/app_dictation.cpp', 'src/app_hotkeys.cpp', 'src/main.cpp')
$cliSources = $commonSources + @('tools/cli.cpp')

$tinyasrLibs = @(
    (Join-Path $tinyasrDir 'target\release\libtinyasr.a'),
    '-lws2_32', '-luserenv', '-lbcrypt', '-lntdll', '-lsynchronization'
)
$baseLibs = @('-lole32', '-luuid', '-lpropsys', '-lshlwapi', '-lshell32', '-ladvapi32', '-luser32', '-lkernel32',
              '-lmfplat', '-lmfreadwrite', '-lmfuuid')
$runtimeLibs = @('-static-libgcc', '-static-libstdc++')
$includes = @('-Isrc', '-Ithird_party\tinyasr\include')

# 2. Console companion.
Invoke-Step 'Building tinyasr-cli.exe' $cxx (@('-std=c++20', '-O2', '-municode', '-DUNICODE', '-D_UNICODE') + $includes + $cliSources + $tinyasrLibs + $baseLibs + $runtimeLibs + @('-o', 'build\tinyasr-cli.exe'))

if (-not $CliOnly) {
    # 3. Resources (icon, manifest, version info).
    Invoke-Step 'Compiling resources' $windres @('-I', 'assets', 'assets\app.rc', '-O', 'coff', '-o', 'build\app.res.o')

    # 4. GUI application.
    $guiLibs = @('-ld2d1', '-ldwrite', '-ldwmapi', '-lcomdlg32', '-lcomctl32', '-lgdi32')
    Invoke-Step 'Building TinyASR.exe' $cxx (@('-std=c++20', '-O2', '-municode', '-mwindows', '-DUNICODE', '-D_UNICODE') + $includes + $guiSources + @('build\app.res.o') + $tinyasrLibs + $guiLibs + $baseLibs + $runtimeLibs + @('-o', 'build\TinyASR.exe'))
}

if (-not $NoCopy) {
    try {
        Copy-Item 'build\tinyasr-cli.exe' 'dist\tinyasr-cli.exe' -Force
        if (-not $CliOnly) { Copy-Item 'build\TinyASR.exe' 'dist\TinyASR.exe' -Force }
    } catch {
        throw "Could not copy the binaries to dist\. Close TinyASR.exe / tinyasr-cli.exe and run build.ps1 again. ($($_.Exception.Message))"
    }
    if (Test-Path 'packaging\README.txt') { Copy-Item 'packaging\README.txt' 'dist\README.txt' -Force }
    if (Test-Path 'LICENSE') { Copy-Item 'LICENSE' 'dist\LICENSE.txt' -Force }
    if (Test-Path 'THIRD_PARTY_NOTICES.txt') { Copy-Item 'THIRD_PARTY_NOTICES.txt' 'dist\THIRD_PARTY_NOTICES.txt' -Force }
    Write-Host '==> Copied binaries and docs to dist\' -ForegroundColor Green
}
Write-Host 'Build finished.' -ForegroundColor Green
