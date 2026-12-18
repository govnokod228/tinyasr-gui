#requires -Version 5.1
<#
    End-to-end GUI test for global voice typing (Ctrl+Space) on an interactive desktop.

    Launches TinyASR.exe with an isolated settings folder, focuses Notepad, presses Ctrl+Space
    globally, waits while a WAV fixture is streamed through the dictation test hook
    (TINYASR_DICTATION_TEST_WAV instead of the microphone), presses Ctrl+Space again and checks
    that the recognized text was typed into Notepad without stealing focus.

    The test hook only replaces the audio source; the real tinyasr streaming session, overlay,
    WM_HOTKEY handling, finalization and SendInput Unicode typing are all exercised.
#>
param(
    [string]$Fixture = (Join-Path $PSScriptRoot 'audio\english_tts_16k.wav'),
    [string]$ModelFile = 'en-ru-uk.tzf',
    [string]$LanguageCode = 'en',
    [string]$ScreenshotPath = '',
    [string]$DoneScreenshotPath = '',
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
public class GuiTest {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  public delegate bool EnumChildProc(IntPtr hWnd, IntPtr lParam);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr hWnd, EnumChildProc cb, IntPtr lParam);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr hWnd, StringBuilder sb, int max);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hWnd, uint msg, IntPtr wParam, StringBuilder lParam);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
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

function Send-CtrlSpace {
    [GuiTest]::keybd_event(0x11, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 50
    [GuiTest]::keybd_event(0x20, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 70
    [GuiTest]::keybd_event(0x20, 0, 2, [UIntPtr]::Zero)
    [GuiTest]::keybd_event(0x11, 0, 2, [UIntPtr]::Zero)
}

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

# Isolated settings folder with the requested language preselected.
$sandbox = Join-Path $env:TEMP ('tinyasr_gui_' + [guid]::NewGuid().ToString('N'))
$appData = Join-Path $sandbox 'TinyASR'
New-Item -ItemType Directory -Force -Path $appData | Out-Null
$hexCode = -join ([System.Text.Encoding]::UTF8.GetBytes($LanguageCode) | ForEach-Object { $_.ToString('x2') })
$ini = "language=$ModelFile|$hexCode`nsource=mic`nmic_device=`nsys_device=`nwindow=100,80,1040,720`n"
[System.IO.File]::WriteAllText((Join-Path $appData 'settings.ini'), $ini, (New-Object System.Text.UTF8Encoding($false)))

# Make sure no other instance owns Ctrl+Space.
Get-Process TinyASR -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 300

$oldAppData = $env:APPDATA
$oldFixture = $env:TINYASR_DICTATION_TEST_WAV
$appProc = $null
$noteProc = $null
$failed = $false
try {
    $env:APPDATA = $sandbox
    $env:TINYASR_DICTATION_TEST_WAV = $Fixture
    $appProc = Start-Process -FilePath $exe -PassThru
    $env:APPDATA = $oldAppData
    $env:TINYASR_DICTATION_TEST_WAV = $oldFixture
    Start-Sleep -Milliseconds 2600

    $noteProc = Start-Process -FilePath 'notepad.exe' -PassThru
    Start-Sleep -Milliseconds 1400
    $noteProc.Refresh()
    $noteHwnd = $noteProc.MainWindowHandle
    if ($noteHwnd -eq [IntPtr]::Zero) { throw 'Could not find the Notepad window' }
    [GuiTest]::ShowWindow($noteHwnd, 9) | Out-Null
    if ($ScreenshotPath -or $DoneScreenshotPath) {
        $vs = [System.Windows.Forms.SystemInformation]::VirtualScreen
        [GuiTest]::SetWindowPos($noteHwnd, [IntPtr]::Zero, $vs.X, $vs.Y, $vs.Width, $vs.Height - 46, 0x0004) | Out-Null
        Start-Sleep -Milliseconds 200
    }
    $rc = New-Object GuiTest+RECT
    [GuiTest]::GetWindowRect($noteHwnd, [ref]$rc) | Out-Null
    [GuiTest]::SetCursorPos($rc.Left + 360, $rc.Top + 240) | Out-Null
    [GuiTest]::mouse_event(0x0001, 0, 0, 0, [UIntPtr]::Zero)
    [GuiTest]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 40
    [GuiTest]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 250
    [GuiTest]::SetForegroundWindow($noteHwnd) | Out-Null
    Start-Sleep -Milliseconds 300

    # Start global dictation from Notepad using Ctrl+Space.
    Send-CtrlSpace
    Start-Sleep -Milliseconds 900
    $fgDuring = [GuiTest]::GetForegroundWindow()
    if ($ScreenshotPath) {
        $dir = Split-Path -Parent $ScreenshotPath
        if ($dir -and -not (Test-Path $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
        Save-Screen $ScreenshotPath
    }

    $duration = Get-WavDuration $Fixture
    Start-Sleep -Milliseconds ([int]($duration * 1000) + 1800)
    Send-CtrlSpace
    $text = ''
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 100
        $t = [GuiTest]::GetEditText($noteHwnd)
        if ($t) { $text = $t; break }
    }
    if ($DoneScreenshotPath) {
        Start-Sleep -Milliseconds 450
        $dir = Split-Path -Parent $DoneScreenshotPath
        if ($dir -and -not (Test-Path $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
        Save-Screen $DoneScreenshotPath
    }
    Start-Sleep -Milliseconds 600
    $fgAfter = [GuiTest]::GetForegroundWindow()
    $foregroundPid = 0
    [GuiTest]::GetWindowThreadProcessId($fgAfter, [ref]$foregroundPid) | Out-Null
    $text = [GuiTest]::GetEditText($noteHwnd)
    if ($null -eq $text) { $text = '' }

    Write-Host ("Notepad text: [" + $text + "]")
    $hasPhrase = ($text -match 'Hello! This is a test of the tiny ASR speech recognition system') -and ($text -match 'in real time')
    $focusKept = ($fgDuring -eq $noteHwnd) -and ($foregroundPid -eq $noteProc.Id)
    if ($hasPhrase) { Write-Host '  [OK]   Recognized text was typed into Notepad via global Ctrl+Space' -ForegroundColor Green }
    else { Write-Host '  [FAIL] Recognized text was not typed into Notepad' -ForegroundColor Red; $failed = $true }
    if ($focusKept) { Write-Host '  [OK]   Overlay did not steal focus from the target application' -ForegroundColor Green }
    else { Write-Host '  [FAIL] Foreground window changed during dictation' -ForegroundColor Red; $failed = $true }
} catch {
    Write-Host ("  [FAIL] " + $_.Exception.Message) -ForegroundColor Red
    $failed = $true
} finally {
    $env:APPDATA = $oldAppData
    $env:TINYASR_DICTATION_TEST_WAV = $oldFixture
    if (-not $KeepOpen) {
        if ($noteProc) { Stop-Process -Id $noteProc.Id -Force -ErrorAction SilentlyContinue }
        if ($appProc) { Stop-Process -Id $appProc.Id -Force -ErrorAction SilentlyContinue }
        Start-Sleep -Milliseconds 300
        Remove-Item $sandbox -Recurse -Force -ErrorAction SilentlyContinue
    }
}
if ($failed) { exit 1 }
Write-Host 'Global dictation GUI test passed.' -ForegroundColor Green
exit 0
