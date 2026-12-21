# Authoring Custom Tables and Artwork

This document describes what the SpaceCadetPinball engine expects from a table, what is already data-driven, what is hardcoded to Space Cadet, and the concrete code and asset work required to build new tables with custom artwork.

## 1. Engine Split: Data-Driven Core vs. Hardcoded Space Cadet Layer

The engine separates physical simulation and rendering from table-specific game rules:

| Subsystem | Files | Reusable as-is? | Notes |
|---|---|---|---|
| Physics, collision grid, 2D/3D primitives | `pb.cpp`, `TEdgeManager.cpp`, `TEdgeSegment.cpp`, `TLine.cpp`, `TCircle.cpp`, `TFlipperEdge.cpp`, `maths.cpp`, `nudge.cpp` | Yes | Operates purely in table world coordinates and collision-group bitmasks. |
| Reusable table components | `TPinballTable.cpp`, `TTableLayer.cpp`, `TBall.cpp`, `TWall`, `TFlipper`, `TPlunger`, `TBumper`, `TRamp`, `TSink`, `TKickout`, `THole`, `TPopupTarget`, `TSoloTarget`, `TRollover`, `TLightRollover`, `TLight`, `TLightGroup`, `TLightBargraph`, `TFlagSpinner`, `TGate`, `TOneway`, `TKickback`, `TBlocker`, `TDrain`, `TTripwire`, `TDemo`, `TComponentGroup`, `TSound`, `TTimer`, `TTextBox` | Yes | Instantiated from `table_objects` (IDs `1000`..`1033`), configured via attributes. |
| Projection and software z-buffered renderer | `proj.cpp`, `render.cpp`, `zdrv.cpp`, `gdrv.cpp` | Yes | Uses a data-driven 3x4 camera matrix, 32-bit `ColorRgba` bitmaps, and 16-bit depth maps. |
| Binary asset loader | `partman.cpp`, `GroupData.cpp`, `loader.cpp` | Partial | Reads `PARTOUT(4.0)RESOURCE` `.DAT` files only (no packer; 236-color indexed palette). |
| Table rules, scoring, missions, text strings | `control.h`, `control.cpp`, `pinball.cpp` | No | Hardcoded to Space Cadet's 88 score components, 142 auxiliary components, mission state machine, and `rc_strings` table. |
| Table selection and sidebar metadata | `TPinballTable.cpp`, `pb.cpp`, `fullscrn.cpp`, `winmain.cpp`, `score.cpp` | Partial | Hardcodes `score1`, `ballcount1`, `player_number1`, `info_text_box`, `mission_text_box`, `PINBALL.DAT`/`CADET.DAT`, and 3 fixed resolutions. |

A new table requires three deliverables:

1. **Table geometry and component definitions** (world-space collision shapes, camera matrix, physics parameters, component list).
2. **Aligned 2D artwork and 16-bit depth maps** (background, playfield z-map, per-state component sprites, ball frames, score digits, audio).
3. **Table rules and loader wiring** (either a custom `.DAT` packer or a modern JSON/PNG loader, plus a table controller for scoring and missions).

---

## 2. Coordinate System, Camera Projection, and Alignment

### 2.1 Projection math (`SpaceCadetPinball/proj.cpp`)

The physics simulation runs in 3D table coordinates `(X, Y, Z)` where the flat playfield lies on `Z = 0` (ball center at `Z = ball->Offset`) and ramps raise `Z` along triangular ramp planes. Visual coordinates are computed from a row-major 3x4 camera matrix loaded from the `camera_info` group (`pb.cpp`):

- `camera_info` stores 15 floats: 12 floats for `mat4_row_major` (`Row0`, `Row1`, `Row2`; `Row3` is fixed to `[0, 0, 0, 1]`), followed by `projD`, `zMin`, and `zScaler`.
- `TTableLayer` later overrides the projection center `(centerx, centery)` from group `table`, float attribute `700 + fullscrn::GetResolution()`.

