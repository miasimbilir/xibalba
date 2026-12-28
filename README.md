# Xibalba

**Xibalba** is a native, 64-bit port of the 1995 Windows 95 release of **Pitfall: The Mayan Adventure**
(Activision / Kinesoft), made by **statically recompiling** the original `PITFALL.EXE` into C and running it on top of SDL3.
The name comes from the Maya underworld — the game's last stages are the Xibalba Falls.

https://github.com/user-attachments/assets/976e8030-5333-4139-ac48-20f5d3ca2477

## What it adds

* **Native 64-bit program for Windows, macOS and Linux**, no compatibility settings, no 256-colour mode, no CD in the drive.
* **Full screen by default**, sharp integer scaling to any size; window mode in the options (Alt+Enter toggles).
* **Widescreen 16:9 and 16:10**: the levels show more to the sides; the 4:3 screens (title, bonus rooms)
  get faint carved side panels made from the game's own art.
* **Filters**: Sharp, Faithful (MMPX pixel-art smoothing) and CRT (scanlines, curved glass, glow).
* **Console-style menus** in the game's own font: a title menu, a pause menu on Esc / Start that works everywhere,
  options, level select and controls, all usable with keyboard or controller.
* **Modern controllers** (Xbox, PlayStation, Switch and others through SDL3), remappable; in the Simon bonus rooms
  the matching buttons are shown under the 1 / 2 / 3 signs.
* **Continue**: the game saves when a level starts; CONTINUE on the title menu takes you back there with your score,
  lives and items. (The original had no saves.) Starting a new game keeps the replaced save as `continue-previous.ini`.
