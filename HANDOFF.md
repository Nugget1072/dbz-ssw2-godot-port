# HANDOFF — state of the port

_Last updated: 2026-12-14 (part 49 — all testing on Windows: melonDS reference core as a Windows DLL, Linux test scripts retired, build paths scrubbed from the DLLs and the unpushed history, local/ cleaned; part 48 — audit round 3: X-01 C++ stage-scroll exactness fix, 12-scenario hash net + cppsweep, safe player files, window sizes, cheat / LAN fixes, effects as display lists, PERFORMANCE retired; part 47 — audit leftovers: translator fixes + unit tests, LAN robustness, clean exit, renderer; part 46 — performance audit: the game runs as C++, start-up 1.8 s; part 45 — HITBOXES setting; part 44 — release clean-up, README / release notes, showcase clips; part 43 — gamemodes BOSS RUSH and TOURNAMENT; part 42 — POWERS before CHALLENGES, slower Dragon Balls, cheats NONDIRECTIONAL, Z-VANISH, BODY CHANGE, cheat-mix bug hunt in local MP + LAN; part 41 — cheats VAMPIRE, TIME SKIP, DRAGON BALL HUNT, new cheat page POWERS, marker / bomb sizes fixed; part 40 — RANDOMIZER ultimates fixed, FLIGHTLESS jump, SMASH KNOCKBACK off camera, cheats HOT POTATO + RICOCHET KI; part 39 ULTRA INSTINCT etc.; part 38 ENDLESS; parts 36-37 were the first Claude Code
sessions on the user's PC; part 35 was the last Cowork part: `docs/CLAUDE_CODE.md`)._ Start with `CLAUDE.md` (rules, map, commands).
Per-part history: `docs/HISTORY.md`.

## Current state
The whole game runs from the user's ROM: power-on → intro → title → every menu → all modes (Story 14/14 maps,
Z-Battle series, Maximum, Free Battle, Practice, Data File, Options, VS host screen) → battles on every stage, with the
original sound driver. The user plays it on Windows (RTX 4070 laptop) from `finished/` ("almost perfect visually and
plays very well") and on a Steam Deck under Proton. The exported folder is portable and contains no game data (the exe
finds the player's ROM in its own folder under any name). On top: the QoL layer behind Mode Select's centre (PORT) tile —
13 menu pages (settings 1-3, BIG CHANGES = MULTIPLAYER + NEW GAMEMODES (PERFORMANCE retired in part 48), cheats 5-10, WEIRD STUFF 11-13),
LOCAL MULTIPLAYER (parts 27-29), LAN MULTIPLAYER (parts 30-32, lockstep), PERFORMANCE MODE (part 32), NEW GAMEMODES
ALL-STAR (parts 34-35), ENDLESS (part 38), BOSS RUSH and TOURNAMENT (part 43). Map of all of it:
`docs/QOL_ARCHITECTURE.md`.

## How it works (details: decomp/notes/transpiler.md, decomp/DATA_NOTES.md via DATA_NOTES_INDEX.md)
ARM9 program (3,316 functions incl. NitroSDK) → Ghidra decompiler output → `ghidra2gd.py` → GDScript class `DSGame`
(`scripts/gen/ds_game.gd`, the reference) → `gd2cpp.py` → C++ (`native/src/gen/`, part 46: what runs; GDScript with
`cpp=0` or without the native library), running on `DSCoreBase` (flat memory, IO, synthetic stack growing upward, fast paths) +
`DSHardware` (VRAM banks, DMA, IPC/FIFO, card, IRQs, DIV/SQRT, timers) + `DSMachine` (scanline model, DS threads as
Godot threads with a baton). The ARM7 sound driver is translated the same way (`ds_game7.gd`) on register-level sound
hardware (`ds_sound.gd`). Drawing: `ds_display.gd` (both 2D engines in shaders, DS blending/brightness, 6-bit colour),
`ds_gx.gd` (geometry engine: matrices, lighting, clipping, culling, DS coverage) → `ds_render3d.gd` +
`shaders/ds_poly.gdshader` (textures decoded from emulated VRAM). QoL: `QoLGame extends DSGame` overrides translated
functions (off = `super`), `QoLController` + `QoLMenu` etc. (`docs/QOL_ARCHITECTURE.md`).

## Verified (with proof — methods in docs/TESTING.md; parts 11-16 evidence in docs/HISTORY.md)
| Area | Proof |
|---|---|
| Battle logic frame-exact | lockstep from a battle snapshot: RAM identical except known sound-stream bytes (re-run on Windows in part 49) |
| Boot → intro → title | 163/221 sampled frames pixel-identical with melonDS, rest within a few hundred px (3D edge rules) |
| Menus, Story, Z-Battle, Maximum, Free Battle | side-by-side captures vs melonDS; scripted input runs to battle |
| Stages | `stagecmp.sh` per stage (Korin median 26.4 k px, mostly fighter animation phase) |
| Scrolling menu bars | `barcheck.py`: 0 misplaced pixels over 122 frames on llvmpipe and on the user's RTX 4070 |
| Sound | intro music correlates 0.96–0.99 with the game's stream data; SFX envelopes frame-exact |
| Portable build | empty folder + ROM under another name boots and saves; no ROM → on-screen message; US ROM rejected |
| Windows build on the user's PC | boots, plays, keyboard + mouse touch, F11 fullscreen |
| Game speed on any PC | `pace_test.bat` on the user's 165 Hz laptop: 59.7–60.2 game frames/s at default, V-Sync off uncapped (700–3,000 fps), simulated 60/144/240 Hz; headless 30–240 Hz all ≈59.8 |
| QoL off-identity (every part) | all features off: intro 221/221 identical, off23/btn battle 21/21 PNGs + 1382 `CHT f` lines identical, headless pacing 59.8 (TESTING 18-26) |
| QoL features (parts 11-29) | per-part scripts + captures, TESTING sections 9-24 |
| LAN (parts 30-32) | two instances (also Windows exe under Wine ↔ Linux export): battle-start sync bit-identical across different histories / RTC / zoom, `lanhash` identical, disconnect / rejoin matrix, 10 000-frame battle (TESTING 25, LAN_DESIGN 9) |
| PERFORMANCE MODE (part 32) | captures + real-time `CHT f` lines identical on / off; LAN hashes identical with it on one side; Deck-like load 38.9 → 43.5 fps (TOOLING part 32) |

## Known differences / open issues
- Sound capture unit not emulated; mixing without interpolation (melonDS default too).
- No lag frames (the original drops frames while loading); timers are not cycle-accurate; random-looking effects
  seeded from timers (TV-noise intro scene) differ.
- 3D: the DS interpolates attributes per span, the GPU per triangle → a few texels differ on scaled/rotated quads;
  translucent-over-translucent blending and DS edge rules for diagonal edges (≈1–2 k px/frame in the intro's
  scaled-portrait scene).
- Screen changes that load ~200 files hitched (90–210 ms on the cloud VM; 250-690 ms game-thread spikes in the Deck
  perflog); part 46: 12-14 ms on the four-E-core proxy (card, FS, DMA and VRAM paths in C++), not re-measured on a Deck.
- Smooth motion (FPS > 60) moves things between their DS positions; animation frames, fades and palette effects
  still change at the game's 60 per second, and in-between frames show the last game frame ~½–1 frame late.
- The original's wireless VS needs a second DS: only its host screen is reachable (the port's LAN mode replaces it).
- Card DMA vs VBlank (part 24 analysis): a DMA card read during a mid-battle swap hangs the battle VBlank uploads, as
  it would on a DS (repeat DMA3 stays armed until the card IRQ, which the VBlank wait blocks); not a port timing bug.
  The shuffle cheats skip those uploads while they load (keep `_shuf_loading` / `_stg_busy`); repro `noloadskip dmaread`.