For any 3D point `p = (X, Y, Z)`:

```text
cam = matrix * [X, Y, Z, 1]^T
screen_x = int(cam.X * (projD / cam.Z) + centerx)
screen_y = int(cam.Y * (projD / cam.Z) + centery)
z_dist   = sqrt(cam.X^2 + cam.Y^2 + cam.Z^2)
z_u16    = uint16_t((z_dist - zMin) * zScaler)
```

`z_u16` is the exact value stored in 16-bit z-maps (`zmap_header_type`) and computed per frame for each ball in `render::ball_set()`. Smaller `z_u16` values are closer to the camera; `0xFFFF` is the cleared background depth.

As a reference, Space Cadet (`PINBALL.DAT`) defines world bounds `X in [-8, 8]`, `Y in [-14, 15]`, ball radius `0.3`, camera matrix rows `[1, 0, 0, 0]`, `[0, -0.913545, 0.406737, 3.791398]`, `[0, -0.406737, -0.913545, 24.675402]`, `projD = -400.000702`, `zMin = 19.501307`, `zScaler = 4303.969727`, and `proj::recenter(183, 238)`.

### 2.2 Pixel-to-physics alignment workflow

Because the engine projects the ball through `proj::xform_to_2d()` and tests collisions against 3D world edges while drawing pre-rendered 2D bitmaps, visual sprites and collision shapes must be derived from the same coordinates.

Author geometry before artwork in this order:

1. **Define the camera and playfield geometry first** (outer walls, lanes, flipper pivots and reach vectors `800..802`, plunger lane, drain, bumpers, targets, ramps).
2. **Project a wireframe blueprint and depth pass** using the exact `proj::xform_to_2d()` and `proj::z_distance()` equations onto the target canvas (`600x416` at standard resolution, or `960x666` at high resolution).
3. **Author artwork directly against the blueprint** via one of three pipelines:
   - **3D render:** Model the table in Blender or similar using the camera intrinsics and extrinsics matching `camera_info`. Render both the RGBA color pass and the distance-to-camera depth pass, then quantize the depth pass with `(z_dist - zMin) * zScaler` into 16-bit z-maps. Render each animated component's states separately against a transparent background so sprites and z-maps match pixel for pixel.
   - **2D illustration over blueprint:** Paint the table background and component states on layers aligned to the projected wireframe, then generate z-maps programmatically from the playfield plane and ramp triangles (marking overhang regions with closer `z_u16` values).
   - **AI-generated / edited artwork over blueprint:** Use the projected blueprint as a structural guide for generating the table playfield and sidebar theme, then composite collision-aligned component sprites (flippers, bumpers, targets, lights, ball) and synthetic depth maps on top.

---

## 3. Artwork, Depth Maps, and Sidebar Layout

### 3.1 Canvas and resolution layout (`SpaceCadetPinball/fullscrn.cpp`)

`fullscrn::resolution_array` defines three virtual screen sizes:

| Index | Screen size | Virtual canvas (`vscreen`) | Mode |
|---:|---|---|---|
| 0 | 640x480 | 600x416 | Windows XP default and Full Tilt low |
| 1 | 800x600 | 752x520 | Full Tilt medium |
| 2 | 1024x768 | 960x666 | Full Tilt high |

The virtual canvas splits horizontally into two regions:

- **Playfield:** `x in [0, table->Width)`, drawn by the `table` group's sprite created in `TTableLayer` (`365x470` with `XPosition = 137, YPosition = 2` in `PINBALL.DAT`, clipped to the `600x416` virtual canvas). `table->XOffset` and `table->YOffset` are subtracted from every component sprite's `(XPosition, YPosition)` in `TPinballComponent` so playfield sprites align with `table`'s origin. Nudging shifts only `[0, table->Width)` (`render::PresentVScreen()`).
- **Fixed sidebar:** `x in [table->Width, vscreen.Width)`, drawn by blitting group `background` at `(backgroundBmp->XPosition, backgroundBmp->YPosition)` in `pb::init()` (`203x394` at `(386, 12)` in `PINBALL.DAT`). This area holds `score1` (`433, 197, 135x22`), `ballcount1`, `player_number1`, `info_text_box` (`405, 239, 165x44`), and `mission_text_box` (`405, 303, 165x88`).

