# SpaceCadetPinball (Maximally Optimized Web Port)

Maximally optimized Emscripten/WebGL build of `3D Pinball for Windows - Space Cadet`, based on the decompilation by [k4zmu2a/SpaceCadetPinball](https://github.com/k4zmu2a/SpaceCadetPinball) and the Emscripten port by [alula/SpaceCadetPinball](https://github.com/alula/SpaceCadetPinball).

**Play online:** <https://taylorsatula.github.io/SpaceCadetPinball/>

## Optimizations

- **requestAnimationFrame main loop (`SpaceCadetPinball/winmain.cpp`):** Replaced `setTimeout`-based `emscripten_set_main_loop_arg(..., 60, ...)` and `std::this_thread::sleep_for` (which compiles to a `performance.now()` spin loop under Emscripten) with `fps=0` rAF scheduling and elapsed-time update/render accumulators.
- **Dirty-rect and skip-unchanged texture uploads (`SpaceCadetPinball/render.cpp`, `score.cpp`, `TTextBox.cpp`, `pb.cpp`, `winmain.cpp`):** Coalesces changed `vscreen` regions into up to 8 sub-rectangles for `SDL_UpdateTexture` and skips uploads completely when frames are unchanged (such as while paused).
- **GPU-side table nudge and static texture (`SpaceCadetPinball/render.cpp`):** Switched `vScreenTex` from `SDL_TEXTUREACCESS_STREAMING` to `SDL_TEXTUREACCESS_STATIC` (freeing SDL2 GLES2's staging buffer) and renders the shifted playfield and fixed sidebar as two GPU quads in `render::PresentVScreen()`.
- **Physics/render decoupling (`SpaceCadetPinball/pb.cpp`, `TBall.cpp`, `render.cpp`, `winmain.cpp`):** Runs `TBall::Repaint()`, `render::update()`, and `score::update()` once per presented frame rather than on every intermediate physics step when `UPS > FPS`, while keeping `TBall::UpdateZ()` in physics and deduplicating `render::dirty_list`.
- **MIDI stop and idle synthesis skip (`SpaceCadetPinball/midi.cpp`):** Implemented `midi::music_stop()` and Full Tilt playback/shutdown under `MUSIC_TSF` with `SDL_LockAudio()` guards, and added an early return in `midi::sdl_audio_callback()` when stopped with zero active voices.
- **Batched ImGui rendering (`SpaceCadetPinball/imgui_sdl.cpp`):** Uses `SDL_RenderGeometryRaw` on SDL >= 2.0.18 instead of CPU pixel-by-pixel triangle rasterization into render-target textures (legacy fallback retained under `#else`).
- **Externalized, trimmed SoundFont and clean Emscripten link flags (`scripts/trim_sf2.py`, `CMakeLists.txt`, `SpaceCadetPinball/midi.cpp`):** Excludes `gm_sf2.cpp` (3.1 MiB static data) from `.wasm`, trims `gm.sf2` at build time to the presets and drum keys used by `game_resources` MIDI files (3,208,108 B -> 160,118 B for `PINBALL.MID`, falling back to full `gm.sf2` for Full Tilt `.MDS` tracks or when Python 3 is absent), unlinks `/gm.sf2` after load, removes unused `idbfs.js`, `--bind`, and deprecated `DEMANGLE_SUPPORT`, restricts `imgui_demo.cpp` to Debug/unset builds, and excludes unused files (`table.bmp`, `PINBALL2.MID`, `FONT.DAT`, `wavemix.inf`, `README.txt`) from preloading.

## Measured Results

Measured in headless Chromium (`--use-angle=gl`, AMD Radeon 860M):

| Metric | Original live build (`pinball.alula.me`) | Rebuilt upstream `master` | This build |
|---|---:|---:|---:|
| Playing FPS / p95 frame | 30.71 / 32.9 ms | 60.04 / 16.8 ms | 59.94 / 16.8 ms |
| Playing main-thread task | 2.76%, 0.90 ms/f | 77.41%, 12.86 ms/f | 3.00%, 0.50 ms/f |
| Paused main-thread task | 2.61%, 0.85 ms/f | 77.29%, 12.89 ms/f | 2.23%, 0.37 ms/f |
| Texture upload (playing) | 29,947 KB/s | 58,539 KB/s | 1,159 KB/s active, 20 to 50 KB/s light |
| Texture upload (paused) | 29,871 KB/s | 58,442 KB/s | 0 KB/s (0 calls) |
| Menu open draws per frame | 108.0 | 27.0 | 5.0 |
| Paused non-zero audio buffers | 141 / 141 | 142 / 142 | 0 / 140 |
| WASM heap | 69.19 MB | 28.25 MB | 16.50 MB |
| Web payload size | 6.8 MB | 7.1 MB | 3.7 MB (`1.6M` wasm, `2.0M` data, `188K` js) |

Under 10x CPU throttling, this build holds 59.99 fps on WebGL (`2.68 ms/frame`) and 60.00 fps on SwiftShader (`3.84 ms/frame`).

## Building for Web (Emscripten)

Place the original Windows XP or Full Tilt game data files (excluding `.exe`) in `game_resources/`, activate Emscripten (`emsdk`), and build:

```sh
mkdir -p build-ems && cd build-ems
emcmake cmake .. -DCMAKE_BUILD_TYPE=Release
make -j4
```

Outputs are written to `bin/SpaceCadetPinball.{html,js,wasm,data}`.

## Play Locally as a Desktop App

`scripts/play-local.sh` serves the build over a loopback HTTP server and opens it in a chromeless Chromium app window, with no address bar, tab strip, or bookmark bar:

```sh
./scripts/play-local.sh
```

The server starts on `127.0.0.1:8766` only if nothing is already listening there, and stays up after the window closes. Options: `--port N`, `--size WxH`, `--browser /path/to/chrome`, `--no-open` (print the URL and exit).

The launcher needs a Chromium-family browser: a system `chromium`, `chromium-browser`, `google-chrome`, `google-chrome-stable`, `brave-browser`, or `microsoft-edge`, or the Chrome for Testing copy Playwright keeps under `~/.cache/ms-playwright`. Without one it falls back to `xdg-open`, which opens a normal browser window.

To add an application-menu entry that can be pinned to a dock:

```sh
./scripts/install-desktop-entry.sh            # writes ~/.local/share/applications/spacecadet-pinball.desktop
./scripts/install-desktop-entry.sh --uninstall
```

The entry points at this checkout, so run the installer again after moving or cloning it elsewhere. Pin it by running the entry once, then right-clicking its dock icon.

---

## Original Upstream README

**Summary:** Reverse engineering of `3D Pinball for Windows – Space Cadet`, a game bundled with Windows.

**How to play:** Place compiled executable into a folder containing original game resources (not included).\
Supports data files from Windows and Full Tilt versions of the game.

**Known source ports:**
| Platform | Author | URL |
| --- | --- | --- |
| PS Vita | Axiom | <https://github.com/suicvne/SpaceCadetPinball_Vita> |

Platforms covered by this project: desktop Windows and Linux.
\
\
\
\
\
\
**Source:**
 * `pinball.exe` from `Windows XP` (SHA-1 `2A5B525E0F631BB6107639E2A69DF15986FB0D05`) and its public PDB
 * `CADET.EXE` 32bit version from `Full Tilt! Pinball` (SHA-1 `3F7B5699074B83FD713657CD94671F2156DBEDC4`)

**Tools used:** `Ghidra`, `Ida`, `Visual Studio`

**What was done:**
 * All structures were populated, globals and locals named.
 * All subs were decompiled, C pseudo code was converted to compilable C++. Loose (namespace?) subs were assigned to classes.

**Compiling:**\
Project uses `C++11` and depends on `SDL2` libs.\
On Windows:\
Download and unpack devel packages for `SDL2` and `SDL2_mixer`.\
Set paths to them in CMakeLists.txt, see suggested placement in /Libs.\
Compile with Visual Studio; tested with 2019. 

On Linux:\
Install devel packages for `SDL2` and `SDL2_mixer`.\
Compile with CMake; tested with GCC 10, Clang 11. 

**Plans:**
 * ~~Decompile original game~~
 * ~~Resizable window, scaled graphics~~
 * ~~Loader for high-res sprites from CADET.DAT~~
 * Misc features of Full Tilt: 3 music tracs, multiball, centered textboxes, etc.
 * Cross-platform port
   * Using SDL2, SDL2_mixer, ImGui
   * Maybe: Android port
 * Maybe x2: support for other two tables 
   * Table specific BL (control interactions and missions) is hardcoded, othere parts might be also patched

**On 64-bit bug that killed the game:**\
I did not find it, decompiled game worked in x64 mode on the first try.\
It was either lost in decompilation or introduced in x64 port/not present in x86 build.\
Based on public description of the bug (no ball collision), I guess that the bug was in `TEdgeManager::TestGridBox`
