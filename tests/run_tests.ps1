#requires -Version 5.1
<#
    Automated smoke tests for the TinyASR Transcriber distribution.
    Requires the built dist\ folder (run build.ps1 first).
    Tests the console companion, all model files and the core recognition quality on
    bundled speech samples (English / Russian / French / Spanish / German, 16 kHz and 44.1 kHz stereo).
#>
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $root

$cli = Join-Path $root 'dist\tinyasr-cli.exe'
$gui = Join-Path $root 'dist\TinyASR.exe'
$models = Join-Path $root 'dist\models'
$audio = Join-Path $root 'tests\audio'
$script:passed = 0
$script:failed = 0

function Quote-Arg([string]$a) {
    if ($a -match '[\s"]') { return '"' + ($a -replace '"', '\"') + '"' }
    return $a
}

function Invoke-Cli([string[]]$cliArgs) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $cli
    $psi.Arguments = (($cliArgs | ForEach-Object { Quote-Arg $_ }) -join ' ')
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.StandardOutputEncoding = [System.Text.Encoding]::UTF8
    $psi.StandardErrorEncoding = [System.Text.Encoding]::UTF8
    $proc = [System.Diagnostics.Process]::Start($psi)
    $stdout = $proc.StandardOutput.ReadToEnd()
    $stderr = $proc.StandardError.ReadToEnd()
    $proc.WaitForExit()
    return [pscustomobject]@{ Code = $proc.ExitCode; Out = $stdout; Err = $stderr }
}

function Check([string]$name, [bool]$condition, [string]$details = '') {
    if ($condition) {
        $script:passed++
        Write-Host ("  [OK]   " + $name) -ForegroundColor Green
    } else {
        $script:failed++
        Write-Host ("  [FAIL] " + $name + $(if ($details) { " -- $details" } else { "" })) -ForegroundColor Red
    }
}

Write-Host 'TinyASR Transcriber - smoke tests' -ForegroundColor Cyan

Check 'GUI executable exists' (Test-Path $gui)
Check 'CLI executable exists' (Test-Path $cli)
Check 'Silero VAD model exists' (Test-Path (Join-Path $models 'silero_vad.onnx'))
Check 'Paragraph model exists' (Test-Path (Join-Path $models 'tinypar.tpar'))

Write-Host 'Catalog and all 37 neural models...'
$r = Invoke-Cli @('--models', $models, '--check-catalog')
Check 'All model files load and match the language catalog' ($r.Code -eq 0 -and $r.Out -match 'Catalog matches all models') ($r.Out + $r.Err).Trim()

$r = Invoke-Cli @('--models', $models, '--list-langs')
$langCount = ($r.Out -split "`n" | Where-Object { $_.Trim() }).Count
Check "Language catalog has 90+ entries (found $langCount)" ($langCount -ge 90)

$r = Invoke-Cli @('--self-test')
Check 'Built-in unit tests (dialogue, resampler, WAV writer)' ($r.Code -eq 0 -and $r.Out -match 'failed: 0') ($r.Out + $r.Err).Trim()

Write-Host 'File transcription (16 kHz mono, 44.1 kHz stereo)...'
$r = Invoke-Cli @('--models', $models, '--lang', 'ru', '--quiet', (Join-Path $audio 'russian_tts_16k.wav'))
Check 'Russian 16 kHz' ($r.Code -eq 0 -and $r.Out -match 'Привет, это тест распознавания русской речи' -and $r.Out -match 'в реальном времени') $r.Out.Trim()

$r = Invoke-Cli @('--models', $models, '--lang', 'ru', '--quiet', (Join-Path $audio 'russian_tts_44k_stereo.wav'))
Check 'Russian 44.1 kHz stereo (resampler)' ($r.Code -eq 0 -and $r.Out -match 'Привет, это тест распознавания русской речи' -and $r.Out -match 'в реальном времени') $r.Out.Trim()

$r = Invoke-Cli @('--models', $models, '--lang', 'en', '--quiet', (Join-Path $audio 'english_tts_16k.wav'))
Check 'English 16 kHz' ($r.Code -eq 0 -and $r.Out -match 'Hello! This is a test of the tiny ASR speech recognition system' -and $r.Out -match 'turns your voice into text in real time') $r.Out.Trim()

$r = Invoke-Cli @('--models', $models, '--lang', 'en', '--quiet', (Join-Path $audio 'english_tts_44k_stereo.wav'))
Check 'English 44.1 kHz stereo (resampler)' ($r.Code -eq 0 -and $r.Out -match 'The quick brown fox jumps over the lazy dog' -and $r.Out -match 'different sample rates and stereo audio') $r.Out.Trim()