### 3.2 Pixel format and transparency rules (`SpaceCadetPinball/gdrv.cpp`, `zdrv.cpp`)

- **In-memory format:** Every bitmap (`gdrv_bitmap8::BmpBufPtr1`) is stored as top-down 32-bit `ColorRgba` (`SDL_PIXELFORMAT_ARGB8888`).
- **Transparency key:** `zdrv::paint_flat()` and `gdrv::copy_bitmap_w_transparency()` test `(*srcPtr).Color != 0` on the full 32-bit word rather than checking alpha alone. Transparent pixels must have all 4 bytes set to `0` (`0x00000000`), and opaque pure-black pixels must have `Alpha = 0xFF` (`0xFF000000`).
- **Legacy `.DAT` palette constraint:** `gdrv::display_palette()` reserves indices `0` (transparent), `1..9` (Windows system colors), and `255` (white), leaving 236 palette entries (`10..245`) shared by the entire table. `.DAT` bitmaps are stored bottom-up and flipped vertically in `gdrv::ApplyPalette()`. A modern PNG loader skips `IndexedBmpPtr` and `ApplyPalette()` and loads 24-bit RGB plus alpha directly into `BmpBufPtr1`.
- **Z-maps (`zdrv.cpp`):** 16-bit unsigned depth buffers padded to a 4-pixel stride (`zdrv::pad()`). During `render::repaint()`, `zdrv::paint()` writes a sprite pixel whenever `*dstPtrZ >= *srcPtrZ`. During `render::paint_balls()`, `zdrv::paint_flat()` draws a ball pixel whenever `(*srcPtr).Color != 0 && *zPtr > ball->Depth`. Any sprite or overhang with `zMap` values smaller than the ball's `Depth` occludes the ball as it rolls underneath.

### 3.3 Complete asset checklist for a table

1. **Static sidebar & playfield:**
   - `background`: sidebar panel bitmap (`203x394` at `(386, 12)` in Space Cadet), blitted once to `vscreen` during `pb::init()`.
   - `table`: playfield bitmap (`365x470` in Space Cadet, clipped to `vscreen`) plus full-table 16-bit `ZMap` registered via `render::set_background_zmap()`.
2. **Ball (`TBall`):**
   - Group `ball` (or `ball0`/`ball1`/`ball2` in Full Tilt mode).
   - Float attribute `500`: ball radius `Offset` in world units (`0.3` in Space Cadet).
   - One or more visual states ordered by distance (7 states in Space Cadet, starting at `9x9` px), each with a bitmap and float attribute `501` (a 3D reference point whose `proj::z_distance()` sets the `VisualZArray` threshold for selecting that ball sprite size as the ball moves up/down the table).
3. **Flippers (`TFlipper`):**
   - Multi-frame sprite sequence (and optional per-frame z-maps) from resting angle (`BmpIndex = 0`) to fully raised (`ListBitmap->GetCount() - 1`).
   - Float attributes: `800` pivot `(x, y, z)`, `801` rest tip/direction vector, `802` raised tip/direction vector, `803` collision velocity multiplier, `804` extend duration (`BmpCoef1`), `805` retract duration (`BmpCoef2`).
4. **Plunger (`TPlunger`):**
   - Multi-frame compression sequence from released to fully pulled back.
