# TinyASR Transcriber 2.2

An offline Windows speech-to-text application powered by the [tinyasr](https://github.com/dkaraush/tinyasr) engine. Everything runs locally without an internet connection — all 37 models covering 94 language variants are bundled with the app.

![Main window](docs/screenshots/main.png)

## Features

* **Three capture modes:** Microphone, System audio (what you hear in your speakers/headphones), or **Dialogue** — captures both simultaneously with speaker labels (`You` and `Other party`).
* **Global voice typing:** Press `Ctrl+Space` in any application (Notepad, browser, messenger), speak, and press it again — the recognized text is typed directly at your cursor.
* **Audio import:** Drag and drop or open WAV, MP3, M4A/AAC, FLAC, or WMA files for non-realtime transcription.
* **Built-in editor & export:** Edit the transcript directly (`Ctrl+Z` / `Ctrl+Y` supported), save as `.txt`, or export the recorded audio as `.wav` (Dialogue exports as stereo: left channel = microphone, right channel = system audio).
* **Rebindable hotkeys:** Customize all main shortcuts in the **Hotkeys** menu.

## Quick Start

1. Run `dist\TinyASR.exe`.
2. Select your language and audio source (Microphone, System audio, or Dialogue).
3. Click **Start recording** (`Ctrl+R`) and speak.
4. Press `Ctrl+R` again to stop. Edit, copy, or save the result.

### Default Hotkeys

* `Ctrl+Space` — Global voice typing in any active window.
* `Ctrl+R` — Start / stop recording.
* `Ctrl+S` — Save text as `.txt`.
* `Ctrl+Shift+S` — Save recorded audio as `.wav`.
* `Ctrl+O` — Import audio file.

## CLI Companion

`tinyasr-cli.exe` is included next to the main executable for command-line usage:

```powershell
# Transcribe an audio file
.\tinyasr-cli.exe --import --lang en audio.mp3

# Record system audio (15 sec) and save to WAV
.\tinyasr-cli.exe --system 15 --lang en --save-audio out.wav

# Record dialogue (microphone + system audio, 20 sec)
.\tinyasr-cli.exe --dialogue 20 --lang en --save-audio dialog.wav