TinyASR Transcriber — offline speech to text, dialogue, editor, audio import and voice typing
================================================================================================

GETTING STARTED
  TinyASR.exe already includes all 37 models in the models folder (no internet connection is needed).

  1. Choose the speech language in the top-right corner (search by English name, native name or code).
     On first run the language is Russian; all interface text is in English.
  2. Choose the audio source:
       Microphone     — capture from a microphone;
       Dialogue       — microphone ("You") and system audio ("Other party") at the same time;
       System audio   — whatever is playing through your speakers or headphones.
     The device chip next to it lets you choose a specific microphone and/or playback device.
  3. Click "Start recording" (Ctrl+R by default) and speak / start playback / start the conversation.
  4. Click "Stop" (Ctrl+R by default). You can edit the text, copy it, save it as .txt, save the
     recording as .wav, or clear it.

GLOBAL VOICE TYPING — CTRL+SPACE IN ANY APP (REBINDABLE)
  Works while another application (Notepad, a browser, a messenger, etc.) is focused.

  • Press Ctrl+Space anywhere: a small dark overlay appears at the bottom of the screen
      "Listening...   Press Ctrl+Space to finish · English  00:03"
    and TinyASR starts recording from the microphone using the language selected in the app.
  • Press Ctrl+Space again: the overlay shows "Transcribing...", the speech is recognized locally and
    the text is typed into the currently active application (a space is added at the end).
  • The overlay confirms "Text inserted" with a short preview, or shows an error
    (for example "No speech detected" or "Dictation unavailable").
  • The overlay never takes focus and ignores mouse clicks, so you can keep typing in your app.
  • If Windows blocks simulated typing (for example, the target app is running as administrator while
    TinyASR is not), the text is copied to the clipboard and the overlay asks you to press Ctrl+V.
  • The global shortcut works even if the TinyASR window is in the background or minimized. If another
    program or an input method already owns the chosen shortcut, TinyASR shows a warning in its status
    line (at startup) or in the Hotkeys panel (when saving).

REBINDING HOTKEYS
  Click the "Hotkeys" button in the TinyASR title bar (next to the window buttons) to open the shortcut
  editor. Five actions can be changed:
      Global voice typing                 Ctrl+Space      (works system-wide)
      Start / stop recording              Ctrl+R
      Save text as .txt                   Ctrl+S
      Save recorded audio as .wav         Ctrl+Shift+S
      Import audio / cancel import        Ctrl+O

  • Click the shortcut button of an action, then press the new key combination.
  • A shortcut needs Ctrl, Alt or Win (or a function key F1-F24) with another key.
      - Esc and modifier-only keys cannot be assigned.
      - Windows-reserved combinations (Alt+Tab, Alt+F4, Ctrl+Alt+Del, Win+L, ...) are rejected.
      - Ctrl+C, Ctrl+V, Ctrl+X, Ctrl+A, Ctrl+Z and Ctrl+Y stay fixed for text editing.
      - A combination already assigned to another action is rejected.
      - The global shortcut cannot be plain Ctrl + letter/digit (so it never hijacks copy/paste
        or similar keys in other applications).
  • Backspace or Delete (without modifiers) clears the selected shortcut ("Not set").
  • Esc cancels capture; Esc again (or Cancel) closes the panel without saving.
  • "Reset defaults" restores the five default shortcuts.
  • "Save" (or Enter) applies the changes, registers the new global shortcut and remembers everything
    in %APPDATA%\TinyASR\settings.ini. If another application already owns the requested global
    shortcut, the panel shows an error and stays open; Cancel restores the previous shortcut.
  • Current shortcuts are shown in tooltips, empty-state keycaps, the status line and the dictation
    overlay. Hotkeys can be changed while idle or while a model is loading.

DIALOGUE MODE
  Microphone and system audio are recorded simultaneously by two independent recognizers.
  Turns are labelled "You:" (indigo, microphone) and "Other party:" (amber, system audio) and are
  interleaved by audio time. Once stopped, the dialogue becomes normal editable text with those labels.
  The wave button saves the recording as stereo WAV 16 kHz PCM16:
      left channel  — microphone ("You"),
      right channel — system audio ("Other party").

EDITING TEXT
  Click inside the text and type. Selection with the mouse, double-click selects a word.
  • Arrow keys move the caret; Shift+arrows extends the selection; Ctrl+arrows move by word.
  • Home/End — start/end of line; Ctrl+Home/End — start/end of text.
  • Backspace/Delete/Enter; Ctrl+V / Ctrl+X / Ctrl+C — paste / cut / copy; Ctrl+A — select all.
  • Ctrl+Z — undo, Ctrl+Y (or Ctrl+Shift+Z) — redo; undo/redo buttons are in the panel header.
  • The word counter updates live. Clearing the text (trash button) needs two clicks within 3 seconds
    and can be undone with Ctrl+Z.
  • Text is read-only while TinyASR is recording, dictating or importing (selection and copying work).