5. **Interactive playfield sprites:**
   - `TBumper`: pairs of idle/lit sprites per upgrade level (`2 * level` and `2 * level + 1`), plus flash duration attribute `407`.
   - `TLight`: off/on sprites (or single lit sprite with `nullptr` for off).
   - `TPopupTarget`, `TSoloTarget`, `TFlagSpinner`, `TGate`, `TKickback`, `TBlocker`, `TRollover`, `TLightRollover`, `TWall`: per-state bitmaps and optional z-maps positioned via each bitmap's `(XPosition, YPosition)` relative to `(table->XOffset, table->YOffset)`.
6. **Sidebar displays (`score.cpp`, `TTextBox.cpp`):**
   - `score1`, `ballcount1`, `player_number1`: short array `[firstDigitGroupId, OffsetX, OffsetY, Width, Height]` referencing 10 consecutive digit bitmaps (`0`..`9`).
   - `info_text_box` and `mission_text_box`: attribute `1500` defining `[OffsetX, OffsetY, Width, Height]`.
   - Message font: either reuse the embedded `PB_MSGFT_bin` bitmap font (`score::load_msg_font_3DPB`) or supply `pbmsg_ft` ASCII glyph bitmaps `32..127` (`score::load_msg_font_FT`).
7. **Audio (`Sound.cpp`, `loader.cpp`, `midi.cpp`):**
   - Sound effect `.WAV` files referenced by type-`202` sound groups. Note `loader::sound_list[65]` currently caps a table at 64 distinct sound effects.
   - Background music: `.MID` file synthesized via TinySoundFont (`scripts/trim_sf2.py` trims `gm.sf2` automatically for Emscripten builds), or extend `midi.cpp` to play `.OGG`/`.MP3` via `SDL2_mixer`.

---

## 4. Collision Geometry and Component Types

### 4.1 Playfield bounds and spatial grid (`TTableLayer.cpp`, `TEdgeManager.cpp`)

`TTableLayer` reads group `table` and constructs the global `TEdgeManager`:

- Float attribute `600` on `table` defines the outer playfield boundary edges; the min/max X and Y of its first vertices size the fixed `10 x 15` spatial grid (`TEdgeManager`). All collision edges on the table must stay inside these bounds.
- Float attribute `305` sets `[GravityDirVectMult, GravityAngleX, GravityAngleY]` (defaults: `25.0`, `0.5`, `pi/2`).
- Float attribute `701` sets rolling drag `GraityMult` (default `0.2`).

### 4.2 Collision shapes (`TEdgeSegment::install_wall`)

Collision components load float attribute `600` (format `[600.0, shapeType, coords...]`). `TEdgeSegment::install_wall()` expands walls outward by `offset = table->CollisionCompOffset` (the ball radius) so runtime raycasts treat the ball as a point:

- **Circle (`shapeType == 1`):** `[cx, cy, radius]` -> installs one `TCircle` of radius `radius + offset`.
- **Single line (`shapeType == 2`):** `[x1, y1, x2, y2]` -> installs one `TLine` offset by `offset`.
- **Closed polygon (`shapeType == N + 1`, `N >= 2`):** `[x1, y1, x2, y2, ..., xN, yN]` -> installs `N` offset `TLine` edges plus `TCircle` corner caps of radius `offset * 1.001` at convex vertices so the ball does not catch on corners.

Every edge has a 32-bit `CollisionGroup` bitmask (short attribute `602`, default bit `0` = `1`). A ball collides only with edges where `(edge->CollisionGroup & ball->FieldFlag) != 0`. Ramps (`TRamp`, attributes `1300..1305`) switch `ball->FieldFlag` to a higher collision layer bit on entry and restore it on exit while updating `ball->CollisionOffset` to interpolate `ball->Position.Z` across triangular ramp planes (`ramp_plane_type`).

### 4.3 `table_objects` component IDs (`TPinballTable.cpp`)

Group `table_objects` holds short attribute `1025`, an array of `(objectType, groupIndex)` pairs:

