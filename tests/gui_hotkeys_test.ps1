#requires -Version 5.1
<#
    End-to-end GUI test for rebindable hotkeys on an interactive desktop.

    Phase 1: launches TinyASR.exe with isolated settings, opens the Hotkeys panel, rebinds
             "Global voice typing" to Ctrl+Alt+F9 through the real capture UI, saves and verifies
             that the combo was written to settings.ini.
    Phase 2: relaunches TinyASR.exe with those settings and the WAV dictation fixture, focuses
             Notepad, checks that the old Ctrl+Space no longer starts dictation, then starts and
             stops dictation with Ctrl+Alt+F9 and verifies the recognized text was typed into
             Notepad while Notepad kept focus.

    The test hook TINYASR_DICTATION_TEST_WAV only replaces the microphone with a real-time WAV
    feed; the hotkey registration, overlay, tinyasr streaming and Unicode typing are production code.
#>
param(
    [string]$Fixture = (Join-Path $PSScriptRoot 'audio\english_tts_16k.wav'),
    [string]$ModelFile = 'en-ru-uk.tzf',
    [string]$LanguageCode = 'en',
    [string]$ScreenshotPath = '',
    [switch]$KeepOpen
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$exe = Join-Path $root 'dist\TinyASR.exe'
if (-not (Test-Path $exe)) { throw "TinyASR.exe not found: $exe" }
if (-not (Test-Path $Fixture)) { throw "Fixture WAV not found: $Fixture" }
$Fixture = (Resolve-Path $Fixture).Path

Add-Type @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class HotkeyGui {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  public delegate bool EnumChildProc(IntPtr hWnd, IntPtr lParam);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr hWnd, EnumChildProc cb, IntPtr lParam);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr hWnd, StringBuilder sb, int max);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hWnd, uint msg, IntPtr wParam, StringBuilder lParam);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int cmd);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hWnd, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extra);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
  public static string GetEditText(IntPtr top) {
    string result = null;
    EnumChildWindows(top, (child, lp) => {
      StringBuilder cls = new StringBuilder(128);
      GetClassNameW(child, cls, cls.Capacity);
      string c = cls.ToString();
      if (c.IndexOf("Edit", StringComparison.OrdinalIgnoreCase) >= 0 || c.IndexOf("RICHEDIT", StringComparison.OrdinalIgnoreCase) >= 0) {
        int len = (int)SendMessageW(child, 0x000E, IntPtr.Zero, IntPtr.Zero); // WM_GETTEXTLENGTH
        StringBuilder sb = new StringBuilder(len + 2);
        SendMessageW(child, 0x000D, (IntPtr)(len + 1), sb); // WM_GETTEXT
        result = sb.ToString();
        return false;
      }
      return true;
    }, IntPtr.Zero);
    return result;
  }
}
'@
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

function Save-Screen([string]$path) {
    $b = [System.Windows.Forms.SystemInformation]::VirtualScreen
    $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($b.X, $b.Y, 0, 0, $bmp.Size)
    $bmp.Save($path)
    $g.Dispose(); $bmp.Dispose()
}

function Get-WavDuration([string]$path) {
    $fs = [System.IO.File]::OpenRead($path)
    try {
        $br = New-Object System.IO.BinaryReader($fs)
        $byteRate = 0
        $br.ReadBytes(12) | Out-Null
        while ($fs.Position + 8 -le $fs.Length) {
            $id = [System.Text.Encoding]::ASCII.GetString($br.ReadBytes(4))
            $size = $br.ReadUInt32()
            $fs.Position += $size + ($size % 2)
            if ($id -eq 'fmt ') {
                $fs.Position -= ($size + ($size % 2))
                $fmt = $br.ReadBytes([int]$size)
                $byteRate = [BitConverter]::ToUInt32($fmt, 8)
                $fs.Position += ($size % 2)
            } elseif ($id -eq 'data') {
                if ($byteRate -gt 0) { return [double]$size / [double]$byteRate }
                return 5.0
            }
        }
    } finally { $fs.Close() }
    return 5.0
}

