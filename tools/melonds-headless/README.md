# melonds-headless

Frame-exact, scriptable melonDS 1.1 core used as ground truth for the port (GPLv3 like melonDS). Windows since part 49.

**License / source:** `melonds_headless.dll` is melonDS 1.1 (GPL-3.0, (c) the melonDS team,
https://melonds.kuribo64.net) linked with `melonds_headless.cpp` (also GPL-3.0). It is built by `build.sh` from the
unmodified upstream source, tag `1.1` of https://github.com/melonDS-emu/melonDS. This test tool is separate from the
game: the port itself contains no melonDS code.

- `melonds_headless.cpp` — tiny C API over the melonDS core (init, set input, run frames, read screens/RAM, savestates,
  audio, 3D polygons, VRAM, 2D / lighting state, ARM9 registers)
- `build.sh` — builds `melonds_headless.dll` in Git Bash with the toolchain in `tools/` (llvm-mingw, CMake, Ninja; the
  same as `native/build.sh`). The source is cloned into `local/melonds-src` (git-ignored) on first use. The DLL is
  linked statically: it only imports KERNEL32 and the Universal CRT.
- `mh.py` — Python wrapper, standard library only (`MH(rom, sav)`, `.run(n)`, `.press([...])`, `.touch(x,y)`,
  `.screens()` → `pngio.Img`, `.u32(addr)`, `.save_state()`; `default_rom()` / `default_sav()`)
- `lockstep_ref.py` — reference RAM dumps for `ssw2.py lockstep`; `breakref.py` — RAM at a code address;
  `texdump.py` / `bgdump.py` — where a frame's textures / 2D layers come from in the ROM files (`decomp/extract`)

Scripted runs and comparisons: `tools/test/ssw2.py melon | match | stagecmp | lockstep` (docs/TESTING.md 1-4).

Savestates used for references live in `reference/states/` (title, modeselect, charselect, stageselect, battle_start,
battle_ready, st_*; git-ignored, ROM-derived). They are melonDS savestates; the Windows melonDS app can load them too
(File → Load state from file) as long as the same ROM is loaded.