Write-Host 'Other language models (French, Spanish, German)...'
$r = Invoke-Cli @('--models', $models, '--lang', 'fr', '--quiet', (Join-Path $audio 'french_tts_16k.wav'))
Check 'French (fr-de.tzf)' ($r.Code -eq 0 -and $r.Out -match 'reconnaissance vocale en français' -and $r.Out -match 'en temps réel') $r.Out.Trim()

$r = Invoke-Cli @('--models', $models, '--lang', 'es', '--quiet', (Join-Path $audio 'spanish_tts_16k.wav'))
Check 'Spanish (en-es-it-pt.tzf)' ($r.Code -eq 0 -and $r.Out -match 'reconocimiento de voz en español' -and $r.Out -match 'en tiempo real') $r.Out.Trim()

$r = Invoke-Cli @('--models', $models, '--lang', 'de', '--quiet', (Join-Path $audio 'german_tts_16k.wav'))
Check 'German (fr-de.tzf)' ($r.Code -eq 0 -and $r.Out -match 'Spracherkennung auf Deutsch' -and $r.Out -match 'auf dem Bildschirm') $r.Out.Trim()

Write-Host 'Streaming (live) recognition path...'
$r = Invoke-Cli @('--models', $models, '--lang', 'ru', '--fast-live', '--quiet', (Join-Path $audio 'russian_tts_16k.wav'))
Check 'Russian streaming session (partial/commit/replace)' ($r.Code -eq 0 -and $r.Out -match 'Привет, это тест распознавания русской речи' -and $r.Out -match 'в реальном времени') $r.Out.Trim()

Write-Host 'Audio import (Media Foundation decode + non-realtime full-context pass)...'
$r = Invoke-Cli @('--models', $models, '--import', '--lang', 'ru', '--quiet', (Join-Path $audio 'russian_tts_16k.wav'))
Check 'Import WAV' ($r.Code -eq 0 -and $r.Out -match 'Привет, это тест распознавания русской речи') $r.Out.Trim()

$r = Invoke-Cli @('--models', $models, '--import', '--lang', 'en', '--quiet', (Join-Path $audio 'english_tts.mp3'))
Check 'Import MP3 (Media Foundation)' ($r.Code -eq 0 -and $r.Out -match 'Hello[.!] This is a test of the tiny ASR speech recognition system' -and $r.Out -match 'in real time') $r.Out.Trim()

$r = Invoke-Cli @('--models', $models, '--import', '--lang', 'ru', '--quiet', (Join-Path $audio 'russian_tts.m4a'))
Check 'Import M4A/AAC (Media Foundation)' ($r.Code -eq 0 -and $r.Out -match 'Привет, это тест распознавания русской речи' -and $r.Out -match 'в реальном времени') $r.Out.Trim()

$r = Invoke-Cli @('--models', $models, '--import', '--lang', 'en', '--quiet', (Join-Path $audio 'english_tts.flac'))
Check 'Import FLAC (Media Foundation)' ($r.Code -eq 0 -and $r.Out -match 'Hello! This is a test of the tiny ASR speech recognition system' -and $r.Out -match 'in real time') $r.Out.Trim()

Write-Host 'Live capture: simultaneous microphone + system audio as stereo WAV...'
$tmpWav = Join-Path $env:TEMP ('tinyasr_dialogue_' + [guid]::NewGuid().ToString('N') + '.wav')
$r = Invoke-Cli @('--models', $models, '--dialogue', '2', '--lang', 'ru', '--quiet', '--save-audio', $tmpWav)
$wavOk = $false
if (Test-Path $tmpWav) {
    $fs = [System.IO.File]::OpenRead($tmpWav)
    try {
        $br = New-Object System.IO.BinaryReader($fs)
        $riff = [System.Text.Encoding]::ASCII.GetString($br.ReadBytes(4))
        $br.ReadInt32() | Out-Null
        $wave = [System.Text.Encoding]::ASCII.GetString($br.ReadBytes(4))
        $br.ReadBytes(4) | Out-Null
        $br.ReadInt32() | Out-Null
        $fmt = $br.ReadInt16()
        $channels = $br.ReadInt16()
        $rate = $br.ReadInt32()
        $fs.Position = 40
        $dataSize = $br.ReadInt32()
        $wavOk = ($riff -eq 'RIFF' -and $wave -eq 'WAVE' -and $fmt -eq 1 -and $channels -eq 2 -and $rate -eq 16000 -and $dataSize -ge 16000 * 4)
    } finally { $fs.Close() }
    Remove-Item $tmpWav -Force -ErrorAction SilentlyContinue
}
Check 'Dialogue capture (mic + system) saves stereo 16 kHz WAV' $wavOk ($r.Out + $r.Err).Trim()

Write-Host ''
if ($script:failed -eq 0) {
    Write-Host ("All tests passed: " + $script:passed) -ForegroundColor Green
    exit 0
} else {
    Write-Host ("Tests failed: " + $script:failed + " (passed " + $script:passed + ")") -ForegroundColor Red
    exit 1
}