SAVING THE RECORDED AUDIO
  The wave button in the bottom row saves the recorded track of the last live recording:
   • Microphone or System audio — mono WAV, 16 kHz, PCM16;
   • Dialogue — stereo WAV, 16 kHz, PCM16 (left = microphone, right = system audio).
  A new live recording replaces the previous track. Clearing text does not delete the recording.

AUDIO IMPORT (NON-REALTIME)
  Click the import button (up arrow out of a tray) or drag and drop an audio file onto the window.
  Supported formats: WAV, MP3, M4A/AAC, FLAC, WMA (decoded through Windows Media Foundation; WAV also
  uses the built-in parser). OGG requires a system codec. The file is transcribed by tinyasr's
  full-context pass without real-time constraints; progress is shown at the bottom of the panel and in
  the status line. The red X button cancels the import. The result is appended as paragraphs and can be
  undone with Ctrl+Z.

HOTKEYS (DEFAULTS)
  Rebindable actions — click "Hotkeys" in the title bar to change them:
    Ctrl+Space       global voice typing: start / stop dictation in any application
    Ctrl+R           start / stop recording in TinyASR
    Ctrl+S           save text as .txt (UTF-8)
    Ctrl+Shift+S     save recorded audio as .wav
    Ctrl+O           import audio / cancel a running import
  Fixed editing and navigation keys:
    Ctrl+Z / Ctrl+Y  undo / redo
    Ctrl+C / Ctrl+X / Ctrl+V   copy / cut / paste
    Ctrl+A           select all text
    Arrows, Home/End, Backspace, Delete, Enter, PgUp/PgDn, Esc
    Ctrl+V, Backspace   paste / delete in the language search box

SETTINGS
  Language, audio source, devices, hotkeys and window geometry are stored in:
  %APPDATA%\TinyASR\settings.ini
  (hotkeys are saved as hotkey_dictation, hotkey_record, hotkey_save_text, hotkey_save_audio and
  hotkey_import, for example hotkey_dictation=Ctrl+Space; use None for an unassigned action).

CONSOLE COMPANION (tinyasr-cli.exe)
  tinyasr-cli.exe --help
  tinyasr-cli.exe --lang ru file.wav                 transcribe a WAV file (PCM/float, 16–48 kHz, mono/stereo)
  tinyasr-cli.exe --import --lang en file.mp3        audio import: decode + non-realtime full-context pass
  tinyasr-cli.exe --import --lang ru file.m4a        M4A/AAC, FLAC, WAV, WMA work the same way
  tinyasr-cli.exe --check-catalog                    verify all 37 models and the language catalog
  tinyasr-cli.exe --list-langs                       list all 94 language variants
  tinyasr-cli.exe --self-test                        built-in self-tests (dialogue, resampler, WAV)
  tinyasr-cli.exe --system 15 --lang ru --save-audio out.wav    system audio -> mono WAV
  tinyasr-cli.exe --mic 10 --lang ru --save-audio out.wav       microphone -> mono WAV
  tinyasr-cli.exe --dialogue 20 --lang ru --save-audio dlg.wav  dialogue -> stereo WAV
  tinyasr-cli.exe --lang ru --live file.wav          feed a WAV through the streaming session in real time

  Models are loaded from the models folder next to tinyasr-cli.exe (or pass --models <folder>).

CONTENTS
  TinyASR.exe            GUI application (C++20, WinAPI, Direct2D/DirectWrite)
  tinyasr-cli.exe        console companion
  models\                37 .tzf models + silero_vad.onnx + tinypar.tpar (~1.45 GB)
  LICENSE.txt            GNU GPL v3.0
  THIRD_PARTY_NOTICES.txt

LICENSE
  The application and the tinyasr engine are distributed under GPL-3.0-or-later.
  Source code: project folder (src/, third_party/tinyasr/, tools/, tests/, build.ps1).
  tinyasr © dkaraush — https://github.com/dkaraush/tinyasr
  Silero VAD — MIT. Models trained on YODAS v3 (CC BY 3.0). Details in THIRD_PARTY_NOTICES.txt.

VERIFICATION
  tests\run_tests.ps1 in the project folder performs 20 checks: all 37 models and the catalog, unit
  self-tests, recognition (Russian/English 16 kHz and 44.1 kHz stereo, French, Spanish, German),
  streaming mode, WAV/MP3/M4A/FLAC import and dialogue capture into a stereo WAV.
  tests\gui_dictation_test.ps1 checks global Ctrl+Space voice typing end-to-end with Notepad.
  tests\gui_hotkeys_test.ps1 rebinds the global shortcut to Ctrl+Alt+F9 through the Hotkeys panel and
  checks the new shortcut end-to-end with Notepad.