* **Game speed**: normal (the original's default, 58.8 Hz), or 70 Hz as in the original's 320x200 full screen with
  "Sync Full Screen to Monitor" ticked — the whole game runs about 19% faster.
* **Six languages, in the game itself**: English, French, German, Italian, Spanish and Turkish. The original only translated
  its Windows menus; here the in-game texts, level signs, cutscene lines and credits are translated too, with the
  accented and Turkish letters drawn from the game's own fonts. The Turkish translation is the author's; the French,
  German, Italian and Spanish texts are new and still want a native speaker's eye — corrections are welcome in the
  issues.
* **RecompLauncher Easy Setup**: pick your CD image once and press Play (`package/recomplauncher.json`).

**No game data is included.** You need your own copy of the original **US Windows 95 CD**. The program reads the
game files and the CD audio tracks from your disc image once, and checks `PITFALL.EXE` by SHA-256.

## How it works

The Windows 95 version is unusual: most of the game logic is the 32X/Mega Drive game code, hand-converted to
x86 assembly by Kinesoft ("Exodus" technology) — threaded scripts (`lodsd; jmp eax`), a per-frame coroutine
that saves `esp` and returns to the Windows shell, and debug labels embedded in the code segment. Around it sits a
small Visual C++ 2.x Windows shell (GDI DIB rendering, Miles Sound System, MCI CD audio, a 17 ms multimedia timer).

* `tools/codemap.py` builds an instruction-level map of `.text` from the entry point and every relocation that
  points into code, separating jump tables, embedded strings and script data from code (70 352 instructions).
* `tools/recompile.py` translates **every** instruction to C (`gen/chunk_*.c`): emulated registers and stack,
  lazy flags, `goto` inside a chunk, a dispatcher for indirect jumps and returns. The game's coroutine works
  unchanged because the stack is emulated.
* **Hooks** (`tools/hooks.py` → `src/hooks/*.c`): a table maps guest addresses to handwritten C functions. The
  generated code calls `uint32_t fn(uint32_t eip)` just before the instruction at that address; the function sees
  the emulated registers and memory and returns 0 (run the instruction), 1 (skip it) or a guest address to continue
  at. That is enough to patch a constant, wrap a function or replace it entirely while the dispatcher and the
  emulated stack keep working. Widescreen (`src/hooks/widescreen.c`) is built this way: a wider drawing camera,
  more tile columns, sprite clipping and HUD placement, without touching game logic. `PIT_START_LEVEL=n`
  (`src/hooks/debug.c`) starts the game at level n for tests.
* `src/runtime/` is the CPU core: guest memory (the EXE is loaded at its original base), flag evaluation,
  string instructions, x87, and thunks that route the game's Win32 imports to the compatibility layer.
* `src/compat/` re-implements the Win32 functions the game uses (KERNEL32, USER32, GDI32, WINMM, ADVAPI32,
  COMCTL32, the Miles `WAIL32.DLL` API) on SDL3: windows and message queue, 8-bit DIB + palette presentation with
  sharp integer scaling, dialogs and property sheets rendered from the game's own resources, timers, gamepad,
  CD audio from WAV tracks, sound effects through an SDL mixer. Settings go to an INI file instead of the registry.
* `tests/` is a differential test suite: each instruction form found in the game runs on the real CPU
  (32-bit MASM) and through the recompiler, and the results (registers, flags, memory, x87) are compared —
  ~4 800 forms, ~240 000 cases per run, 0 differences.

## Building (Windows)

Requirements: Visual Studio 2022 Build Tools (C, x64), CMake (the one bundled with VS works), Python 3 with
`pefile` and `capstone`, Git Bash. SDL3 is expected in `third_party/sdl3`.

```sh
py -3 tools/recompile.py <path to your PITFALL.EXE> gen   # generate gen/ from your own copy
py -3 tools/make_icon.py <path to your PITFALL.EXE> gen  # program icon from the game's own icon
sh tools/build.sh                                       # → build/Release/xibalba.exe
sh tests/run.sh --cases 50 --seed 11                    # optional: differential tests (~20 s)
```

## Building (Linux, macOS)

Requirements: a C compiler, CMake, Python 3 and SDL3 (`libsdl3-dev`, or `brew install sdl3`). Generate `gen/` with
`tools/recompile.py` as above (`python3` instead of `py -3`), then:

```sh
sh tools/build-linux.sh     # → build-linux/xibalba      package: bash tools/package_linux.sh
sh tools/build-macos.sh     # → build-macos/xibalba      package: bash tools/package_macos.sh
```

The macOS package needs `gen/icon_1024.png`, a copy of the `logo.png` made by `tools/make_icon.py`.

## Running

Start `xibalba.exe` (Windows), `Xibalba.app` (macOS) or `./xibalba` (Linux). On first start it asks for your CD image (`.cue`, `.ccd`, `.iso`, `.img`/`.bin`, or a folder
with a copy of the CD). Use a `.cue/.bin` or `.ccd/.img` image to keep the CD music; an `.iso` or a folder has no
audio tracks. Data goes to `recompdata/` next to the program, on macOS to
`~/Library/Application Support/Xibalba/` (or `RECOMPLAUNCHER_DATA`).

RecompLauncher integration: `xibalba --prepare --game=<image>` and `xibalba --identify --game=<image>`
(see `package/recomplauncher.json`).

Default controls: arrow keys move, **W** jump, **E** sling, **Q** whip, **Space** select item, **Esc** pause menu,
**Alt+Enter** full screen / window. Controllers: A / Cross jump, B / Circle sling, X / Square whip, Y / Triangle select
item, Start pause — remappable in Options → Controller. In the Simon rooms X / Y / B (by position) act as 1 / 2 / 3.

Settings live in `recompdata/saves/settings.ini` (`fullscreen`, `widescreen` 0/1/2, `filter` sharp/faithful/crt,
`side_fill` glyph/black, `renderer` auto or an SDL driver such as direct3d12/opengl/software, `game_speed` normal/70hz, `language` auto/en/fr/it/es/de/tr) and can also be changed in the game's options or in RecompLauncher.
By default the game starts in the system's language when it has it, otherwise in English.

### Developer switches

| Variable | Effect |
|---|---|
| `PIT_AUTO=1` | hidden window, no mouse capture (automated runs) |
| `PIT_DURATION=ms` | quit after the given time |
| `PIT_CAPTURE=dir`, `PIT_CAPTURE_INTERVAL=ms`, `PIT_CAPTURE_SCREEN=1`, `PIT_CAPTURE_FULL=1` | save presented frames as BMP |
| `PIT_INPUT="ms:Key;ms:-Key;ms:CLICKx,y"` | scripted input |
| `PIT_FPS=1` | log frames per second |
| `PIT_DEBUG_CAMERA=1` | log the game's and the drawn camera of every frame (widescreen) |
| `PIT_NO_AUDIO=1` | run without an audio device |
| `PIT_CAPTURE_FINAL=1` | capture the final presented window image (after the filter) |
| `PIT_START_LEVEL=n` | start directly at level n (testing) |
| `PIT_TEST_PAD=xbox\|ps\|nintendo` | attach an SDL virtual gamepad for tests (`PIT_TEST_PAD_LATE=1`: attach on `pad.attach` in `PIT_INPUT`) |
| `PIT_TEXT_DUMP=dir`, `PIT_CREDITS_TAIL=n` | dump the derived font glyphs / start the credits near the end (text layer tests) |
| `PIT_SET_<key>=value` | override a `settings.ini` value for one run (e.g. `PIT_SET_widescreen=1`) |

`xibalba.exe <ASSETS folder> [cdaudio folder]` runs directly from extracted files (developer mode).

## Licenses

* Code in this repository: MIT (see `LICENSE`).
* SDL3: zlib license.
* The dialog font is rasterized from Liberation Sans/Serif (SIL Open Font License 1.1).
* Translations (`lang/`): MiAsimBilir (Turkish); French, German, Italian and Spanish texts made for this project.
* Pitfall: The Mayan Adventure © 1995 Activision; the Windows port © 1995 Kinesoft Development. This project
  repository contains no game data and no game code: `gen/` is generated locally from your own `PITFALL.EXE`.
  The game's graphics, sound, music and levels are always read from your own CD.

## Credits

Recomp, widescreen, menus, controller support, translations: **MiAsimBilir**. Pitfall: The Mayan Adventure by
Activision (1995); Windows port by Kinesoft Development. This is a fan project, not affiliated with Activision.