function Click-WindowPoint([IntPtr]$hwnd, [int]$x, [int]$y, [int]$pause = 250) {
    $r = New-Object HotkeyGui+RECT
    [HotkeyGui]::GetWindowRect($hwnd, [ref]$r) | Out-Null
    [HotkeyGui]::SetCursorPos($r.Left + $x, $r.Top + $y) | Out-Null
    [HotkeyGui]::mouse_event(0x0001, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 70
    [HotkeyGui]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 50
    [HotkeyGui]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds $pause
}

function Send-Combo([byte[]]$mods, [byte]$vk) {
    foreach ($m in $mods) { [HotkeyGui]::keybd_event($m, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 40 }
    [HotkeyGui]::keybd_event($vk, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 70
    [HotkeyGui]::keybd_event($vk, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 40
    for ($i = $mods.Length - 1; $i -ge 0; $i--) {
        [HotkeyGui]::keybd_event([byte]$mods[$i], 0, 2, [UIntPtr]::Zero)
        Start-Sleep -Milliseconds 30
    }
}

function Wait-MainWindow($proc, [int]$timeoutMs = 6000) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    while ((Get-Date) -lt $deadline) {
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { return $proc.MainWindowHandle }
        Start-Sleep -Milliseconds 100
    }
    return [IntPtr]::Zero
}

function Stop-TestProcess($proc) {
    if ($null -eq $proc) { return }
    try {
        $proc.Refresh()
        if (-not $proc.HasExited) {
            [HotkeyGui]::PostMessageW($proc.MainWindowHandle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
            if (-not $proc.WaitForExit(1500)) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
        }
    } catch {
        Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
    }
}

Get-Process TinyASR,notepad -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 300

$sandbox = Join-Path $env:TEMP ('tinyasr_hotkeys_' + [guid]::NewGuid().ToString('N'))
$appData = Join-Path $sandbox 'TinyASR'
New-Item -ItemType Directory -Force -Path $appData | Out-Null
$hexCode = -join ([System.Text.Encoding]::UTF8.GetBytes($LanguageCode) | ForEach-Object { $_.ToString('x2') })
$iniPath = Join-Path $appData 'settings.ini'
$ini = "language=$ModelFile|$hexCode`nsource=mic`nmic_device=`nsys_device=`nwindow=80,60,1040,720`n"
[System.IO.File]::WriteAllText($iniPath, $ini, (New-Object System.Text.UTF8Encoding($false)))

$oldAppData = $env:APPDATA
$oldFixture = $env:TINYASR_DICTATION_TEST_WAV
$appProc = $null
$noteProc = $null
$failed = $false

try {
    # --- Phase 1: rebind the global shortcut through the Hotkeys panel --------------------
    $env:APPDATA = $sandbox
    $appProc = Start-Process -FilePath $exe -PassThru
    $env:APPDATA = $oldAppData
    $appHwnd = Wait-MainWindow $appProc
    if ($appHwnd -eq [IntPtr]::Zero) { throw 'Could not find the TinyASR window' }
    Start-Sleep -Milliseconds 2400
    [HotkeyGui]::ShowWindow($appHwnd, 9) | Out-Null
    [HotkeyGui]::SetWindowPos($appHwnd, [IntPtr]::Zero, 80, 60, 1040, 720, 0x0040) | Out-Null
    [HotkeyGui]::SetForegroundWindow($appHwnd) | Out-Null
    Start-Sleep -Milliseconds 300

    Click-WindowPoint $appHwnd 856 24 350   # "Hotkeys" pill in the title bar
    Click-WindowPoint $appHwnd 691 222 220  # "Global voice typing" shortcut button
    Send-Combo @(0x11, 0x12) 0x78           # Ctrl+Alt+F9
    Start-Sleep -Milliseconds 250
    Click-WindowPoint $appHwnd 740 559 450  # "Save"

    $saved = [System.IO.File]::ReadAllText($iniPath, [System.Text.Encoding]::UTF8)
    if ($saved -match '(?m)^hotkey_dictation=Ctrl\+Alt\+F9\s*$') {
        Write-Host '  [OK]   Hotkeys panel captured Ctrl+Alt+F9 and saved it to settings.ini' -ForegroundColor Green
    } else {
        Write-Host '  [FAIL] Rebound shortcut was not written to settings.ini' -ForegroundColor Red
        $failed = $true
    }
    Stop-TestProcess $appProc
    $appProc = $null
    Start-Sleep -Milliseconds 400

    # --- Phase 2: the rebound global shortcut works from Notepad --------------------------
    $env:APPDATA = $sandbox
    $env:TINYASR_DICTATION_TEST_WAV = $Fixture
    $appProc = Start-Process -FilePath $exe -PassThru
    $env:APPDATA = $oldAppData
    $env:TINYASR_DICTATION_TEST_WAV = $oldFixture
    Start-Sleep -Milliseconds 2600

    $noteProc = Start-Process -FilePath 'notepad.exe' -PassThru
    Start-Sleep -Milliseconds 1300
    $noteProc.Refresh()
    $noteHwnd = $noteProc.MainWindowHandle
    if ($noteHwnd -eq [IntPtr]::Zero) { throw 'Could not find the Notepad window' }
    [HotkeyGui]::ShowWindow($noteHwnd, 9) | Out-Null
    $rc = New-Object HotkeyGui+RECT
    [HotkeyGui]::GetWindowRect($noteHwnd, [ref]$rc) | Out-Null
    [HotkeyGui]::SetCursorPos($rc.Left + 360, $rc.Top + 240) | Out-Null
    [HotkeyGui]::mouse_event(0x0001, 0, 0, 0, [UIntPtr]::Zero)
    [HotkeyGui]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 40
    [HotkeyGui]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 250
    [HotkeyGui]::SetForegroundWindow($noteHwnd) | Out-Null
    Start-Sleep -Milliseconds 300

    # The old default shortcut must no longer start dictation.
    Send-Combo @(0x11) 0x20
    Start-Sleep -Milliseconds 900
    $oldText = [HotkeyGui]::GetEditText($noteHwnd)
    if ($null -eq $oldText) { $oldText = '' }
    if ([string]::IsNullOrWhiteSpace($oldText)) {
        Write-Host '  [OK]   Old Ctrl+Space shortcut is inactive after rebinding' -ForegroundColor Green
    } else {
        Write-Host ("  [FAIL] Old Ctrl+Space still produced text after rebinding: [" + $oldText + "]") -ForegroundColor Red
        $failed = $true
    }

    # Start dictation with the new shortcut.
    Send-Combo @(0x11, 0x12) 0x78
    Start-Sleep -Milliseconds 900
    $fgDuring = [HotkeyGui]::GetForegroundWindow()
    if ($ScreenshotPath) {
        $dir = Split-Path -Parent $ScreenshotPath
        if ($dir -and -not (Test-Path $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
        Save-Screen $ScreenshotPath
    }
    $duration = Get-WavDuration $Fixture
    Start-Sleep -Milliseconds ([int]($duration * 1000) + 1800)
    Send-Combo @(0x11, 0x12) 0x78

    $text = ''
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 100
        $t = [HotkeyGui]::GetEditText($noteHwnd)
        if ($t) { $text = $t; break }
    }
    Start-Sleep -Milliseconds 500
    $fgAfter = [HotkeyGui]::GetForegroundWindow()
    $foregroundPid = 0
    [HotkeyGui]::GetWindowThreadProcessId($fgAfter, [ref]$foregroundPid) | Out-Null
    $text = [HotkeyGui]::GetEditText($noteHwnd)
    if ($null -eq $text) { $text = '' }

    Write-Host ("Notepad text: [" + $text + "]")
    $hasPhrase = ($text -match 'Hello! This is a test of the tiny ASR speech recognition system') -and ($text -match 'in real time')
    $focusKept = ($fgDuring -eq $noteHwnd) -and ($foregroundPid -eq $noteProc.Id)
    if ($hasPhrase) {
        Write-Host '  [OK]   Rebound global shortcut Ctrl+Alt+F9 typed recognized text into Notepad' -ForegroundColor Green
    } else {
        Write-Host '  [FAIL] Rebound shortcut did not type the expected text into Notepad' -ForegroundColor Red
        $failed = $true
    }
    if ($focusKept) {
        Write-Host '  [OK]   Overlay did not steal focus from Notepad' -ForegroundColor Green
    } else {
        Write-Host '  [FAIL] Foreground window changed during dictation' -ForegroundColor Red
        $failed = $true
    }
} catch {
    Write-Host ("  [FAIL] " + $_.Exception.Message) -ForegroundColor Red
    $failed = $true
} finally {
    $env:APPDATA = $oldAppData
    $env:TINYASR_DICTATION_TEST_WAV = $oldFixture
    if (-not $KeepOpen) {
        if ($noteProc) { Stop-Process -Id $noteProc.Id -Force -ErrorAction SilentlyContinue }
        if ($appProc) { Stop-TestProcess $appProc }
        Start-Sleep -Milliseconds 300
        Remove-Item $sandbox -Recurse -Force -ErrorAction SilentlyContinue
    }
}
if ($failed) { exit 1 }
Write-Host 'Rebindable hotkeys GUI test passed.' -ForegroundColor Green
exit 0
