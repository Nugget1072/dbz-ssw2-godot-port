# CLAUDE.md — DBZ Supersonic Warriors 2 → Godot port (read this first, every session)

**What this is.** A faithful port of *Dragon Ball Z: Supersonic Warriors 2* (Nintendo DS, the user's European dump,
code ADBP) to **Godot 4.7.2**: the ARM9 program (3,316 functions) and the ARM7 sound driver were decompiled with Ghidra
and machine-translated to GDScript (the reference), and from that to C++ (part 46: what the game runs), on an emulated
DS (hardware at register level); Godot draws the screens from emulated VRAM/registers. Complete and playable; current
work: polish, exactness, QoL (single-screen next).

## Rules (from the user — do not break)
1. Work only inside this folder (`SupersonicMain`). Anything that must happen elsewhere is written down in
   `docs/WORK_OUTSIDE_FOLDER.txt`.
2. Use only the user's own dump (`finished/*.nds`; the user removed `baseroms/` and `100Save/` in part 21); never
   modify it; never download ROMs, BIOS or keys.
3. **Nothing from the ROM ships with the game or goes into git**: no ROM, no extracted/converted assets. The exported
   exe looks for the player's ROM in its own folder (any file name; validated by header CRC + code MD5,
   `scripts/core/assets.gd`). The only data built into the exe is the 100% save (player progress,
   `GodotGame/new-game-project/data/save100.sav`).
4. Accuracy is checked against the original, preferably frame-exact against melonDS (`docs/TESTING.md`). Look at the
   images before claiming anything is fixed. Fix root causes, not symptoms.
5. `scripts/gen/ds_game.gd` and `ds_game7.gd` are GENERATED — never hand-edit; fix the translator
   (`decomp/tools/ghidra2gd.py`, `decomp/tools/transpile/`), the Ghidra script or the runtime (`scripts/core/`).
6. HLE only at the CPU/ARM7 boundary (`decomp/tools/transpile/hle_list.py`). Native code (C++ in `native/src`) may run
   any translated function or runtime path if it is **game-observable exact**: every whole-machine state hash (RAM,
   I/O, VRAM, palette, OAM, ARM7 WRAM, sound registers, 3D command log, audio) identical to the GDScript reference
   (`hashcheck`, `difflong`); what is outside that state (renderer caches, timing, debug counters) is listed in
   DATA_NOTES "Part 46 findings". The GDScript path stays as the fallback / reference (`cpp=0`, per-path flags).
   The C++ game is generated from `scripts/gen/*.gd` by `decomp/tools/gd2cpp.py` (never hand-edit `native/src/gen*`).
7. The GDScript and C++ versions of the 3D geometry engine (`scripts/render/ds_gx.gd`, `native/src/ds_gx_native.cpp`)
   must stay output-identical (`tools/cmp_gx.gd`).
8. After translator/runtime changes rerun `hashcheck` (+ the lockstep tests for the GDScript build); after renderer
   changes rerun the capture checks.
9. Every decoded fact goes into `decomp/DATA_NOTES.md` with confidence H/M/L and its ARM9 address.
10. Before each user task: rewrite the user's prompt into a more detailed brief, send it, then work from it.
    Keep `HANDOFF.md` (the status doc) and this file current when done; deliver the build to `finished/`.