| ID | Class | Purpose |
|---:|---|---|
| 1000, 1010 | `TWall` | Static collision wall / rebounder (with or without sprite) |
| 1001 | `TPlunger` | Spring ball launcher |
| 1002 | `TLight` | Indicator light (added to root `LightGroup`) |
| 1003 | `TFlipper` | Left flipper (`FlipperL`) |
| 1004 | `TFlipper` | Right flipper (`FlipperR`) |
| 1005 | `TBumper` | Pop bumper with kicker boost and upgrade states |
| 1006 | `TPopupTarget` | Drop/popup target |
| 1007 | `TDrain` | Bottom ball drain (`Drain`) |
| 1011 | `TBlocker` | Retractable center post / blocker |
| 1012, 1029 | `TKickout` | Kickout hole (`1012` with top-circle capture, `1029` simple) |
| 1013 | `TGate` | One-way / toggleable gate |
| 1014 | `TKickback` | Outlane kickback plunger |
| 1015 | `TRollover` | Lane rollover switch |
| 1016 | `TOneway` | One-way collision boundary |
| 1017 | `TSink` | Capture sink / wormhole |
| 1018 | `TFlagSpinner` | Spinning flag target |
| 1019 | `TSoloTarget` | Standup target |
| 1020 | `TLightRollover` | Illuminated rollover switch |
| 1021 | `TRamp` | Elevated multi-plane ramp with layer switching |
| 1022 | `THole` | Gravity capture hole |
| 1023 | `TDemo` | Attract-mode AI controller |
| 1024 | `TTripwire` | Invisible trigger line |
| 1026 | `TLightGroup` | Grouped light sequences and animations |
| 1028 | `TComponentGroup` | Grouped components (e.g. bumper bank upgrades) |
| 1030 | `TLightBargraph` | Multi-segment light meter (e.g. fuel gauge) |
| 1031 | `TSound` | Triggerable sound effect component |
| 1032 | `TTimer` | Reusable named timer component |
| 1033 | `TTextBox` | Text display box (`info_text_box`, `mission_text_box`) |

Visual states (`ShortValue == 200` for object root, `201` for extra states, count in `ShortArray` key `100`) attach physics via `ShortArray` keys `300` (material group: smoothness, elasticity, soft sound `304`), `400` (kicker group: threshold `401`, boost `402`, throw multiplier/vector/angle `403..405`, hard sound `406`), `602` (collision group bit), and `1100`/`1101` (component sounds).

---

## 5. Two Ways to Load Custom Tables

### Path A: Pack a legacy `.DAT` binary

Write an offline tool to emit a `PARTOUT(4.0)RESOURCE` file following `Doc/.dat file format.txt`.

- **Pros:** Requires no changes to `partman.cpp` or `loader.cpp`.
- **Cons:** Hard 236-color shared palette limit, bottom-up DIB packing, opaque numeric group indices (`state_id` requires states to occupy contiguous group indices `groupIndex + offset`), and painful iteration when editing art or geometry.

### Path B: Add a JSON + PNG + 16-bit Z-map loader (recommended)

`partman::load_records()` produces an in-memory `DatFile` containing `std::vector<GroupData*>`. Every `GroupData` already stores decoded 32-bit `ColorRgba` bitmaps (`gdrv_bitmap8::BmpBufPtr1`) and 16-bit `zmap_header_type` buffers. Nothing in `render.cpp`, `zdrv.cpp`, or `loader.cpp` cares whether `DatFile` was populated from a `.DAT` file or from JSON and PNGs.

Required code changes for Path B:

1. **Add a JSON + PNG loader (`SpaceCadetPinball/table_loader.cpp`):**
   - Bundle single-header `stb_image.h` (supports 8-bit RGBA PNG and 16-bit grayscale PNG natively) and a minimal JSON parser (`nlohmann/json` or `jsmn`).
   - Load a table directory layout, for example:
     ```text
     tables/<table_id>/
       table.json          # metadata, camera_info, gravity, materials, kickers, components, sidebar rects, rules
       art/
         background.png    # RGBA sidebar panel (203x394 at 640x480)
         table.png         # RGBA playfield (365x470 at 640x480)
         table_zmap.png    # 16-bit grayscale depth map
         ball_0.png ...    # ball sprites
         flipper_l_0.png ...
         ...
       sounds/
         bumper.wav ...
       music/
         theme.mid
     ```
   - Construct `DatFile` and `GroupData` records in memory with the same `FieldTypes` entries (`ShortValue`, `ShortArray`, `FloatArray`, `GroupName`, `String`, `Bitmap8bit`, `Bitmap16bit`) that `loader.cpp` already queries.
   - For each PNG sprite, allocate `gdrv_bitmap8` (`BitmapType = BitmapTypes::RawBitmap`, `IndexedBmpPtr = nullptr`, `BmpBufPtr1` filled directly in `ColorRgba`, forcing transparent pixels to `0x00000000` and opaque pixels to `alpha = 0xFF`).
   - Guard `gdrv::display_palette()` (`SpaceCadetPinball/gdrv.cpp`) so bitmaps with `IndexedBmpPtr == nullptr` skip `gdrv::ApplyPalette()` (preserving full 24-bit RGBA color).
   - For each 16-bit grayscale PNG z-map, allocate `zmap_header_type` via `zdrv::create_zmap()` and copy row-by-row into `ZPtr1`.
2. **Route `pb::init()` (`SpaceCadetPinball/pb.cpp`):**
   - If the selected table path ends with `.json` (or is a directory containing `table.json`), call `table_loader::load_json()` instead of `partman::load_records()` and skip `gdrv::display_palette()`.
   - Allow `loader::sound_list` to grow dynamically (`std::vector<soundListStruct>`) instead of capping at 64 sounds.
   - Load `score1`/`ballcount1`/`player_number1` dimensions and digit bitmaps from the same `DatFile`, and allow custom text strings per table instead of hardcoding `rc_strings` in `pinball.cpp`.

---

## 6. Decoupling Table Rules (`SpaceCadetPinball/control.cpp`)

`control.cpp` (4,345 lines) is completely specific to Space Cadet:

- `control::make_links(TPinballTable*)` looks up 88 score components (`a_bump1`, `a_flip1`, `s_trip1`, etc.) and 142 auxiliary components (`lite1`, `wormhole`, `fuel_bargraph`, etc.) by exact name.
- Every `TPinballComponent` calls `control::handler(int code, TPinballComponent* cmp)` when triggered (flipper press, bumper hit, rollover, sink capture, drain, plunger release, timer expiry).
- Mission text, rank names, and banner messages pull fixed numeric IDs from `rc_strings` in `pinball.cpp`.

To support multiple tables without breaking Space Cadet:

1. **Extract a `TableController` interface (`SpaceCadetPinball/TableController.h`):**
   ```cpp
   class TableController {
   public:
       virtual ~TableController() = default;
       virtual void make_links(TPinballTable* table) = 0;
       virtual void clear_links() = 0;
       virtual void handler(int code, TPinballComponent* cmp) = 0;
       virtual void on_key(int key) {}
       virtual const char* get_string(uint32_t id) const;
   };
   ```
   Move Space Cadet's existing `control::*` logic into `SpaceCadetController` and dispatch `control::handler()` through the active `TableController*`.

2. **Choose a rule authoring model for new tables:**
   - **Per-table C++ controller:** Subclass `TableController` for each custom table. Best for complex multi-stage missions, custom light shows, and special toys.
   - **Data-driven `JsonTableController`:** Define rules directly in `table.json` using simple declarative primitives:
     - Component score arrays and multiplier hooks (`on_hit`: add points, play sound, flash light, increment counter).
     - Light/target banks (`on_bank_complete`: light extra ball / multiplier / jackpot, reset bank, display banner text).
     - Sink/kickout routing (hold duration, kick direction, wormhole teleport destinations).
     - Lane rollover cycling (shift lit lane lights left/right when flippers are pressed).
     - Table-local string dictionary for `info_text_box` and `mission_text_box`.

   Both models coexist cleanly behind `TableController`.