- RTC uses the host clock (frozen in captures); touch uses the firmware calibration.
- Local MP: Shenron freeze ops only freeze the global-slot assist; game result screens skipped between rounds; two real
  gamepads untested. LAN: not yet tested on two real PCs / Wi-Fi / Steam Deck; the user's pause lag not reproduced.
- `perfhalf` (30-fps cadence) built but off by default (gave fewer fps, docs/TOOLING.md part 32).
- Seen, not fixed: a huge Z-Battle course score with many cheats (game formula; cheat scores are never ranked).

## Next steps (in order)
0. Parts 46-47 (performance audit + its leftovers) are done: user test of the new build (fights, scene changes,
   start-up, closing the game, a LAN session, Steam Deck under Proton with `perflog`). Only for a native Linux build or
   Linux speed tests: rebuild the Linux .so on Linux (`native/build.sh`: still the part-45 one, so Linux runs the
   GDScript build).
1. User feedback on the part-32 build: PERFORMANCE MODE on the Deck (ask for `perflog.txt` from a battle); LAN on two
   real PCs / Wi-Fi / Deck (`-- lanpace pingdbg` for the pause lag). Still unconfirmed from earlier builds: weird
   effects through the presenter on their GPU, FPS at MAX, zoom in real play, a real gamepad in CONTROLS, shuffle hitch,
   auto pause, taskbar icon.
2. QoL: single-screen layout (flag `single_screen` exists in `DSDisplay`; needs touch remapping + a toggle key).
3. (Part 46 did the screen-change hitches and the scanline loop in C++.) Rebuilding the native library breaks running
   games — only when no game runs.
4. Z-Battle course end / Maximum end / Dragon Balls screens: play through (or `poke=` the progress) and compare
   with melonDS.