## Folder map
| Path | What |
|---|---|
| `finished/` | exported game: `DBZ_SSW2_Port.exe` + `libdsnative.windows.x86_64.dll` + README.txt / BUGFIXES.txt / BOSS_CHARACTERS.txt / LICENSE.txt / THIRD_PARTY_NOTICES.txt (+ the user's ROM, never distributed) |
| `GodotGame/new-game-project/` | the Godot project (below); `data/save100.sav` = the completed save built into the exe |
| `decomp/tools/` | ROM extraction, converters, Ghidra script, translator (`ghidra2gd.py`, `transpile/`), lockstep compare |
| `decomp/DATA_NOTES.md` (+ `DATA_NOTES_INDEX.md`), `decomp/notes/` | knowledge base (never read DATA_NOTES whole: use the index + grep) |
| `decomp/extract/` | generated: extracted ROM files + translation work dir (git-ignored) |
| `tools/` | Windows: Godot 4.7.2, Python 3.14.8, melonDS 1.1 (+ config), build toolchain (llvm-mingw, CMake, Ninja, godot-cpp), Ghidra + JDK. `test/` = `ssw2.py` the test harness (+ `pngio.py`, `lan_cmp.py`, `showcase.py`), `melonds-headless/` frame-exact melonDS 1.1 core (Windows DLL), `windows/` GPU capture + pace tests + `lan_pair.ps1` (two-instance LAN check) |
| `local/` | git-ignored: test runs (`runs/`), baselines (`baselines/<tag>/`), menu-preview background `prevbg.png`, `release/` (release zip + showcase clips: game footage, never in git) |
| `.claude/` | Claude Code: `settings.json` (permissions; generated files protected), `commands/` (/brief /offcheck /deliver /handoff), `agents/ssw2-helper.md` |
| `reference/` | melonDS reference shots; `reference/states/` savestates (git-ignored, ROM-derived) |
| `docs/` | see "Where to read next"; `PLAYER_README.txt` / `BUGFIXES.txt` / `BOSS_CHARACTERS.txt` = sources of the finished/ texts |

Godot project: `scripts/gen/` translated game · `scripts/core/` DS runtime · `scripts/render/` 2D engines
(`ds_display.gd`), 3D (`ds_gx.gd`, `ds_render3d.gd`, `shaders/ds_poly.gdshader`), `ds_presenter.gd` ·
`scripts/game/game_ds.gd` main scene (pacing, input, save, flags) · `scripts/qol/` port additions · `native/` C++
GDExtension → `bin/`: the translated game (`src/gen/`, `src/gen7/`, generated) + its runtime (`ds_game_cpp.cpp`: I/O,
scanline loop, timers, IRQs, DMA, VRAM bus, card, OS reschedule; `ds_game7_cpp.cpp`), geometry, mixer, SDK memory
functions, FS lookup, sampler · `scripts/gen/ds_game_native.gd` / `ds_game7_native.gd` (generated stubs: GDScript ->
C++) · `scripts/core/ds_game_fast.gd` (DSGameFast: fast paths, `cpp_start`) · `tools/*.gd` debug tools ·
`assets_qol/` the user's art. `scripts/pilot/` = the Pilot autoload (scripted test input, `pilot=`). The pre-translation hand-built scenes
(`scenes/battle/`, `scripts/{battle,ui,audio}/`) were removed in part 44 (git history has them).

## Run, test, deliver (Claude Code on the user's Windows PC, from part 35 on — details `docs/CLAUDE_CODE.md`)
- `py` = `tools\Python3.14.8\python.exe` (the Windows `py` launcher runs a system Python instead). `git` is not on
  PATH on the user's PC: use GitHub Desktop's `%LOCALAPPDATA%\GitHubDesktop\app-<ver>\resources\app\git\cmd\git.exe`
  (`docs/CLAUDE_CODE.md` setup). The repo is also a PRIVATE GitHub repository (Nugget1072/dbz-ssw2-godot-port,
  part 37): command-line git has no GitHub login, so push / fetch with GitHub Desktop; nothing ROM-derived may ever
  be committed (`.gitignore`; audit in HANDOFF part 37). One harness for routine work: `py tools\test\ssw2.py env | parse FILE |
  import | run NAME --battle --every N --from F --to T --inputs ... FLAGS | offcheck | baseline | pngdiff A B | export |
  clip RUN --from F --to T --out X.mp4` (output in `local/`, git-ignored; `clip` = MP4 of an every-frame capture, needs
  ffmpeg via `FFMPEG=`; `tools/test/showcase.py` re-records the release clips, TESTING 35). Slash commands: `/brief`, `/offcheck`, `/deliver`, `/handoff`; helper agent
  brief: `.claude/agents/ssw2-helper.md`.
- Play / edit: `tools\Godot_v4.7.2-stable_win64.exe\Godot_v4.7.2-stable_win64.exe --path GodotGame\new-game-project`
  (ROM from `finished/`). ROM tools: `py decomp\tools\build_all.py` (→ decomp/extract).
- Flags go after `--` (`Game.args`): full list `docs/DEBUG_FLAGS.md`. Keys: arrows, X = A, Z = B, S = X, C = Y, A = L,
  D = R, Enter = Start, Backspace = Select, mouse = touch (lower screen), F3 FPS, F11 fullscreen (remappable: CONTROLS).
- Tests: `docs/TESTING.md`. **Off-identity after every change**: `py tools\test\ssw2.py offcheck` must PASS
  (battle 21/21 PNGs + 1382 `CHT f` lines, intro 221/221). **State hashes after every runtime / native change**:
  `py tools\test\ssw2.py hashcheck` must PASS (12 scenarios, 4,155 checkpoints since part 48; `cppsweep` = every addition alone, C++ vs GDScript); `difflong` (C++ vs GDScript, 50,000 frames per
  scenario) after translator / gd2cpp changes. Speed: `ssw2.py bench NAME --runs 3 [--mask F0000]` (TESTING 37). PNG baselines are per machine: the first session records
  the PC's own (`baseline`, on the delivered state, before any change); CHT lines are machine-independent.
- **Delivery**: `py tools\test\ssw2.py export` (= `--export-release "Windows Desktop"` → `finished/DBZ_SSW2_Port.exe`,
  copies `docs/PLAYER_README.txt` → `finished/README.txt`, `docs/BUGFIXES.txt` → `finished/BUGFIXES.txt`, `LICENSE` →
  `LICENSE.txt`, `docs/THIRD_PARTY_NOTICES.txt`; export
  templates 4.7.2 needed; close running games first). `docs/BOSS_CHARACTERS.txt` → `finished/` only if changed.
  Never rebuild the native library (`native/build.sh`) while a game runs. The export carries
  shells of `scripts/gen/ds_game*.gd` (start-up 1.8 s / 0.27 GB instead of 8.9 s / 1.96 GB) and restores the full files;
  after it `git status` must show no change in `scripts/gen/`. Then commit (git: check `git status` shows nothing
  ROM-derived).
- All testing runs on Windows (part 49): melonDS 1.1 reference = `tools/melonds-headless/melonds_headless.dll` (its
  `build.sh`), `ssw2.py melon | match | stagecmp | barcheck | lockstep` (TESTING 1-4). The Linux test scripts are retired.

## Gotchas
- Part 46 C++ backend: after a change to `scripts/gen/*.gd`, `scripts/core/ds_game_fast.gd`'s fast paths or a NEW QoL
  override of a translated function (`f_0xxxxxxx` in `qol_game.gd`), regenerate with `decomp/tools/gd2cpp.py`
  (commands: `docs/CLAUDE_CODE.md`) and rebuild the DLL, or the C++ side never calls the override (HOOKED list).
  Windows DLL: Git Bash `cd GodotGame/new-game-project/native && OUT=<dir> bash build.sh`, copy into `bin/` with no game
  running. The Linux .so is still the part-45 one (Linux runs the GDScript build until it is rebuilt on Linux).
- An override that only calls `super` while its feature is idle can be gated (`_hook_set(name, live)`, part 46): the
  C++ side then skips the GDScript round trip. Set the gate wherever the feature's state changes.
- Godot `--script` tools run before autoloads exist in `_init`; do the work in `_process` (see `parsecheck.gd`).
  Scripts that use classes referring to the `Game` autoload (QoL classes) do not even compile under `--script`: run
  them as a scene (`tools/qol_preview.tscn`).
- Parse-check: `godot --headless --path GodotGame/new-game-project --script res://parsecheck.gd -- res://a.gd ...`.
- Parts 1-34 were tested in a cloud sandbox without GPU (Mesa llvmpipe); now runs use the PC's GPU, so pictures can
  differ slightly from the llvmpipe baselines (record the PC's own; GPU-only bugs: docs/TESTING.md 5).
- Exported builds resolve relative paths against the exe folder; settings.cfg / .sav / perflog.txt live next to the exe.
- Player files (save, settings.cfg, records) go through `PortFiles` (scripts/core/port_files.gd, part 48): atomic
  writes, a damaged file kept as .bak, `user://fallback_NAME` only when the exe folder is not writable. Editor / test
  runs have their own user folder `%APPDATA%\DBZSSW2Port-dev` (project.godot `custom_user_dir_name.editor`); the exe
  keeps `DBZSSW2Port`. A new `class_name` needs `godot --headless --path GodotGame/new-game-project --import` before
  runs, or every script using it fails with "Identifier not declared".
- Part 48: QoL effects emit GX commands as one packed display-list entry (`gx_cmds.append([-1, 0, n, words])`, see
  QoLGame `_fx_box`), never one `io_write` per register; hot idle overrides are gated per frame in QoLGame `_gates()`
  (a new feature that switches one of them on must be in its condition or the C++ build skips it: `cppsweep` shows it).
- Game speed must be 59.83 frames/s on every PC (fixed-timestep accumulator in `game_ds.gd` `_process`; never clamp it
  below zero). Check: `--headless -- pacelog fakehz=N maxfps=N quit_at=1300` (TESTING 8) / `tools/windows/pace_test.bat`.
- QoL code never edits generated code: override in `QoLGame`, off = `super` only; call game code from the main thread
  only via `QoLController.on_game_thread`.
- `lanbattle=1` test runs need `lanteams=… lanbstage=HEX` (else a correct DESYNC at L277) and a fresh `qolcfg=` each.
- Keep at most 2 game instances running at once (memory); kill only the processes you started.
- Running `ssw2.py` inside a PowerShell `Start-Job`: QUOTE comma lists (`"cheats=a,b"`); unquoted, everything after the
  first comma is lost (part 41: looked like non-determinism; parallel runs are deterministic).
- Member initialisers of the main scene's nodes (GameDS) run before `Game` parsed the command line: `Game.args` /
  `Game.flag()` there always see nothing. Read flags in `_ready` (part 47: `lanhold` was ignored that way).
- On Windows `Game._exit_tree` (the last script callback) ends the process after GameDS saved and stopped the machine
  (Godot's own teardown with the game threads parked crashed ~1 run in 8, part 47). Anything that must reach disk at
  exit: write + flush it in an `_exit_tree` of the main scene's nodes (they run before Game's) or flush as you go.
- Translator changes: run `py decomp\tools\transpile\tests\test_translator.py` first; regenerate from the work dirs
  that reproduce the shipped files (`local/regen2/work`, ARM7 `local/regen7/work` as the current folder;
  `decomp/notes/transpiler.md` part 47), then gd2cpp, DLL, hashcheck (C++ and `cpp=0`), difflong.
- A QoLGame override of a scene function (`f_02013064` etc.) that skips the game must return non-zero: 0 ends
  NitroMain's scene loop = soft reset to the title (part 43). `ssw2.py run --inputs ""` breaks the inputs parse: give
  a dummy input (`"100:Right:1"`).

## Where to read next
| Need | Read |
|---|---|
| State, open issues, next steps | `HANDOFF.md` (history: `docs/HISTORY.md`) |
| Claude Code setup, harness, baselines, philosophy | `docs/CLAUDE_CODE.md` |
| Which file / class / function implements a QoL feature | `docs/QOL_ARCHITECTURE.md` |
| Debug / test flags | `docs/DEBUG_FLAGS.md` |
| How to verify anything (procedures, baselines) | `docs/TESTING.md` |
| Toolchain setup, export, performance / Proton analysis | `docs/TOOLING.md` |
| Translator, runtime, lockstep | `decomp/notes/transpiler.md` |
| A decoded fact / RAM address | `decomp/DATA_NOTES_INDEX.md` → grep / read that section of `decomp/DATA_NOTES.md` |
| Local MP / LAN design + facts | `docs/MULTIPLAYER_DESIGN.md`, `docs/LAN_DESIGN.md` (read their top summary first) |
| All-Star mode (parts 34-35), Endless mode (part 38) | `docs/ALLSTAR_DESIGN.md` (2a = status + QoLAllStar API, 7 = ENDLESS) |
| Player-facing texts | `docs/PLAYER_README.txt`, `docs/BUGFIXES.txt`, `docs/BOSS_CHARACTERS.txt` |
| Original task | `docs/archive/PROJECT_BRIEF.md` (historical: paths there predate part 21) |