---

## 7. Table Selection, Audio, and Web Packaging

- **Table switcher (`SpaceCadetPinball/winmain.cpp`, `options.cpp`):** Add a `Game -> Select Table` submenu (note `Menu1::Select_Table = 405` is already defined in `options.h`) that enumerates discovered tables (Space Cadet `.DAT` plus any `tables/<id>/table.json`), updates the active table path, and triggers a clean `pb::uninit()` / `pb::init()` reload (or `winmain::Restart()`).
- **Web reload note:** On Emscripten, `emscripten_set_main_loop_arg(..., 0, 1)` unwinds out of `WinMain`, so `SpaceCadetPinball.cpp`'s `while (winmain::RestartRequested())` loop does not run in the browser. Switching tables on the web requires reloading the table in place inside the main loop (tearing down `TPinballTable`, `loader`, `render`, and `midi`, then re-initializing them) rather than relying on `winmain::Restart()`.
- **Music (`SpaceCadetPinball/midi.cpp`, `CMakeLists.txt`):**
  - If a custom table uses `.MID` music, placing it under `game_resources/` or `tables/<id>/music/` lets `scripts/trim_sf2.py` automatically include its required General MIDI presets in the preloaded `/gm.sf2`.
  - For recorded audio tracks (`.OGG`/`.MP3`), enable SDL2_mixer codec flags (`-s SDL2_MIXER_FORMATS='["ogg"]'`) and fall back to `Mix_LoadMUS` / `Mix_PlayMusic` when the table's music file is not `.MID`/`.MDS`.
- **On-demand web asset loading:** Preloading multiple full tables into one monolithic `SpaceCadetPinball.data` increases initial download size. For a multi-table web build, fetch each custom table's manifest and PNG/audio assets asynchronously (via `emscripten_async_wget` or JS `fetch` into MEMFS) only when the player selects that table.

---

## 8. Recommended Implementation Roadmap

1. **Extract `TableController`** and wrap existing `control.cpp` in `SpaceCadetController` with zero behavioral change to Space Cadet.
2. **Implement `table_loader.cpp`** (JSON + `stb_image` RGBA/16-bit PNG -> `DatFile`) and the `IndexedBmpPtr == nullptr` bypass in `gdrv::display_palette()`.
3. **Add in-place table reload** (`pb::reload_table`) and the `Select Table` menu item so switching tables works on both desktop and Emscripten.
4. **Build a minimal test table first** (`tables/sandbox/`): flat playfield, outer boundary walls, left/right flippers, plunger, drain, 3 bumpers, 1 target bank, and a minimal `JsonTableController` with placeholder blueprint art. Verify ball physics, flipper reach, drain, scoring, and nudge.
5. **Write a small blueprint-and-zmap generator script** (`scripts/project_table.py`) that reads `table.json`, runs the exact `proj::xform_to_2d()` and `proj::z_distance()` math, and outputs:
   - a high-contrast collision wireframe PNG for art creation/verification, and
   - an initial 16-bit playfield + ramp z-map PNG.
6. **Produce final artwork and audio** aligned to the generated blueprint, tune materials/kickers/ramp planes, and verify with the engine's built-in diagnostics:
   - Debug `Sprite Viewer` (`Help -> Sprite Viewer` in Debug builds) to inspect loaded bitmaps and z-maps.
   - Cheat mode (`hidden test`) for `b` (spawn ball), left-click mouse ball drag (inspecting collision edges and ramp transitions), `F10`/`F1` (frame stepping), and `y` (live UPS/FPS readout).
