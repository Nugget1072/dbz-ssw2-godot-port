# Release notes — draft for the GitHub release

Text of the GitHub release (edit the version / date; v1.0 had no "What's new" section; v2.0 = parts 46-49). Attach the zip from `local/release/` (HANDOFF part 44: exe + dll +
the three texts, written with Python's zipfile; not in git).

---

## DBZ Supersonic Warriors 2 — Godot port v2.0

A faithful PC port of *Dragon Ball Z: Supersonic Warriors 2* (Nintendo DS, European cartridge), plus optional
extras. **Bring your own ROM**: the download contains no game data.

### What's new in v2.0
- **About ten times faster.** The translated game now runs as compiled C++ with identical results down to the last
  RAM byte (checked against the reference version over every mode, cheat, effect and all 15 stages). Full 60 fps on
  the Steam Deck, starts in about a second. The PERFORMANCE setting is gone: it is no longer needed.
- **Safe save / settings / records files**: written so a crash or full disk never leaves half a file; an unreadable
  file is kept as NAME.bak; if the game folder is read-only everything goes to `%APPDATA%\DBZSSW2Port`.
- **WINDOW SIZE** 1X-4X, sizes that don't fit your screen are dimmed; an unconfirmed size no longer sticks.
- **Records show the difficulty** (Easy / Normal / Hard) they were set on.
- **Controller unplugged** during a local battle: the battle pauses until it is back (or START goes on without it).
- Cheat fixes: DRAGON BALL HUNT / BOMB RAIN with STAGE SHUFFLE, damage numbers show the HP really lost, ONE-HIT KO /
  HARD MODE apply to the fighters' hits only, the port's hazards respect Z-VANISH, RANDOM CHARACTERS after a reset.
- LAN: a CHAOS SHUFFLE desync fixed, damaged or unexpected network messages are ignored, a third PC is turned away,
  clearer CONNECTION LOST timing.
- Fewer hitches (effects, EPIC MODE, DRAGON BALL HUNT), a rare crash on closing fixed. Full list: `BUGFIXES.txt`
  (parts 46-48).

### Install
1. Unpack `DBZ_SSW2_Port_v2.0_windows.zip` anywhere (Windows 10/11 x64; Steam Deck / Linux: run the exe with Proton).
   (The same files are also offered one by one: put the exe, the DLL and the .txt files in one folder.)
2. Put your own dump of the European cartridge (game code ADBP, any file name) next to `DBZ_SSW2_Port.exe`.
3. Run `DBZ_SSW2_Port.exe`. Everything is unlocked. Controls and all options: `README.txt`.

### Highlights
- The whole original game: Story, Z-Battle, Maximum, Free Battle, Practice, Data File — the original program and sound
  driver, checked frame by frame against melonDS.
- Settings in the game's own menu style: window size / full screen, smooth motion up to 240 fps, key and gamepad
  remapping, gamepad mouse cursor, volume, jukebox, camera zoom, detailed shadows, auto skip, damage numbers, input display,
  hitboxes.
- New gamemodes: ALL-STAR, ENDLESS, BOSS RUSH, TOURNAMENT, with records.
- Local multiplayer (two players on one PC) and LAN play.
- 32 cheats (ULTRA INSTINCT, TIME SKIP, Z-VANISH, RANDOMIZER, BODY CHANGE, HOT POTATO, SMASH KNOCKBACK, DRAGON BALL
  HUNT, …) and three pages of "weird" picture / text effects (Game Boy, CRT TV, mirror mode, EPIC MODE, …).
- Fixes for bugs of the original game (`BUGFIXES.txt`).

### Known limitations
- The DS wireless VS mode needs a second DS; the port's LAN mode replaces it.
- A few texels differ from a real DS on scaled / rotated 3D quads; screens that load many files can hitch briefly.
- No lag frames while loading (the original drops some).

License: the port's own code is MIT (`LICENSE.txt`); third-party parts of the exe: `THIRD_PARTY_NOTICES.txt`. The game
itself is not included and not covered. Not affiliated with or endorsed by the game's developer or publishers or the
*Dragon Ball* rights holders.