5. 3D exactness: per-span attribute interpolation (pass the polygon's vertices/planes to the shader).
6. TOURNAMENT for 2 players (local MP / LAN) when the user asks (ALLSTAR_DESIGN 9 "Not yet"). All four Gamemode slots
   are used (part 43); a 5th mode would need a scrolling / paged Gamemode menu.

## All-Star (parts 34-35) — DONE
NEW GAMEMODES setting, GAMEMODE tile, 4-slot Gamemode menu ("GAMEMODE SELECT"), All-Star team select + routing,
26-enemy run in story order (qol_allstar*.gd; QoLGame sections ALLSTAR MENU / BATTLE / STAGE / RECORDS), no CPU tag /
Team Arts, MM:SS clock + n/26, three hearts, music rotation, records file. Part 35: life bars repainted from HP for
members healed / revived on the bench and for every incoming enemy (`_asb_bar_paint`, override `f_0201cbbc`;
DATA_NOTES "part 35 findings (All-Star life bars)"); records page redesigned as the game's results screen
(QoLAllStarRecords, all lettering cut from the game's own art at runtime; preview `tools/qol_preview.tscn -- asrec`);
space sky = procedural DS-style gradient + Milky Way + coloured twinkling stars (QoLAllStarStage, 386 BG3 tiles,
palette 32-188). Design + status: docs/ALLSTAR_DESIGN.md 2a.
Open: hourglass glass shows the sky (translucent); ≤1-frame silence at a music switch; a track ending in pause switches
on resume; support names 26-36 partly guessed (M); records rows 28 px apart (game 32) to fit the Character Select
plate; a few records letters (d H w ! -) assembled from the font's strokes; no full QA of every mode with NEW
GAMEMODES on beyond Maximum / Practice / Z-Battle select / off-identity.

## Part 35: moved to Claude Code
Everything the cloud sandbox held is now in the folder: `tools/test/ssw2.py` (portable harness: run / offcheck /
baseline / export), `local/baselines/linux-llvmpipe/` (git-ignored), `.claude/` (settings, /brief /offcheck /deliver
/handoff, helper agent), `docs/CLAUDE_CODE.md` (setup, philosophy, commands). First Claude Code session: install the
4.7.2 export templates if missing, run `py tools\test\ssw2.py baseline` on the delivered state (records the PC's own
PNG baselines) and `offcheck` once to confirm; the folder is a git repository (initial commit = part 35).

## Part 36: first Claude Code session (2026-10-13) — sanity check + test build, no game code changed
- Environment OK: Godot 4.7.2, ROM in `finished\`, `save100.sav`, export templates already installed, import clean,
  all 33 `scripts/qol/*.gd` + `game_ds.gd` parse OK. `git` is not on PATH (GitHub Desktop's bundled git is used,
  `docs/CLAUDE_CODE.md` setup).
- **Baselines recorded** on the RTX 4070 laptop: `local/baselines/windows/` (battle 21 PNGs + 1382 CHT lines, intro 221;
  the CHT lines are identical to the cloud's `linux-llvmpipe` file). **offcheck: PASS** (21/21, 1382, 221/221).
  GPU vs llvmpipe PNGs: battle 0/21 identical (3D floor, mostly < 8 levels), intro 215/221 (numbers in CLAUDE_CODE.md).
- All-Star smoke (`allstar=1 asdbg cheats=one_hit_ko`, A every 10 frames 4200-5600): 5 KOs (1/26 → 5/26 at 00:18),
  5 swaps, 11 "life bar … repainted" lines; every incoming enemy bar full (yellow slot 0 / lavender slot 1; slot 2 =
  green not reached in this window); space sky shown.
- **Export OK** (`ssw2.py export`, code 0); the new `finished\DBZ_SSW2_Port.exe` boots intro → title by frame 2400, its
  intro captures pixel-identical to the editor baseline. Doc fixes: git path, `py` launcher, exe capture runs rewrite
  the save's time stamps (CLAUDE_CODE.md, DEBUG_FLAGS.md `capture=`), harmless "leaked at exit" log lines.
- Open question for the user: `docs/mp_mockup.png` (the user's MP mockup) is built from the game's portraits / plates,
  i.e. ROM-derived pixels in git (rule 3); proposed: untrack + ignore it (still in the part-35 commit).

## Part 36 (cont.): GREEN DEMON cheat — DONE
New cheat page 9 **CHALLENGES** (weird pages moved to 10-12; header help text updated) with **GREEN DEMON**: a 1-UP
(the user's art: assets_qol/greendemon_src.png → hand-made 16x16 greendemon.png, ¼ of base Goku's height, dark
outline, no fog) spawns off the picture, creeps at 0.9 px / frame toward P1's active fighter (catch-up up to 3.0 when
a knock-back leaves it > 300 px behind), KOs it on touch (game explosion + SE 0x2B, through guard / INFINITE HEALTH;
the game's own KO / tag-in follows), warps ≥ 320 px away and rests 120 frames; ignores the CPU side. Local / LAN MP:
hunts both, random target, switch every 10 s, lock within 24 px (lost beyond 40 → random target). Code:
`scripts/qol/qol_green_demon.gd` + QoLGame `# ---- GREEN DEMON (part 36)`; BOMB RAIN's texture block is now the shared
`scripts/qol/qol_texblock.gd`. Verified (TESTING 27): SP / team / All-Star / fleeing / stage shuffle / local MP
switching + lock + unlock / LAN lockstep identical (`tools/windows/lan_pair.ps1`) / keys + taps menu / sound audible /
BOMB RAIN identical / offcheck PASS. Facts: DATA_NOTES "part 36 findings (green demon)".
(The "editor vs exe battle divergence" noted here was solved in part 37: a test-harness settings leak, see below.)
Open: tuning by feel on real play (speed 0.9, catch-up, 2-s rest, lock 24/40 px are constants at the top of
qol_green_demon.gd; `gdspeed=` for tests); the 1-UP is drawn behind the battle HUD (like the fighters' feet) when it is
low on the screen; the preview's built-in-font fallback errors when the ROM is not found (`qol_font.gd:299`, old).

## Part 37: first-session fixes, editor-vs-exe "divergence", private GitHub repo (2026-10-13)
- `docs/mp_mockup.png` (cut from the game's art) untracked, git-ignored and purged from the whole git history (file
  kept locally); `.gitignore` also ignores `*.nds *.srl *.sav *.dsv *.ml? *.wav ram_*.bin` anywhere.
- Capture runs never write a save unless `save=` is given (`game_ds.gd _write_save`; V: the first session's exe
  capture run now leaves finished\DBZ_SSW2_Port.sav byte-identical).
- **Editor vs exe "divergence" = settings leak, not emulation.** RAM dumps of both builds (same args): identical to
  f4090, first difference f4100 at 0x02100A00 = a texture-manager block {0x5F000, 0x1000, key 0x7B0B0B26} = BOMB RAIN's
  block, and the f3950 picture difference (RAM identical) = AFTERIMAGES. Cause: `QoLSettings.load_file` in an
  exported build fell back to `user://settings.cfg` (%APPDATA%\DBZSSW2Port\, the read-only-folder copy) whenever the
  settings file could not be loaded — also for a test's fresh `qolcfg=` file — so exe test runs played with the
  player's own cheats / weird options. Fix: the user:// fallback (load and save) only without `qolcfg=`; normal play
  unchanged. V: exe standard battle run 21/21 PNGs identical to the editor baseline; offcheck PASS.
- **Private GitHub repository** https://github.com/Nugget1072/dbz-ssw2-godot-port (published with GitHub Desktop,
  "Keep this code private"; V: the GitHub API answers an anonymous request with 404, the owner's profile with 200).
  Audit before publishing (every file in the tree and in every commit): the only ROM-derived file was the mockup
  (purged). Kept by the user's decision: the translated game code `scripts/gen/` and `decomp/notes/charvm_ops_disasm.md`
  (program code, no assets). Other images: the user's own art (bomb / 1-UP = Nintendo characters but not from this ROM;
  port_button.png documented as the user's art). The BIOS volume table is melonDS FreeBIOS (BSD).
  V: a clone from GitHub, built per README "Building from a git clone", gives an exe frame-identical to the editor
  baseline (21/21). Pushing: command-line git has no GitHub login on this PC: push / fetch with GitHub Desktop.

## Part 38: ENDLESS mode, BOMB RAIN = cheat (2026-10-13) — DONE
- **ENDLESS** (Gamemode menu slot 2, the bar relabelled like ALL-STAR's; design + status docs/ALLSTAR_DESIGN.md 7): the
  All-Star session with `QoLAllStar.endless`: team select → Time Chamber battle against random enemies with no end
  (`QoLAllStar.at()`: never one of the two before; `esseed=`), same sky / music / hearts / CPU rules, HUD = clock +
  enemies beaten. Death (Game Over, scene 0x14) → **ENDLESS RECORDS** page (QoLAllStarRecords `endless`: tab ENDLESS,
  the WINNER band re-lettered GAME OVER in its own typeface, enemies / hearts / rank / best, rows "n KO" + faces +
  time) → A / START / B / tap → team select. `endless_records.cfg` next to the exe, most enemies first; nothing written
  with cheats on; a run that beat nobody is not ranked. HI-SCORES RESET (settings page 2) now also clears both records
  files (confirm text updated).
- **BOMB RAIN** moved from WEIRD STUFF 3 to cheats page 10 CHALLENGES under GREEN DEMON: `QoLSettings.bomb_rain` is a
  property over `cheats["bomb_rain"]` ([cheats]; an old [weird] value is carried over once), so it counts in
  `cheats_on()` (no Z-Battle ranking, no ALL-STAR / ENDLESS record) and travels in the LAN snapshot as a cheat.
- V (TESTING 29): 47 random swaps headless (heap flat), death → page → select captures, ranked file write, Gamemode menu
  by keys and taps, records layouts in the preview (`es_*`), ALL-STAR battle + records log identical to the part-37 code
  (git worktree A/B), menu pages, offcheck PASS. Facts: DATA_NOTES "part 38 findings (Endless)".
- Records page clean-up (user: text cut off, pasted, misaligned): GAME OVER is now set in the WINNER banner's own
  typeface (letters cut at runtime from the five languages' banner words, M = N's stem + V + stem, the word shrunk
  as a whole by area averaging into the banner's shades to fit); all numbers on both records pages packed from the
  digits' ink 1 px apart ("13 1" / "6 1:07" were the game's 8-px cells); "KO" drawn like the ranking digits; the
  ranking titles spaced by letter outlines ("ENDLES S" fixed, ALL-STAR RECORDS too); "Character Select" given 3 px
  before the plate's inner frame line. The emblem paste (`_gameover_letters`) is gone.
- Open: ENDLESS keeps
  ALL-STAR's 99:59 clock cap (enemy count ranks first); no real-play tuning yet (enemy level = the Option difficulty,
  as ALL-STAR).

## Part 39: four new cheats (2026-10-13) — DONE
- **ULTRA INSTINCT** (page 5 FIGHTING row 6; page 9 POWERS since part 41; `scripts/qol/qol_ultra.gd`): a Smash Ultimate / SF3-style parry. A fresh B
  tap in neutral / moving / guarding opens a 5-frame window; an enemy attack box touching the fighter then is parried
  (the fighter is left out of that collision pass): no damage, 12-frame hit stop, the game's guard spark, SE 0x21 (the
  tag-in "shing", chosen by analysing all 50 battle sounds: DATA_NOTES part 39), a silver-blue silhouette of the fighter
  + expanding silhouettes + a sparkle ring; the melee attacker staggers (0x11, stun 30), ki blasts are reflected the
  game's own way, beams / super parts pass through; 20 frames immunity. An empty tap = red flicker + 30 frames lock.
  Holding B = normal guard. Player 1 (both humans in MP).
- **RANDOMIZER** (page 7 CHARACTERS, row 6): each super / ultimate (X+A) is done by a random fighter (dispatcher
  FUN_0202AEB4 override + CHARACTER SHUFFLE's loader), back to the original when it is over, at once on a hit, at the
  win pose, or when benched after a KO; HP kept; boss picks keep their boss level; shuffles wait. Player 1 (both in MP).
- **FLIGHTLESS** (page 9): airborne active fighters of both teams fall (own fall speed added to y; the game lands them);
  supers / ultimates / throws / sequences / KO / poses stay in the air.
- **SMASH KNOCKBACK** (page 9, my extra idea): knock-back × (1 + 2 × HP lost / max), both teams.
- All four are cheats (no rankings / records), in the LAN snapshot (RANDOMIZER seeded by the battle seed); with them off
  every hook calls only the original. V (TESTING 30): captures of every effect, tap / miss / parry / reflect logs, 40+
  randomized supers in an All-Star team, MP run, LAN pair lan_cmp exit 0, menu previews, offcheck PASS.
- Code corrections found on the way: fighter +0x10 bit 0 = ON the ground (old comment said in the air); the dispatcher
  tests HELD bits (FUN_020011B4 reads +0x270). Debug flags `uidbg uiauto uise= rzseed= rzto= setest` (DEBUG_FLAGS).
- Open: real-play tuning (parry window 5 / stun 30 / knock-back factor 2 / fall speed) after the user tries them; the
  parry sound can be changed in one constant (`qol_ultra.gd` PARRY_SE) if 0x21 does not feel right.

## Part 40: cheat fixes + HOT POTATO, RICOCHET KI (2026-10-13) — DONE
- **RANDOMIZER + ultimates (bug)**: the ultimate test FUN_02026A8C spends the 150 % itself; RANDOMIZER now puts the
  team block tail (ki) back with the record before the swap, and starts the random fighter's ultimate the dispatcher's
  way when that fighter's own test refuses (direction rule). V: Metal Cooler / Teen Gohan / Majin Vegeta (forced)
  ultimates as random fighters, ki spent once.
- **FLIGHTLESS jump** (user: 3x higher): extra lift + lighter pull while rising: ~37 px (was ~9), ~32 frames.
- **SMASH KNOCKBACK** (user: too dull): push factor 1.4 (was 2); launched fighters can leave the picture (the camera
  tether's pull undone, the camera stays near the other fighter); off the camera 1 % max HP every 20 frames (KO
  possible); edge marker = the fighter's own face icon in a dark orange-rimmed box with an arrow, red on each tick.
- **HOT POTATO** (new, page 9, `qol_potato.gd`): a bomb with a 10-s countdown on a fighter's head, passed by hitting
  the other team, explodes for 30 % (the game's explosion + sound). Both teams.
- **RICOCHET KI** (new, page 6): player 1's ki blasts bounce off the screen edges / floor up to 3 times.
- V (TESTING 31): logs + captures of each, LAN pair lan_cmp exit 0 with all of them, menu previews, offcheck PASS.
  Facts: DATA_NOTES "part 40 findings". Debug flags: `p1hp p2hp rzult fldbg kbdbg hpdbg hpseed hpfuse hpwait rcdbg`.
- Open: tuning after the user plays (off-camera damage rate, potato fuse / damage, bounce count).

## Part 41: marker / bomb sizes + VAMPIRE, TIME SKIP, DRAGON BALL HUNT (2026-10-13) — DONE
- **SMASH KNOCKBACK marker** (user: icon badly sized in its box): the face icon's texture is 32x32 with the 24x24 face at
  its top left; it was squeezed into 24 px (face 18 px in a corner of a 30 px box). Now drawn 1:1 (crisp, 24 px) in a
  28 px box, and kept below the RUSH counter.
- **HOT POTATO size** (user: weirdly sized): the 11x12 bomb was drawn 1.5x (uneven pixels): now 1:1 on whole pixels,
  the countdown one digit size smaller (5x7; pops 2x on each new second).
- **New cheat page 9 POWERS** (pages now 13: weird stuff 11-13; header help text updated): ULTRA INSTINCT (moved from
  FIGHTING, which was full), VAMPIRE, TIME SKIP. DRAGON BALL HUNT = CHALLENGES row 6.
- **VAMPIRE** (`qol_vampire.gd`): every hit heals the attacking team's fighter 2/5 of the HP it took (measured around
  FUN_020293A4 inside the collision pass), green sparks victim → healer, a light green pulse, a green "+N". Both teams.
- **TIME SKIP** (`qol_timeskip.gd`, Hit's Time Skip): SELECT (no battle use in the game; research: DATA_NOTES part 41)
  with 100 % ki stops the enemy for 120 battle frames: its fighter skips FUN_0202954C but stays hittable, its support /
  objects frozen (the game's object freeze bit), body push / tether cannot move it; violet tint, the skipper drawn in
  its colours, the frozen fighter stone grey, rings in / out. Ends early on KO / grab / the skipper's throw or super.
  The CPU uses it too (seeded). In ALL-STAR / ENDLESS SELECT is TIME SKIP's while it is on (hearts by tap).
- **DRAGON BALL HUNT** (`qol_dragonballs.gd`): the game's own Dragon Balls (clear-event texture, decoded from the
  player's ROM at runtime, 24 / 12 px 16-colour textures in the port texture block, grown to 12 KiB) appear one at a
  time; touching grabs for the team, a 400+ HP hit drops the last one, all seven = wish (HP + ki full). HUD: 7 slots per
  team above the ki gauges; edge marker for a ball off the picture.
- Helpers: two research agents (time freeze + battle controls; Dragon Ball art) — their findings are in DATA_NOTES part
  41. Test gotcha found: unquoted `cheats=a,b` inside PowerShell `Start-Job` loses `b` (TESTING 32).
- V (TESTING 32): logs + captures of each, all-cheat stress run, LAN pair lan_cmp exit 0 (heals, skips both ways, balls),
  menu previews, offcheck PASS. Debug flags `vpdbg tsdbg tscpu tsauto tsseed dbdbg dbseed dbwait dbgive dbhere texgap`.
- Open: tuning after the user plays (heal 40 %, skip length / cost / CPU chance, ball drop threshold); TIME SKIP during
  throws / grab supers / beam struggles on the frozen side is cut short by design (untested combinations end the skip).

## Part 42: page order, NONDIRECTIONAL, Z-VANISH, BODY CHANGE, cheat-mix bug hunt (2026-10-14) — DONE
- **Pages**: POWERS is page 9, CHALLENGES page 10 (`QoLMenu.PAGES` lists "cheats6" before "cheats5"; help text updated).
- **DRAGON BALL HUNT**: first ball after 300 running frames (was 240), next 480 + 0-120 seeded after a grab (was 150).
- **NONDIRECTIONAL** (FIGHTING row 6, user idea): a held direction with X+A picks the super variant (up / level toward
  the enemy / down) whatever the angle; with red HP any direction fires the ultimate. +7 substituted around the
  dispatcher after a pure precheck (`_nd_pick`); research (VM op 4, 3 variants per fighter): DATA_NOTES part 42.
- **Z-VANISH** (POWERS, my idea; `qol_zvanish.gd`): B in a hit stun with 50 % ki → behind the attacker, neutral,
  untouchable until it acts, afterimage; not against supers / throws; CPU 30 % of its hit stuns (seeded).
- **BODY CHANGE** (POWERS, my idea; `qol_bodychange.gd`): every 20 s the active fighters trade HP shares; countdown at
  the bottom centre, Ginyu ray + violet glow.
- **Bug hunt** (TESTING 33): five local-MP cheat mixes + two LAN mixes: no script errors, LAN identical; three overlap
  problems fixed (BODY CHANGE countdown vs HOT POTATO countdown, VAMPIRE "+N" vs RUSH / HUD, Dragon Ball edge marker vs
  the HUD row).
- Helpers: two research agents (super variants; vanish mechanics) — DATA_NOTES part 42, local/research_*.md.
- Open: tuning (vanish cost / CPU chance, swap interval, ball timing); NONDIRECTIONAL diagonals as tilted level supers
  (index 5 / 10) not offered (untested).

## Part 43: gamemodes BOSS RUSH + TOURNAMENT (2026-10-14) — DONE
User asked for gamemode ideas (6 offered), picked BOSS RUSH and TOURNAMENT (TOURNAMENT 1 player first). Design + status:
docs/ALLSTAR_DESIGN.md 8 / 9; facts DATA_NOTES part 43; tests TESTING 34.
- **Gamemode menu**: the two EMPTY slots are BOSS RUSH (+0x4000 bar) and TOURNAMENT (a 4th bar written to free texture
  memory +0x8000; the second bar object's texture handle is pointed there for slot 3's draw). `QoLAllStar.mode` =
  the slot (ALLSTAR / ENDLESS / BOSSRUSH / TOURNAMENT); `start(mode)`.
- **BOSS RUSH**: ALL-STAR's battle against the 18 fighters with a boss version, levels 1 → 3, SSJ Goku last, each the
  game's own boss version (`_make_boss`, in `battle_bosses` for the dash fix); one heart; boss BGMs; BOSS RUSH RECORDS
  (`bossrush_records.cfg`; tab / plate letters B / H / U put together from the game's own letters).
- **TOURNAMENT**: `QoLTournament` (8-team seeded bracket, CPU matches rolled by team max HP) + `QoLTournamentPage`
  (bracket page, both screens, keys + taps, FIGHT / QUIT-CONFIRM / OK) + QoLGame `# ---- TOURNAMENT` (battle scene held
  at state 0 while the page shows; won → 10 rerouted to a new battle; CPU level +0 / 2 / 4 per round; titles in
  `tournament_records.cfg`).
- V: br1 (18 bosses, win, records), tn1 (QF / SF / F won), tn3 (lost → knocked out), gm1 / tn2 (menu path, QUIT),
  preview `tour`, ALL-STAR / ENDLESS A/B against part 42 (git worktree): identical AS lines; offcheck PASS.
- Open: TOURNAMENT for 2 players (local MP / LAN: MP routing puts the second human on side 1 only, the bracket would
  need the LAN snapshot); BOSS RUSH / TOURNAMENT difficulty tuning from real play.

## Part 44: release clean-up + showcase clips (2026-10-14) — DONE
User: clean up the repo / folders for a GitHub release (repo stays private) and record 3-4 short clips of the best
cheats, one with Kid Gohan (not SSJ2 Gohan) parrying Final Boss SSJ Goku's whole super with ULTRA INSTINCT.
- **Removed** (unused since the translated game took over; git history has them): `scenes/battle/`,
  `scripts/{battle,ui,audio}/`, the `Sound` autoload, shaders `ds_bg` / `ds_textbg` / `palette_sprite`, the orphan
  `ds_main_loop.gd.uid`, `Game`'s `p1` / `p2` / `stage` / `p2_cpu` flags. `Pilot` stays (scripted test input).
- **Docs**: README.md = GitHub front page (features, play, build, clips, legal); `docs/RELEASE_NOTES.md` = release text
  draft; `docs/archive/` (HANDOFF_ARCHIVE_part8, PROJECT_BRIEF, ROM_REMIX_ONBOARDING); `docs/WORK_OUTSIDE_FOLDER.txt`.
- **Clips** (for the user only, not published; `local/release/videos/`, game footage, never in git): `ssw2.py clip` (every-frame capture + its
  audio.wav → H.264 / AAC MP4, 3x nearest) and `tools/test/showcase.py` (the four clips, TESTING 35):
  ULTRA INSTINCT (Kid Gohan = id 24 vs Final Boss SSJ Goku: 12 real B-tap parries incl. all ten blasts of the boss's
  super from above, 0 misses, Gohan 10000/10000 HP, then his 16-hit counter super), TIME SKIP (SSJ Goku vs Frieza,
  22-hit finish), RANDOMIZER (Krillin's supers as Piccolo / Broly / Gotenks, enemy held still), Z-VANISH (Goku vs
  Vegeta vanish exchange). ffmpeg: one already on the PC (`FFMPEG=`, docs/WORK_OUTSIDE_FOLDER.txt).
- **Release zip**: `local/release/DBZ_SSW2_Port_v1.0_windows.zip` = exe + dll + README / BUGFIXES / BOSS_CHARACTERS
  only (no ROM, no settings / save / records files).
- V: offcheck PASS after the removal (21/21 + 1382 CHT, 221/221); export + the exe's offcheck battle vs the baseline
  21/21; `showcase.py` twice = every frame identical (deterministic); clips checked frame by frame (contact sheets).
  The zip is written with Python's zipfile (forward-slash paths; PowerShell 5.1's Compress-Archive writes backslashes).
- **GitHub release v1.0** (private like the repo): https://github.com/Nugget1072/dbz-ssw2-godot-port/releases/tag/v1.0
  = the zip + the same five files loose, text = docs/RELEASE_NOTES.md. Made with the GitHub CLI (`tools/gh/`,
  git-ignored, signed in by the user with a device code; `tools\gh\bin\gh.exe release …`). V: the release downloaded
  again = zip contents byte-identical to the loose files; unpacked + a renamed ROM copy: no ROM → "Game ROM not found"
  screen, first run creates DBZ_SSW2_Port.sav + settings.cfg, boots to MODE SELECT, PORT menu by mouse, offcheck
  battle 21/21; a fresh `gh repo clone` + save100.sav + `ssw2.py export` → battle 21/21. ROM copies deleted after.
- **LICENSE** (user: "allows all legal uses") = MIT for the port's own code; README "License" lists what it cannot
  cover (the game, `scripts/gen/` + `charvm_ops_disasm.md`, melonDS GPL tool, Dragon Ball / Nintendo characters);
  `docs/THIRD_PARTY_NOTICES.txt` (Godot, godot-cpp, FreeBIOS BSD table) — both copied to finished/ by `ssw2.py export`
  and added to the release (zip rebuilt with the same exe; re-download = identical).
- **Commit email** (user request): all 18 commits rewritten (git fast-export → author / committer lines only → fast-import;
  trees identical) from the Gmail address to `164543587+Nugget1072@users.noreply.github.com`, tag v1.0 moved with them,
  force-pushed by the user (the permission check blocks force pushes from Claude). Repo `user.email` = the no-reply
  address; the user turned on GitHub's private-email settings. Backup of the old history:
  `local/backup_before_email_rewrite.bundle`. GitHub still serves the old commits by their exact SHA until its garbage
  collection (GitHub Support can purge them).
- **Personal-data sweep** (user request): no Windows user name, local folder paths or the PC's IP addresses anywhere —
  current files, all history (rewritten again: fast-export, the few doc lines with the user's path replaced, trees of
  later commits identical), release files (exe / dll strings: only Godot's and the sandbox's build paths) and GitHub's
  repo text. Example IPs in the LAN UI / docs are generic (192.168.1.23, 127.0.0.1, 192.0.2.x). Backups of the old
  histories: `local/backup_before_*.bundle` (git-ignored, contain the old data).
- **Fresh repository** (user: option 2): the old repo was renamed `dbz-ssw2-godot-port-old`, a new private
  `Nugget1072/dbz-ssw2-godot-port` (same URL) got only the clean history (main + tag v1.0) and the v1.0 release again
  (8 files, byte-identical to the tested ones). V: a mirror clone of the new repo = 2 refs, every object scanned clean.
  The old repo is deleted by the user (Claude may not delete it), so no old commit exists on GitHub any more.
- `local/` pruned on the user's request (~1.8 GB of old runs); kept: baselines, release zip, research notes, prevbg.png,
  the history-rewrite bundle. Not done: a LICENSE (the user's decision).
- For a public release later: `scripts/gen/` is a machine translation of the game's program code (kept by the user's
  decision, part 37); `tools/melonds-headless/melonds_headless.dll` (part 49; was the Linux .so) is a GPL-3 build of melonDS (its source is
  upstream; a public repo should say so).

## Part 45: HITBOXES setting (2026-10-21) — DONE
User: an option that shows hit boxes (red) and hurt boxes (blue). Settings page 3 (SETTINGS 3), row HITBOXES ON / OFF,
saved in settings.cfg ([weird] hitboxes), flag `weird=hitbox` (`hbdbg` debug). Code: `scripts/qol/qol_hitboxes.gd`,
hooks in QoLGame `_fx_any` / `_fx_draw`; map: QOL_ARCHITECTURE; facts: DATA_NOTES part 45; tests: TESTING 36.
- Boxes exactly as the collision pass FUN_0201E5BC places them (frame descriptor +0x120, scale, facing), for every drawn
  fighter record and effect object. Red only while the hit handler is a real attack; blue only while in the pass; red
  drawn over blue (ki blasts have equal hit / hurt boxes). Beam bodies: the handler's real 32 px band (clipped polygon)
  instead of their huge first-test box.
- V: pictures (dash attack, punches, ki blasts, Kamehameha band, zoom 4), CHT lines identical with it on (1382),
  offcheck PASS, menu preview. Drawing only, so LAN / records unaffected; it is a setting, not a cheat (scores count).
- **GitHub release v1.1** (tag v1.1, "Latest"): the part-45 build (zip + the same 7 files loose, text =
  docs/RELEASE_NOTES.md with "What's new"). V: downloaded again, zip = loose files = the tested finished exe; with a
  ROM copy: HITBOXES off = battle baseline 21/21, on = the editor's hitbox run 21/21 (17 pictures with boxes).

## Part 46: performance audit (round-2 audit `AUDIT_REPORT.txt`, all three phases) (2026-12-13/14) — DONE
User decisions: all phases 0-2; rule 6 widened to "game-observable exact" (CLAUDE.md rule 6); toolchain installed in
`tools/` (WORK_OUTSIDE_FOLDER); no Steam Deck: the 4-E-core proxy (affinity F0000, x1.5 for a Deck guess).
What changed (commits "Part 46 (phase …)"; details TESTING 37, DATA_NOTES "Part 46 findings"):
- Phase 0: whole-machine state hash (`ramhash=`) + `ssw2.py hashcheck` (six scenarios, 2,125 checkpoints) + `bench`;
  blocking frame hand-over with a watchdog thread (P-02, B-01, B-06); display-list fast path (P-01); scanline loop:
  idle timers, display-register capture only after a write (P-08); R-01 map_gen only on a real mapping change; B-03
  LZ8 fails before writing; LAN network thread sleeps with a high-resolution timer (`DSMemNative.sleep_usec`).
- Phase 1: translator and DLL build on Windows (M-01; Thumb BIOS wrappers fixed in ghidra_DecompAll.java); `gd2cpp.py`
  translates `ds_game.gd` and `ds_game7.gd` to C++ (3,316 + 901 functions, GDScript int semantics); DSGameNative /
  DSGame7Native stubs; the scanline loop, timers, IRQ dispatch, ARM7 alarms / driver loop, display-list send and MI
  fast paths in C++; DSSampler profiler; export shells (P-11).
- Phase 2: VRAM / palette / OAM bus, VRAMCNT remap, immediate DMA, game card + CARD read loop + CARDi_SetTask, FS path
  lookup (P-03, P-04, P-07) in C++; OS_RescheduleThread decided in C++ (only the Godot-thread hand-over stays in
  GDScript); idle QoL overrides gated (`_hook_set`: RAINBOW KI tint f_020A71C8, CAMERA ZOOM f_02019328).
  2.3 (sound) = the ARM7 driver as C++ (0.08 ms/frame on E-cores) + the existing native mixer: no separate sequencer.
  2.2 threads as fibers: NOT done, on purpose: Godot's GDScript debug call stack is per OS thread and fibers would
  switch stacks holding GDScript frames; measured gain would be < 0.1 ms/frame (15-50 us per switch, ~1.8 switches per
  frame on E-cores, only main <-> sound-stream thread). 2.4 = the exactness definition in DATA_NOTES + rule 6.
Results (editor build, headless, mean of 2-3 runs; E = four E-cores):
| | before (part 45) | after |
|---|---|---|
| fight step, P / E (ms per game frame) | 6.15 / 11.26 | 0.57 / 1.60 |
| game-thread time in a fight, E (audit target <= 1.33 = 2 ms Deck) | ~9.3 | 0.83-0.86 |
| slowest fight frame, E (target <= 16 ms) | 35.8 (P) | <= 11 |
| scene-change frames, E (target <= 50 ms) | 105-112 (audit) | 12-14 (one 20-30 ms frame in some runs) |
| start-up / peak memory (target <= 2 s / 500 MB) | 8.9 s / 1,962 MB | 1.84 s / 269 MB (shells); exported exe 0.92 s / 203 MB |
| windowed real time, exported exe, E-cores, V-Sync on, 144 Hz (`ssw2.py realtime --exe --mask F0000`, 2 runs) | game thread 8.29 ms (audit, fight) | shown fps 59.9-60.0 every 5 s window; game speed 59.832 / 59.824 mean (windows 59.73-60.08 = +-1 frame per window); worst frame interval 27.8 / 31.0 ms (the 60-on-144 Hz cadence, R-06); game thread 2.0 ms mean (E-cores at real-time load clock lower than headless), slowest 15-16 ms at a scene change, <= 6 ms in the fight |
Exactness: hashcheck 2,125/2,125 (also `--shell` and `cpp=0`), offcheck PASS after every step; difflong (C++ vs
GDScript, 50,000 frames per scenario: fight, allstar, bossrush, endless): 100/100 state hashes identical each, PASS.
Phase 1 gap "fresh Ghidra regeneration differs" CLOSED: the pipeline now reproduces the shipped translation from an
empty work dir, ARM9 and ARM7 (veneer thunks, icall overrides on a fresh dir, overrides re-applied after
auto-analysis, ARM7 start list; decomp/notes/transpiler.md "Reproducible from a fresh Ghidra project"); the
regenerated files were adopted (ARM7: 5 Thumb BIOS wrappers + 0x027E3674's frame now right, both never executed).
Real-time note: the editor build showed one 316 ms and some 48-58 ms frame intervals in menus with the game and main
threads at <= 16 ms (time outside the port: engine / OS); the exported exe did not show them in two runs.
Open after part 46: see part 47 (the audit leftovers); still open: the Linux .so rebuild (only needed for a native
Linux build or Linux speed tests: no Linux release exists, the Deck runs the Windows exe under Proton) and a real
Steam Deck run by the user.

## Part 47: audit leftovers (B-02, B-04, B-05, R-02..R-06, P-13, C-01..C-07 + translator unit tests) (2026-12-14) — DONE
Nothing game-observable changed: hashcheck 2,125/2,125 (C++ and `cpp=0`) and offcheck PASS after the translator
regeneration and every runtime / renderer change; difflong PASS; cmp_gx identical. Details TESTING 38, DATA_NOTES
"Part 47 findings", decomp/notes/transpiler.md "Part 47".
- Translator (audit 6.3): unit tests `decomp/tools/transpile/tests/test_translator.py` (36 cases, Ghidra-style C ->
  GDScript run in Godot; the part-46 translator fails 18); C-01 / C-03..C-07 fixed in ghidra2gd.py (+ runtime helpers
  in DSCoreBase / ds_game_rt.h, gd2cpp mappings); ARM9 + ARM7 regenerated and adopted (2,479 / 1,217 lines, ~3,100 of
  them unsigned-parameter masks). C-02 traced with `unaligned_trace.py`: three LDRs of the fighter hit code read a
  halfword-aligned record (the audit's "10 near f_02028fb0"); the ARM9 rotates (0x010000C6 vs a plain 0x000000C6),
  the game's arithmetic cancels the difference for the data seen; the translator now reads them like the ARM9
  (ROT_LDR / `_ldr32`).
- B-02 shutdown: the hang watchdog is joined at exit; ended DS threads are retired (a new OSThread at the same address
  gets a new Godot thread); the unused clear quad (the RID "leaked at exit") removed. The intermittent crash at exit
  (~1 run in 8, exit code 139, both builds, also the committed part-46 code; never under lldb) is gone: on Windows
  `Game._exit_tree` ends the process after GameDS saved and stopped the machine (`hardexit=0` = old behaviour);
  `application/run/flush_stdout_on_print` on. 24/24 clean exits.
- B-04 LAN: every session message field is type-checked (`QoLLan._msg_ok`; dropped otherwise), the input store keeps
  only frames within 600 of the contiguous point; `tools/lan_fuzz.tscn` PASS. Found on the way: part 46 never ran the
  LAN pair on the C++ build and it hung there (the host's scripted path reached the battle before the guest
  existed; `lanbattle`'s STAGE_RESULT was sent 2 s of wall-clock time after the join): `lan_pair.ps1` now waits for
  the host's port and passes `lanhold` (no game frame before the session exists), STAGE_RESULT goes out 120 game
  frames after the join. Both builds: lan_cmp exit 0, battle over at L1539. Real-time LAN play was not affected.
  Also found: member initialisers of GameDS cannot read flags (CLAUDE.md gotcha); `lanhold` now read in `_ready`.
- B-05: `DSCoreBase.native_selftest()` (fill8 + poke_ref through a shared array) gates every native path; on failure
  the game says so and runs as GDScript (`selftest=fail` to test).
- Renderer: R-02 one ArrayMesh reused for the 3D layer; R-03 per-line OBJ mask (`DSMemNative.oam_lines`, 16 bytes per
  line, widened over the smooth-motion range): the 2D shader tests only the sprites on its line instead of all 128
  per pixel (smooth-motion captures identical with / without, `objlines=0`); R-04 the 3D SubViewport renders on
  demand (a new polygon list, another in-between blend; always with TOUCH FUZZY / BEVEL EMBOSS; `vpdemand=0`); the
  256x384 screen viewport stays UPDATE_ALWAYS (QoL menus / cursor / FPS counter drawn into it change on their own);
  R-05 geometry outputs copied with memcpy.
  R-04 measured windowed, V-Sync off, uncapped (fight path, 21 windows): 1,445 vs 1,305 pictures/s, GPU 0.081 vs
  0.095 ms per picture (on demand vs `vpdemand=0`).
- R-06 measured (new debug flag `pacehist`: intervals between displayed NEW game frames, every 10 s), windowed on the
  144 Hz panel: default (60 cap + V-Sync) median 16.7 ms, a held frame (33-37 ms) 1-3 times per 10 s; presenting
  every refresh (`maxfps=0`, V-Sync on) gives the 2-or-3-refresh rhythm (14.4 / 21.7 ms) but held frames just as often
  (0-4 per 10 s, some 40 ms) for 2.4x the pictures drawn. Default kept (60 on 144 Hz without VRR is uneven either way).
- P-13: the ~30 per-frame flag lookups cost 1.6 us a frame (measured: 0.01 % of a frame), left as they are;
  physics servers set to Godot's Dummy ones (project.godot: Jolt was configured, nothing uses physics; `_physics_process`
  still ticks: Pilot PASS). The `Pilot` autoload stays (inert without `pilot=`).
Next: user test of the new build (normal play, a LAN session, closing the game); nothing else open from the audit.


## Part 48: audit round 3 (`audit/AUDIT_REPORT_ROUND3.txt`, all findings) (2026-12-14) — DONE
User decisions: ONE-HIT KO (and HARD MODE) = player 1's hits only (port hazards do normal damage); PERFORMANCE MODE
retired (debug flag `perfmode=1` only); records store the difficulty; commits stay local (not pushed). Details:
TESTING 39, DATA_NOTES "Part 48 findings", QOL_ARCHITECTURE (player files, effect display lists, gates).
- **X-01 (exactness bug, C++ build only)**: the ARM7 step inside the C++ scanline loop left the ARM9 `sp` on the sound
  stream thread's stack when an IPC message woke that thread, so the next HBlank handler (stage scroll) worked on the
  wrong stack on 5 of 15 stages. Fixed in `line_step`; DLL rebuilt (with a build stamp, N-02: the LAN version check
  includes it). Stage sweep: 0 / 1,420 checkpoints differ.
- **T-01 hash net**: hashcheck 12 scenarios (+ stages, cheats2, cheats3, weird, tournament, mp; `cheats` re-recorded:
  intended changes, see TESTING 39); `ssw2.py cppsweep` = every addition alone, C++ vs `cpp=0`. T-02 seeds `rcseed=` /
  `musseed=`. T-03 `noqol` closes the QoL hooks in the C++ build. hashcheck PASS 4,155 checkpoints; with the
  part-47 DLL `stages` FAILs (f4500), so the net catches X-01. T-06 editor / test runs use %APPDATA%\DBZSSW2Port-dev.
- **Player files** (S-01, S-05..S-07, G-01..G-03): `PortFiles` (atomic writes, NAME.bak, fallback_NAME only when the
  exe folder is read-only); settings.cfg written only on a change. Window (S-03, S-04, S-09, S-10, S-13): 1X-4X, sizes
  that do not fit dimmed, centred with the frame, no unconfirmed size saved, cap follows the monitor. S-02 / S-08
  controls, S-11 AUTO PAUSE input, S-12 menu texts.
- **Cheats**: C-01 Dragon Balls / bombs shift with STAGE SHUFFLE; C-03 ONE-HIT KO / HARD MODE only for the fighters'
  hits (`port_damage`); C-04 damage numbers = HP lost; C-05 Z-VANISH respected by the port hazards; C-06 CHAOS
  SHUFFLE panel cache capped at 64; C-08 RANDOM CHARACTERS party re-read after a soft reset (tag-out while transformed
  was code-reviewed only, not run).
- **Modes**: G-04 TOURNAMENT bar checked at every Gamemode menu entry (the suspected bug was not reproduced: +0x8000 is
  free again after a battle); G-05 support recorded once; G-06 records carry `lv` (shown on the records page).
- **LAN / MP**: N-01 CHAOS SHUFFLE state reset per battle (desync cause), N-02 build stamp in the version id, N-03 range
  checks, N-04 soft-reset mask in local MP, N-05 pending peers (5-s HELLO, extra peers rejected undecoded), N-06 AUTO
  PAUSE after a session ends in the background, N-07 guest values back only after the aborted battle, N-08 pad
  unplug pauses a local battle (not run-tested with a real pad), N-09 `closing()` under the mutex. X-02: LAN pair with
  different CAMERA ZOOM (0 / 4) and three heavy cheats: gameplay / RNG / scene hashes identical, lan_cmp exit 0.
- **Speed**: P-01 effects as packed display lists (pictures identical, 301 / 301): all 16 weird options + shadows
  1.36 -> 0.88 ms per fight frame (base 0.55): the audit's +0.2 ms target is not met (+0.33; hitboxes ~127 us and
  FLASHY KI ~90 us remain); P-02 hot idle overrides gated per frame (~4.7 us); P-05 sky palette sentinels; P-07 Dragon
  Ball art decoded on a worker; P-11 EPIC MODE Mode Select text tiles built on a worker (31 ms frame -> none >= 12 ms);
  P-12 perflog prints any frame >= 100 ms with where its time went. Not done: P-03 (runtime callbacks left in
  GDScript), P-04 (rare E-core slow frames), P-06 (CAMERA ZOOM 0 / 1 cost).
- Docs: D-01..D-05 (PLAYER_README, LAN_DESIGN, TESTING), BUGFIXES part 48.
- Still open: the Linux .so is the part-45 one (T-05: Linux runs the GDScript build until rebuilt on Linux).
Checks (TESTING 39): hashcheck PASS (12 scenarios, 4,155), cppsweep PASS (69), offcheck PASS, LAN pair C++ + GDScript
lan_cmp 0, LANFUZZ PASS, PORTFILES PASS, exported-exe player-file checks (damaged files, no settings, read-only
folder) OK, C-01 run OK, records page preview (Easy / Normal / Hard; `y` built from the font's strokes).
Next: user test of the new build (window sizes on their screen, a LAN session, a real gamepad unplug).

## Part 49: all testing on Windows + privacy fix + clean-up (2026-12-14) — DONE
User: use a Windows build of the melonDS core instead of the Linux one, so all testing runs on Windows; then clean the
folder of anything not needed.
- **melonDS 1.1 headless core as a Windows DLL**: `tools/melonds-headless/melonds_headless.dll`, built by its `build.sh`
  in Git Bash from the unmodified upstream source (tag 1.1, cloned into `local/melonds-src`, git-ignored) with the
  toolchain in `tools/` (llvm-mingw, CMake, Ninja; static: imports only KERNEL32 + UCRT; exports only the 23 `mh_*`
  functions). `mh.py` and the research scripts (texdump, bgdump, breakref, lockstep_ref) need only the standard
  library now (`tools/test/pngio.py`: PNG read / write, C-speed pixel diff); their ROM / save defaults are
  `finished/*.nds` and `data/save100.sav`.
- **The Linux scripts are `ssw2.py` commands**: `melon` (scripted melonDS run; also takes the Pilot's press: / touch: /
  shot:), `match`, `stagecmp`, `barcheck`, `lockstep`. `tools/lockstep.gd` runs as a scene (`tools/lockstep.tscn`; as
  a `--script` it no longer compiled since the runtime refers to the Game autoload). `lan_cmp.py` moved to
  `tools/test/` (`lan_pair.ps1` updated). Retired (git history keeps them): `tools/linux/` (env / Xvfb, cap, stage,
  stagecmp, match, cmpdirs, barcheck, lockstep, the outdated qoltest menu scripts, regen / export wrappers),
  `decomp/tools/melon_harness.py`, `mhs.py`, the Linux .so of the core.
- **Acceptance (TESTING 40)**, all equal to the cloud-era Linux numbers: intro 163 / 221 frames pixel-identical with
  melonDS, 216,338 px in total (part 9: 163 / 216 k); `stagecmp 2 0 korin` median 26,429 px (26.4 k); barcheck 0 / 122;
  lockstep from `battle_ready.mst` with an A press: only the sound-stream buffer 0x022E6400 differs; boot lockstep
  aligns at reference frame 99; the Linux-made savestates load.
- **Privacy fix**: the game DLL built on the PC since part 46 carried the builder's absolute folder (which names the
  Windows user) in assert / error strings; the part-48 sweep had only searched text. Both build scripts now pass
  `-ffile-prefix-map=<repo>=.` (`native/build.sh` Windows branch, `melonds-headless/build.sh`); the rebuilt DLLs
  contain no such path. The 12 unpushed commits holding older DLL copies were rewritten on the user's decision:
  in each DLL copy the path was replaced by a same-length placeholder (nothing else changed: messages, dates,
  authors and all other files identical, verified commit by commit), old objects pruned (`reflog expire` + `gc`),
  backup bundles deleted (also the three part-37 bundles, user's decision). A scan of every blob of the unpushed
  history and of `finished/` finds no user name or email. Everything on GitHub was already clean.
- **Clean-up** (user: scratch only): `local/` keeps baselines, regen2 / regen7, native_api, melonds-src, release,
  dl (toolchain zips), prevbg.png, research notes; deleted ~2.5 GB of runs, lockstep dumps, release-test unpacks,
  clones, old generation / DLL experiments, LAN logs, export temp files. Kept outside: `audit/` (incl. its runs),
  `native/build-windows-prof`, `decomp/extract`, `reference/`.
Checks: HASHCHECK PASS (12 scenarios, 4,155, with the rebuilt DLL), offcheck PASS, export OK (`finished/` DLL = `bin/`,
`scripts/gen` unchanged).
- **GitHub release v2.0** (tag v2.0 on 9cfafa8, "Latest"; user: "label it v2.0", no ROM): the part-49 build, zip + the
  same 7 files loose as for v1.1 (exe, DLL, README, BUGFIXES, BOSS_CHARACTERS, LICENSE, THIRD_PARTY_NOTICES; never the
  ROM / .sav / .cfg of finished/), text = docs/RELEASE_NOTES.md ("What's new in v2.0" = parts 46-48). V: 400 random
  256-byte ROM chunks + the header and 289 chunks of the extracted ARM9 / ARM7 / files: none in the exe or the DLL;
  no user name / path in any file; the exe boots as C++ (temporary save / settings); all 8 assets downloaded again =
  the tested files. The user reports 60 fps on the Steam Deck with this build.
Next: unchanged from part 48 (user test of the new build). The Linux game library (.so) is still the part-45 one; it
only matters for a native Linux build.
