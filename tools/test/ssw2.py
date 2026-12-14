#!/usr/bin/env python3
"""ssw2.py - test harness for the DBZ SSW2 Godot port (Windows, the bundled Python 3.14; stdlib only).

Written in part 35 so Claude Code (or a person) can run every routine check from inside SupersonicMain.
Run from anywhere:  python tools/test/ssw2.py <command> ...
On Windows with the bundled Python:  tools\\Python3.14.8\\python.exe tools\\test\\ssw2.py <command> ...

Commands
  env                         show the detected Godot / ROM / save / output paths
  parse FILE...               parse-check GDScript files (res:// paths or paths under the project)
  import                      re-import the project (needed after adding a class file)
  run NAME [opts] [-- FLAGS]  play the game with scripted inputs and captures -> local/runs/NAME/ (+ NAME.log)
        --every N --from F --to T   capture every N frames from F to T (quits after T)
        --inputs "F:Key:len,..."     input script (see docs/DEBUG_FLAGS.md "inputs=")
        --battle                     prepend the standard Free Battle path (Goku vs Goku, control from ~4540)
        --cfg FILE                   settings file (default: a fresh one per run, so your settings.cfg is not used)
        --headless                   no window / no captures (logic-only runs, fastest)
  offcheck [--battle] [--intro] [--tag TAG]
                              the off-identity check every change must pass (both parts when no option is given):
                              battle = 21 PNGs (frames 4300..5300 step 50) + the `CHT f` lines up to frame 5300,
                              intro = 221 PNGs (frames 10..2210 step 10). The CHT lines are machine-independent;
                              PNGs are compared with the baselines of the same machine/GPU (TAG, default = this OS).
  baseline [--tag TAG]        record the baselines from the CURRENT code (do it once on a known-good state, before
                              changing anything) -> local/baselines/TAG/
  pngdiff DIR_A DIR_B         pixel-compare same-named p<frame>.png captures of two runs
  melon OUTDIR CMD... [--state FILE.mst]
                              the original game in melonDS 1.1 (frame-exact headless core, tools/melonds-headless/,
                              RTC frozen like the port's runs): to:F run:N p:KEY[+KEY][:N] t:X:Y[:N] s:NAME
                              (press: / touch: / shot: = the Pilot's names for p: / t: / s:)
                              seq:N:COUNT[:FIRST[:PREFIX]] (COUNT x: run N, shot r<i>) w:ADDR:VAL16 save:FILE hp
                              ko:N:EVERY win:N[:KEY] sheet:a,b,c  -> OUTDIR/NAME.png
  match REFDIR PORTDIR [--start N] [--quiet]
                              pair each port capture p<N>.png with the closest melonDS shot r<i>.png (the original
                              has lag frames) and print the differing pixels + a MATCH summary line
  stagecmp UP RIGHT NAME      one stage (UP / RIGHT presses on the stage select) in melonDS and in the port, battle
                              intro every 6th frame, matched (part 9: Korin = 2 0, median 26.4 k px)
  barcheck DIR [--top 362 --bottom 379]
                              the scrolling MODE SELECT bar's borders in a capture (frames 2440-2560 of mode select)
  lockstep REFDIR [--frames N] [--sav FILE] [FLAGS]
                              the translated game against melonDS RAM dumps (tools/melonds-headless/lockstep_ref.py)
  export [--full]             export the Windows release build into finished/ and copy README / BUGFIXES; the export
                              carries shells of scripts/gen/ds_game*.gd (part 46: the game runs as C++; the full files
                              are restored afterwards), --full keeps the GDScript bodies
  bench NAME [--mask HEX] [--exe] [--shell] [--runs N] [--flags "a b"]
                              CPU cost per game frame (part 46): the hashcheck "fight" scenario headless, uncapped,
                              `turbo perf`; prints menus / fight averages (ms per game frame) and the slowest frame from
                              the PERF lines. --mask F0000 = pinned to 4 E-cores (the Steam Deck stand-in of the round-2
                              audit; x1.5 for a Deck guess), --exe = the exported finished/ build instead of the editor.
  realtime NAME [--scenario fight] [--mask HEX] [--exe] [--flags "a b"]
                              the audit's real-time criteria (part 46): a hashcheck scenario windowed at normal speed
                              with default settings and `perflog`; prints every 5 s window (shown fps, game frames/s,
                              slowest frame, game-thread `run` time) and a REALTIME summary line (first window skipped)
  cppdiff SCENARIO [--near F] [--span N]
                              differential runner of the C++ build (part 46): plays a hashcheck scenario as the
                              GDScript build (cpp=0) and as the C++ build with a state hash every frame (from F-N to F,
                              F = the scenario's first differing checkpoint if not given), reports the first differing
                              frame and the main-RAM ranges that differ after it.
  cppsweep [--only a,b,c_*] [--frames N] [--every N]
                              part 48 (audit round 3): every addition on its own (32 cheats, 16 effects, shadows, zoom,
                              TOURNAMENT, local MP, each of the 15 stages) as the C++ build and as cpp=0 in parallel;
                              CPPSWEEP: PASS = all identical (about 60 s per configuration; after runtime / native changes)
  difflong [--frames N] [--every N] [--only a,b]
                              the C++ build against the GDScript reference (cpp=0), two instances in parallel, over
                              N frames (default 50,000) per LONG scenario; DIFFLONG: PASS = all state hashes identical
  hashcheck [--record] [--only a,b] [--every N] [--flags "a b"] [--shell]
                              the exactness check of performance work (part 46): plays the SCENARIOS below headless
                              (`turbo pipeline=0 ramhash=N`) and compares their STATEHASH lines (whole machine + audio)
                              with local/baselines/hash/<scenario>.txt; --record writes those baselines (from the
                              CURRENT code: record before changing anything). Machine- and GPU-independent.
                              --shell: with the export shells in place of scripts/gen/ds_game*.gd (restored after).
  clip RUN --from F --to T --out FILE.mp4 [--scale 3] [--crf 18] [--top]
                              MP4 (H.264 + AAC) of a `run --every 1` capture: frames F..T with their part of the run's
                              audio.wav, nearest-neighbour scaled (--top: upper screen only). Needs ffmpeg (PATH or
                              FFMPEG=). Showcase videos: docs/TESTING.md "Showcase videos".

Everything this tool writes goes under local/ (git-ignored: captures are ROM-derived pictures).
Environment overrides: GODOT (Godot 4.7.2 binary; on Windows the *_console.exe), ROM, SAV, SSW2_OUT.
"""
import os, sys, subprocess, shutil, glob, zlib, struct, time, platform, argparse, contextlib, json, re

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pngio import read_png, diff_px, Img, sheet   # noqa: E402

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(REPO, "GodotGame", "new-game-project")
LOCAL = os.environ.get("SSW2_OUT", os.path.join(REPO, "local"))
IS_WIN = os.name == "nt"

# The Free Battle path used by every battle baseline (mode select -> Free Battle -> Goku vs Goku -> fight).
BATTLE_PATH = ("2141:Start:4,2396:T128/120:6,2560:Right:4,2590:Right:4,2620:Down:4,2660:A:4,2810:A:4,2870:Start:4,"
               "2960:A:4,3020:A:4,3080:Start:4,3170:A:4,3330:A:4")
BATTLE_ACTIONS = ("4300:A:4,4400:B:4,4500:B:40,4600:X:4,4700:Y:4,4800:L:40,4900:R:40,5000:Select:4,5100:Start:4,"
                  "5200:Start:4,5300:Right:20,5400:X:30,5500:R+A:4,5600:R+B:4,5700:R+Y:4,5800:Up+Y:4,5900:Down+Y:4")
RTC = "rtc=2026-01-01T12:00:00"


def default_tag():
    return "windows" if IS_WIN else ("linux-llvmpipe" if not os.environ.get("SSW2_GPU") else "linux-gpu")


def find_godot():
    g = os.environ.get("GODOT")
    if g:
        return g
    if IS_WIN:
        d = os.path.join(REPO, "tools", "Godot_v4.7.2-stable_win64.exe")
        for n in ("Godot_v4.7.2-stable_win64_console.exe", "Godot_v4.7.2-stable_win64.exe"):
            if os.path.exists(os.path.join(d, n)):
                return os.path.join(d, n)
    return shutil.which("godot") or shutil.which("godot4") or "godot"


def find_rom():
    r = os.environ.get("ROM")
    if r:
        return r
    c = sorted(glob.glob(os.path.join(REPO, "finished", "*.nds")))
    return c[0] if c else ""


def find_sav():
    s = os.environ.get("SAV")
    if s:
        return s
    p = os.path.join(PROJ, "data", "save100.sav")
    return p if os.path.exists(p) else ""


def godot_cmd(windowed=True):
    cmd = [find_godot(), "--path", PROJ]
    if not windowed:
        cmd.insert(1, "--headless")
    elif not IS_WIN:
        cmd += ["--rendering-driver", "opengl3"]
        if not os.environ.get("DISPLAY") and shutil.which("xvfb-run"):
            cmd = ["xvfb-run", "-a"] + cmd
    return cmd


def run_game(name, every=0, frm=1, to=0, inputs="", flags=(), cfg=None, headless=False, quit_at=None, timeout=3600,
             fast=False):
    if not os.path.isdir(os.path.join(PROJ, ".godot")):      # first run on this machine: import the project once
        subprocess.run(godot_cmd(False) + ["--import"], cwd=PROJ)
    os.makedirs(os.path.join(LOCAL, "runs"), exist_ok=True)
    d = os.path.join(LOCAL, "runs", name)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    rom, sav = find_rom(), find_sav()
    if not rom:
        sys.exit("no ROM found: put the user's dump in finished/ (any .nds name) or set ROM=")
    tmp_sav = d + ".sav"
    if sav:
        shutil.copy(sav, tmp_sav)
        os.chmod(tmp_sav, 0o644)
    args = ["nds=" + rom, "sav=" + tmp_sav, "save=" + tmp_sav, RTC, "qolcfg=" + (cfg or d + ".cfg")]
    if every and to and not headless:
        args += ["capture=" + d, "cap_every=%d" % every, "cap_from=%d" % frm, "cap_to=%d" % to]
    if quit_at or (headless and to):
        args.append("quit_at=%d" % (quit_at or to))
    if inputs:
        args.append("inputs=" + inputs)
    args += list(flags)
    # fast: --fixed-fps 60 = Godot frames as fast as the CPU allows (with `turbo`: one game frame each)
    cmd = godot_cmd(not headless) + (["--fixed-fps", "60"] if fast else []) + ["res://scenes/GameDS.tscn", "--"] + args
    t0 = time.time()
    with open(d + ".log", "w", encoding="utf-8", errors="replace") as log:
        try:
            subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, timeout=timeout, cwd=PROJ)
        except subprocess.TimeoutExpired:
            log.write("\nssw2.py: TIMEOUT after %d s\n" % timeout)
    if os.path.exists(tmp_sav):
        os.remove(tmp_sav)
    n = len(glob.glob(os.path.join(d, "p*.png")))
    errs = [l.rstrip() for l in open(d + ".log", encoding="utf-8", errors="replace")
            if "SCRIPT ERROR" in l or "Parse Error" in l or "game stopped" in l][:10]
    print("%s: %d captures, %.0f s, log %s.log" % (name, n, time.time() - t0, d))
    for e in errs:
        print("  " + e)
    return d


# ---- PNG decoding (stdlib only: tools/test/pngio.py) ------------------------------------------------------------
def png_pixels(path):
    return read_png(path)


def same_png(a, b):
    if open(a, "rb").read() == open(b, "rb").read():
        return 0
    wa, ha, pa = read_png(a)
    wb, hb, pb = read_png(b)
    if (wa, ha) != (wb, hb):
        return -1
    return diff_px(pa, pb, wa)


def cmp_dirs(a, b, frames=None):
    names = sorted(os.path.basename(p) for p in glob.glob(os.path.join(b, "p*.png")))
    if frames is not None:
        names = ["p%d.png" % f for f in frames]
    same, diff, missing = 0, [], []
    for n in names:
        pa, pb = os.path.join(a, n), os.path.join(b, n)
        if not (os.path.exists(pa) and os.path.exists(pb)):
            missing.append(n); continue
        d = same_png(pa, pb)
        if d == 0: same += 1
        else: diff.append((n, d))
    return same, diff, missing


def cht_lines(log, upto=5300):
    out = []
    for l in open(log, encoding="utf-8", errors="replace"):
        if l.startswith("CHT f"):
            try:
                f = int(l.split()[1][1:])
            except ValueError:
                continue
            if f <= upto:
                out.append(l.rstrip("\n"))
    return out


# ---- the standard runs ------------------------------------------------------------------------------------------------
BATTLE_FRAMES = list(range(4300, 5301, 50))
INTRO_FRAMES = list(range(10, 2211, 10))


def battle_run(name):
    return run_game(name, every=50, frm=4300, to=5300, quit_at=5301, inputs=BATTLE_PATH + "," + BATTLE_ACTIONS,
                    flags=["cheatdbg", "cheats=infinite_health"])


def intro_run(name):
    return run_game(name, every=10, frm=10, to=2210)


def cmd_baseline(a):
    dst = os.path.join(LOCAL, "baselines", a.tag)
    os.makedirs(dst, exist_ok=True)
    d = battle_run("baseline_battle")
    shutil.rmtree(os.path.join(dst, "battle"), ignore_errors=True)
    shutil.copytree(d, os.path.join(dst, "battle"))
    open(os.path.join(dst, "battle_cht.txt"), "w").write("\n".join(cht_lines(d + ".log")) + "\n")
    d = intro_run("baseline_intro")
    shutil.rmtree(os.path.join(dst, "intro"), ignore_errors=True)
    shutil.copytree(d, os.path.join(dst, "intro"))
    print("baselines recorded in", dst)


def cmd_offcheck(a):
    both = not a.battle and not a.intro
    base = os.path.join(LOCAL, "baselines", a.tag)
    ok = True
    if a.battle or both:
        d = battle_run("off_battle")
        same, diff, miss = cmp_dirs(d, os.path.join(base, "battle"), BATTLE_FRAMES)
        print("battle PNGs: %d/%d identical%s" % (same, len(BATTLE_FRAMES), "" if not diff else "  DIFF " + str(diff[:8])))
        if miss:
            print("  missing:", miss[:5], "(no baseline for tag %s? run `baseline --tag %s` on a known-good state)" % (a.tag, a.tag))
        ok &= same == len(BATTLE_FRAMES)
        mine = cht_lines(d + ".log")
        ref_file = None
        for t in [a.tag] + [os.path.basename(p) for p in glob.glob(os.path.join(LOCAL, "baselines", "*"))]:
            f = os.path.join(LOCAL, "baselines", t, "battle_cht.txt")
            if os.path.exists(f):
                ref_file = f; break
        if ref_file:
            ref = [l for l in open(ref_file).read().splitlines() if l]
            first = next((i for i, (x, y) in enumerate(zip(mine, ref)) if x != y), None)
            if mine == ref:
                print("CHT lines: %d identical (%s)" % (len(ref), ref_file))
            else:
                ok = False
                print("CHT lines DIFFER (%d vs %d), first difference at line %s" % (len(mine), len(ref), first))
                if first is not None:
                    print("  mine:", mine[first]); print("  ref: ", ref[first])
        else:
            ok = False; print("no battle_cht.txt baseline found")
    if a.intro or both:
        d = intro_run("off_intro")
        same, diff, miss = cmp_dirs(d, os.path.join(base, "intro"), INTRO_FRAMES)
        print("intro PNGs: %d/%d identical%s" % (same, len(INTRO_FRAMES), "" if not diff else "  DIFF " + str(diff[:8])))
        ok &= same == len(INTRO_FRAMES)
    print("OFF-IDENTITY:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


def cmd_parse(a):
    files = [f if f.startswith("res://") else "res://" + os.path.relpath(os.path.abspath(f), PROJ).replace("\\", "/")
             for f in a.files]
    return subprocess.run(godot_cmd(False) + ["--script", "res://parsecheck.gd", "--"] + files, cwd=PROJ).returncode


# part 46 (audit P-11): the exported game runs the translated code only as C++, so the export carries "shells" of the
# two generated GDScript files (decomp/tools/gd2cpp.py --shell: the class with only the names hand-written GDScript uses)
# instead of their 8.6 MB of bodies (7 s and 1.5 GB to compile at start-up). shell_swap() puts them in place and always
# restores the full files (also after an interrupted run: _shell_restore at start-up of this tool).
GEN = os.path.join(PROJ, "scripts", "gen")
SHELL_BAK = os.path.join(LOCAL, "shell_backup")
SHELL_FILES = ("ds_game.gd", "ds_game7.gd")


def _shell_restore():
    for n in SHELL_FILES:
        b = os.path.join(SHELL_BAK, n)
        if os.path.exists(b):
            shutil.copy(b, os.path.join(GEN, n))
            os.remove(b)
            print("restored the full scripts/gen/%s" % n)


@contextlib.contextmanager
def shell_swap(on=True):
    if not on:
        yield
        return
    _shell_restore()
    tool = os.path.join(REPO, "decomp", "tools", "gd2cpp.py")
    out = os.path.join(LOCAL, "shell")
    sc = os.path.join(PROJ, "scripts")
    refs9 = ",".join(os.path.join(sc, d) for d in ("core", "game", "qol"))
    for src, extra, refs in (("ds_game.gd", [], refs9), ("ds_game7.gd", ["--arm7", "--chunks", "4"], os.path.join(sc, "core"))):
        subprocess.run([sys.executable, tool, os.path.join(GEN, src), os.path.join(out, "gen_" + src[:-3])] + extra +
                       ["--refs", refs, "--shell", os.path.join(out, src)], check=True, stdout=subprocess.DEVNULL)
    os.makedirs(SHELL_BAK, exist_ok=True)
    for n in SHELL_FILES:
        shutil.copy(os.path.join(GEN, n), os.path.join(SHELL_BAK, n))
    try:
        for n in SHELL_FILES:
            shutil.copy(os.path.join(out, n), os.path.join(GEN, n))
        print("scripts/gen/%s: export shells in place" % " + ".join(SHELL_FILES))
        yield
    finally:
        _shell_restore()


def cmd_export(a):
    os.makedirs(os.path.join(REPO, "finished"), exist_ok=True)   # part 37: a fresh git clone has no finished/
    if not find_sav():
        print("WARNING: GodotGame/new-game-project/data/save100.sav is missing (it is not in git): the exe will be built "
              "without the completed save (new players start with an empty save)")
    with shell_swap(not a.full):
        r = subprocess.run(godot_cmd(False) + ["--import"], cwd=PROJ).returncode
        r = subprocess.run(godot_cmd(False) + ["--export-release", "Windows Desktop"], cwd=PROJ).returncode or r
    subprocess.run(godot_cmd(False) + ["--import"], cwd=PROJ)   # the editor's caches back on the full files
    for s, t in (("docs/PLAYER_README.txt", "README.txt"), ("docs/BUGFIXES.txt", "BUGFIXES.txt"), ("LICENSE", "LICENSE.txt"),
                 ("docs/THIRD_PARTY_NOTICES.txt", "THIRD_PARTY_NOTICES.txt")):
        shutil.copy(os.path.join(REPO, *s.split("/")), os.path.join(REPO, "finished", t))
    print("export finished with code", r, "->", os.path.join(REPO, "finished"))
    return r


def _spam(start, end, step, key, hold=3):
    return ",".join("%d:%s:%d" % (f, key, hold) for f in range(start, end, step))


# hashcheck scenarios (part 46): name -> (last frame, inputs, flags). Inputs / flags are fixed forever once baselines
# exist; add new scenarios instead of changing these.
_FIGHT_ACTS = BATTLE_ACTIONS + ",6000:X+A:8,6200:R:60,6300:L:30,6400:Y:4,6412:Y:4,6424:Y:4"
_MASH = ",".join([_spam(4200, 9000, 12, "Y", 3), _spam(4206, 9000, 60, "A", 3), _spam(4400, 9000, 400, "X+A", 8),
                  _spam(4600, 9000, 500, "R+B", 4), _spam(4800, 9000, 700, "R", 60)])
# fixed seeds of every cheat's random numbers (part 48, T-02: rcseed = RANDOM CHARACTERS / STAGE, musseed = MUSIC)
_SEEDS = ["shufseed=3", "stgseed=3", "bombseed=3", "gdseed=3", "hpseed=3", "rzseed=3", "tsseed=3", "dbseed=3",
          "zvseed=3", "rcseed=3", "musseed=3"]
CHEATS = ["no_cooldown", "infinite_health", "one_hit_ko", "infinite_ki", "ki_homing", "same_characters",
          "boss_characters", "random_characters", "infinite_assists", "assist_spam", "random_music", "character_shuffle",
          "chaos_shuffle", "stage_shuffle", "triple_ki", "attack_spam", "hard_mode", "random_stage", "green_demon",
          "bomb_rain", "ultra_instinct", "randomizer", "flightless", "smash_knockback", "hot_potato", "ricochet_ki",
          "vampire", "time_skip", "dragon_balls", "nondirectional", "z_vanish", "body_change"]
WEIRD = ["bevel", "fuzzy", "epic", "fiddle", "blood", "after", "gameboy", "mirror", "flashy", "shake", "confetti",
         "dmgnum", "rainbow", "inputs", "crt", "hitbox"]
SCENARIOS = {
    "intro": (2300, "100:Right:1", []),
    "fight": (6600, BATTLE_PATH + "," + _FIGHT_ACTS, []),
    "cheats": (6600, BATTLE_PATH + "," + _FIGHT_ACTS, ["cheats=character_shuffle,bomb_rain,ultra_instinct,vampire,"
                                                       "body_change,hot_potato,ricochet_ki,assist_spam,infinite_ki",
                                                       "weird=blood,after,dmgnum,confetti,flashy,hitbox", "shufseed=3"]),
    "allstar": (9000, BATTLE_PATH + "," + _MASH, ["allstar=1", "asp1=0,6,1", "asmseed=4"]),
    "bossrush": (9000, BATTLE_PATH + "," + _MASH, ["allstar=1", "bossrush=1", "brstart=15", "asp1=24,0,6", "asmseed=4"]),
    "endless": (9000, BATTLE_PATH + "," + _MASH, ["allstar=1", "endless=1", "esseed=7", "asmseed=4"]),
    # part 48 (audit round 3, T-01): every stage once (STAGE SHUFFLE moves the fight every 600 battle frames, in
    # stglist order); player 1 only flies / guards, INFINITE HEALTH, so nobody is KO'd before the last stage
    "stages": (14200, BATTLE_PATH + "," + _spam(4300, 14200, 300, "R", 40) + "," + _spam(4450, 14200, 300, "Up", 20),
               ["cheats=stage_shuffle,infinite_health", "stglist=" + ",".join(str(s) for s in range(15)), "stgseed=3"]),
    # part 48 (T-01): the rest of the additions (the cheats above + these two groups = all 32 cheats)
    "cheats2": (6600, BATTLE_PATH + "," + _MASH, ["cheats=no_cooldown,ki_homing,boss_characters,same_characters,"
                                                  "infinite_assists,triple_ki,attack_spam,hard_mode,green_demon,flightless,"
                                                  "smash_knockback,nondirectional,z_vanish,one_hit_ko"] + _SEEDS),
    "cheats3": (6600, BATTLE_PATH + "," + _MASH, ["cheats=random_characters,random_stage,random_music,chaos_shuffle,"
                                                  "time_skip,dragon_balls,randomizer,infinite_health"] + _SEEDS),
    "weird": (6600, BATTLE_PATH + "," + _MASH, ["weird=" + ",".join(WEIRD), "shadows=1", "zoom=0"]),
    "tournament": (6600, BATTLE_PATH + "," + _MASH, ["allstar=1", "tournament=1", "tnseed=5"]),
    "mp": (6600, BATTLE_PATH + "," + _MASH, ["mp=1", "mpbattle=1", "mpseed=3"]),
}


def cmd_hashcheck(a):
    with shell_swap(a.shell):
        return _hashcheck(a)


def _hashcheck(a):
    names = a.only.split(",") if a.only else list(SCENARIOS)
    bdir = os.path.join(LOCAL, "baselines", "hash")
    os.makedirs(bdir, exist_ok=True)
    bad = 0
    for n in names:
        to, inputs, flags = SCENARIOS[n]
        d = run_game("hash_" + n, to=to, inputs=inputs, headless=True, fast=True,
                     flags=["turbo", "pipeline=0", "ramhash=%d" % a.every] + flags + a.flags.split())
        lines = [l.rstrip() for l in open(d + ".log", encoding="utf-8", errors="replace") if l.startswith("STATEHASH ")]
        ref = os.path.join(bdir, n + ".txt")
        if a.record:
            open(ref, "w", encoding="utf-8").write("\n".join(lines) + "\n")
            print("%s: recorded %d hashes -> %s" % (n, len(lines), ref))
            continue
        if not os.path.exists(ref):
            print("%s: no baseline (run hashcheck --record on the reference code first)" % n)
            bad += 1
            continue
        old = [l.rstrip() for l in open(ref, encoding="utf-8") if l.strip()]
        first = next((i for i in range(min(len(old), len(lines))) if old[i] != lines[i]), None)
        if first is None and len(old) == len(lines) and lines:
            print("%s: %d/%d state hashes identical" % (n, len(lines), len(old)))
        else:
            bad += 1
            where = old[first].split()[1] if first is not None else "length %d vs %d" % (len(lines), len(old))
            print("%s: DIFFERENT (first at %s; %d vs %d hashes)" % (n, where, len(lines), len(old)))
    if not a.record:
        print("HASHCHECK: %s" % ("PASS" if bad == 0 else "FAIL (%d scenario(s))" % bad))
    return 1 if bad else 0



# part 46 (audit acceptance, phase 1): the C++ build against the GDScript reference (cpp=0) over a long run per
# scenario: the scenario's own inputs, then its mashing continued to --frames; two instances in parallel
LONG = {
    "fight": (BATTLE_PATH + "," + _FIGHT_ACTS, []),
    "allstar": (BATTLE_PATH, ["allstar=1", "asp1=0,6,1", "asmseed=4"]),
    "bossrush": (BATTLE_PATH, ["allstar=1", "bossrush=1", "brstart=15", "asp1=24,0,6", "asmseed=4"]),
    "endless": (BATTLE_PATH, ["allstar=1", "endless=1", "esseed=7", "asmseed=4"]),
}


def _mash(f0, to):
    return ",".join([_spam(f0, to, 12, "Y", 3), _spam(f0 + 6, to, 60, "A", 3), _spam(f0 + 200, to, 400, "X+A", 8),
                     _spam(f0 + 400, to, 500, "R+B", 4), _spam(f0 + 600, to, 700, "R", 60)])


def _sweep_list():
    """part 48 (audit round 3, T-01): every addition on its own (name -> flags)"""
    L = [("base", [])]
    L += [("c_" + c, ["cheats=" + c] + _SEEDS) for c in CHEATS]
    L += [("w_" + w, ["weird=" + w]) for w in WEIRD]
    L += [("shadows", ["shadows=1"]), ("zoom0", ["zoom=0"]), ("zoom4", ["zoom=4"])]
    L += [("tournament", ["allstar=1", "tournament=1", "tnseed=5"]), ("mp", ["mp=1", "mpbattle=1", "mpseed=3"])]
    L += [("stage%d" % st, ["cheats=stage_shuffle,infinite_health", "stglist=%d,%d" % (st, (st + 7) % 15), "stgseed=3"])
          for st in range(15)]
    return L


def cmd_cppsweep(a):
    """each addition (_sweep_list) as the C++ build and as the GDScript reference (cpp=0), two instances in parallel;
    CPPSWEEP: PASS = every state hash identical"""
    import threading
    L = _sweep_list()
    if a.only:
        keep = a.only.split(",")
        L = [x for x in L if x[0] in keep or any(x[0].startswith(k.rstrip("*")) for k in keep if k.endswith("*"))]
    bad = []
    for n, fl in L:
        logs = {}

        def one(mode):
            logs[mode] = run_game("sweep_%s_%s" % (n, mode), to=a.frames, inputs=BATTLE_PATH + "," + _mash(4200, a.frames),
                                  headless=True, fast=True,
                                  flags=["turbo", "pipeline=0", "ramhash=%d" % a.every, "cpp=" + mode] + fl)
        ts = [threading.Thread(target=one, args=(m,)) for m in ("0", "1")]
        for t in ts:
            t.start()
        for t in ts:
            t.join()
        h = {m: [l.split()[:3] for l in open(logs[m] + ".log", encoding="utf-8", errors="replace") if l.startswith("STATEHASH ")]
             for m in logs}
        first = next((i for i in range(min(len(h["0"]), len(h["1"]))) if h["0"][i] != h["1"][i]), None)
        if first is None and len(h["0"]) == len(h["1"]) and h["0"]:
            print("%-22s %d/%d identical" % (n, len(h["1"]), len(h["0"])))
        else:
            bad.append(n)
            print("%-22s DIFFERENT (first at %s; %d vs %d hashes)" % (n, h["0"][first][1] if first is not None else "-",
                                                                   len(h["1"]), len(h["0"])))
    print("CPPSWEEP: %s" % ("PASS (%d configurations)" % len(L) if not bad else "FAIL: " + ",".join(bad)))
    return 1 if bad else 0


def cmd_difflong(a):
    import threading
    names = a.only.split(",") if a.only else list(LONG)
    bad = 0
    for n in names:
        inputs, flags = LONG[n]
        start = 6700 if n == "fight" else 4200
        f = os.path.join(LOCAL, "runs", "difflong_%s_inputs.txt" % n)
        os.makedirs(os.path.dirname(f), exist_ok=True)
        open(f, "w").write(_mash(start, a.frames))
        logs = {}

        def one(mode):
            logs[mode] = run_game("difflong_%s_%s" % (n, mode), to=a.frames, inputs=inputs, headless=True, fast=True,
                                  timeout=4 * 3600, flags=["turbo", "pipeline=0", "ramhash=%d" % a.every, "inputs_file=" + f,
                                                           "cpp=" + mode] + flags)
        ts = [threading.Thread(target=one, args=(m,)) for m in ("0", "1")]
        for t in ts:
            t.start()
        for t in ts:
            t.join()
        h = {m: [l.split()[:3] for l in open(logs[m] + ".log", encoding="utf-8", errors="replace") if l.startswith("STATEHASH ")]
             for m in logs}
        first = next((i for i in range(min(len(h["0"]), len(h["1"]))) if h["0"][i] != h["1"][i]), None)
        last = h["0"][-1][1] if h["0"] else "-"
        if first is None and len(h["0"]) == len(h["1"]) and h["0"]:
            print("%s: %d/%d state hashes identical (C++ vs GDScript, to %s)" % (n, len(h["1"]), len(h["0"]), last))
        else:
            bad += 1
            print("%s: DIFFERENT (first at %s; %d vs %d hashes)" % (n, h["0"][first][1] if first is not None else "-",
                                                                   len(h["1"]), len(h["0"])))
    print("DIFFLONG: %s" % ("PASS" if bad == 0 else "FAIL (%d scenario(s))" % bad))
    return 1 if bad else 0


def cmd_cppdiff(a):
    to, inputs, flags = SCENARIOS[a.scenario]
    near = a.near
    if not near:
        ref = os.path.join(LOCAL, "baselines", "hash", a.scenario + ".txt")
        run = os.path.join(LOCAL, "runs", "hash_" + a.scenario + ".log")
        old = [l.split()[1] for l in open(ref) if l.startswith("STATEHASH")]
        new = {l.split()[1]: l.split()[2] for l in open(run, encoding="utf-8", errors="replace") if l.startswith("STATEHASH")}
        refh = {l.split()[1]: l.split()[2] for l in open(ref) if l.startswith("STATEHASH")}
        near = next(int(f[1:]) for f in old if refh[f] != new.get(f))
    lo = max(1, near - a.span)
    dumps = ",".join(str(f) for f in range(lo, near + 1))
    logs = {}
    for mode in ("gd", "cpp"):
        d = os.path.join(LOCAL, "runs", "cppdiff_%s_%s" % (a.scenario, mode))
        os.makedirs(d, exist_ok=True)
        run_game("cppdiff_%s_%s" % (a.scenario, mode), to=near, inputs=inputs, headless=True, fast=True,
                 flags=["turbo", "pipeline=0", "ramhash=1", "ramhash_parts=%d" % lo, "snap=" + d, "dumpram=" + dumps] + flags + (["cpp=0"] if mode == "gd" else []))
        logs[mode] = {int(l.split()[1][1:]): l.split()[2] for l in open(d + ".log", encoding="utf-8", errors="replace") if l.startswith("STATEHASH")}
        logs[mode + "_dir"] = d
    first = next((f for f in range(lo, near + 1) if logs["gd"].get(f) != logs["cpp"].get(f)), None)
    if first is None:
        print("no difference between f%d and f%d" % (lo, near))
        return 0
    print("first differing frame: f%d" % first)
    for mode in ("gd", "cpp"):
        for l in open(logs[mode + "_dir"] + ".log", encoding="utf-8", errors="replace"):
            if l.startswith("STATEPARTS f%d " % first):
                print("  %-3s %s" % (mode, l.split(" ", 2)[2].strip()))
    for f in (first - 1, first):
        pa = os.path.join(logs["gd_dir"], "ram_%d.bin" % f)
        pb = os.path.join(logs["cpp_dir"], "ram_%d.bin" % f)
        if not (os.path.exists(pa) and os.path.exists(pb)):
            continue
        A, B = open(pa, "rb").read(), open(pb, "rb").read()
        rng = []
        i = 0
        while i < len(A):
            if A[i] != B[i]:
                j = i
                while j < len(A) and (A[j] != B[j] or (j + 8 < len(A) and A[j:j + 8] != B[j:j + 8])):
                    j += 1
                rng.append((i, j))
                i = j
            else:
                i += 1
        print("RAM after f%d: %d differing range(s)" % (f, len(rng)))
        for i, j in rng[:40]:
            print("  %08x-%08x  gd %s  cpp %s" % (0x02000000 + i, 0x02000000 + j, A[i:min(j, i + 16)].hex(), B[i:min(j, i + 16)].hex()))
    print("(ram_F.bin = main RAM 0x02000000-0x023FFFFF; the parts above say which other part differs)")
    return 1


def cmd_realtime(a):
    """Audit criteria in real time (part 46): a scenario windowed, default settings, V-Sync on, with `perflog`;
    reports every 5 s window's game speed / shown fps / slowest frame / game-thread time."""
    import re
    to, inputs, flags = SCENARIOS[a.scenario]
    d = os.path.join(LOCAL, "runs", "rt_%s" % a.name)
    rom, sav = find_rom(), find_sav()
    tmp_sav = d + ".sav"
    shutil.copy(sav, tmp_sav)
    os.chmod(tmp_sav, 0o644)
    args = ["nds=" + rom, "sav=" + tmp_sav, "save=" + tmp_sav, RTC, "qolcfg=" + d + ".cfg", "quit_at=%d" % to,
            "inputs=" + inputs, "perflog"] + flags + a.flags.split()
    if a.exe:
        exe = os.path.join(REPO, "finished", "DBZ_SSW2_Port.exe")
        cmd, cwd = [exe, "--"] + args, os.path.dirname(exe)
    else:
        cmd, cwd = godot_cmd(True) + ["res://scenes/GameDS.tscn", "--"] + args, PROJ
    if a.mask:
        cmd = ["cmd", "/c", "start", "/b", "/wait", "/affinity", a.mask] + cmd
    with open(d + ".log", "w", encoding="utf-8", errors="replace") as log:
        subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, timeout=3600, cwd=cwd)
    os.remove(tmp_sav)
    pat = re.compile(r"PERFLOG f(\d+) fps ([\d.]+) game ([\d.]+)/s .*?\| frame [\d.]+ p95 [\d.]+ max ([\d.]+) ms "
                     r"\| run ([\d.]+) max ([\d.]+)")
    rows = [tuple(float(x) for x in m.groups()) for m in map(pat.search, open(d + ".log", encoding="utf-8",
                                                                                 errors="replace")) if m]
    print("%-7s %6s %7s %9s %8s %8s" % ("frame", "fps", "game/s", "max ms", "run ms", "run max"))
    for r in rows:
        print("f%-6d %6.1f %7.2f %9.1f %8.2f %8.1f" % r)
    rows = rows[1:]   # the first window holds start-up
    if rows:
        print("REALTIME %s: game %.2f-%.2f /s, fps min %.1f, worst frame %.1f ms, run %.2f ms mean, run max %.1f ms" % (
            a.name, min(r[2] for r in rows), max(r[2] for r in rows), min(r[1] for r in rows),
            max(r[3] for r in rows), sum(r[4] for r in rows) / len(rows), max(r[5] for r in rows)))
    return 0


def cmd_bench(a):
    with shell_swap(a.shell):
        return _bench(a)


def _bench(a):
    import re
    to, inputs, flags = SCENARIOS["fight"]
    res = []
    for r in range(a.runs):
        d = os.path.join(LOCAL, "runs", "bench_%s_%d" % (a.name, r))
        rom, sav = find_rom(), find_sav()
        tmp_sav = d + ".sav"
        shutil.copy(sav, tmp_sav)
        os.chmod(tmp_sav, 0o644)
        args = ["nds=" + rom, "sav=" + tmp_sav, "save=" + tmp_sav, RTC, "qolcfg=" + d + ".cfg", "quit_at=%d" % to,
                "inputs=" + inputs, "turbo", "perf"] + flags + a.flags.split()
        if a.exe:
            exe = os.path.join(REPO, "finished", "DBZ_SSW2_Port.exe")
            cmd = [exe, "--headless", "--fixed-fps", "60", "--"] + args
            cwd = os.path.dirname(exe)
        else:
            cmd = godot_cmd(False) + ["--fixed-fps", "60", "res://scenes/GameDS.tscn", "--"] + args
            cwd = PROJ
        if a.mask:                                 # child processes inherit the affinity set at creation
            cmd = ["cmd", "/c", "start", "/b", "/wait", "/affinity", a.mask] + cmd
        t0 = time.time()
        with open(d + ".log", "w", encoding="utf-8", errors="replace") as log:
            subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, timeout=3600, cwd=cwd)
        if os.path.exists(tmp_sav):
            os.remove(tmp_sav)
        perf = {}
        for l in open(d + ".log", encoding="utf-8", errors="replace"):
            m = re.match(r"PERF frames (\d+): step ([\d.]+) ms \(slowest ([\d.]+)", l)
            if m:
                perf[int(m.group(1))] = (float(m.group(2)), float(m.group(3)))
        menu = [perf[f] for f in (1800, 2400, 3000) if f in perf]
        fight = [perf[f] for f in (4800, 5400, 6000) if f in perf]
        if not menu or not fight:
            print("run %d: no PERF lines (see %s.log)" % (r, d))
            continue
        res.append((sum(x[0] for x in menu) / len(menu), sum(x[0] for x in fight) / len(fight), max(x[1] for x in fight)))
        print("run %d: menus %.2f ms, fight %.2f ms, slowest fight frame %.1f ms (%.0f s)" % ((r,) + res[-1] + (time.time() - t0,)))
    if res:
        print("BENCH %s%s%s: menus %.2f  fight %.2f  slowest %.1f  (ms per game frame, mean of %d)" % (
            a.name, " exe" if a.exe else "", " mask " + a.mask if a.mask else "",
            sum(x[0] for x in res) / len(res), sum(x[1] for x in res) / len(res), max(x[2] for x in res), len(res)))
    return 0


DS_FPS = 59.8261                                       # the DS's frame rate (33.513982 MHz / 560190 cycles)


def cmd_clip(a):
    """MP4 (H.264 + AAC) of a `run --every 1` capture: frames FROM..TO + the matching part of its audio.wav."""
    ff = os.environ.get("FFMPEG") or shutil.which("ffmpeg")
    if not ff:
        sys.exit("ffmpeg not found: put it on PATH or set FFMPEG= (needs libx264 + aac)")
    d = a.run if os.path.isdir(a.run) else os.path.join(LOCAL, "runs", a.run)
    caps = sorted(int(os.path.basename(p)[1:-4]) for p in glob.glob(os.path.join(d, "p*.png")))
    if not caps or a.frm not in caps or a.to not in caps:
        sys.exit("%s: needs every-frame captures p%d..p%d.png (run --every 1)" % (d, a.frm, a.to))
    n = a.to - a.frm + 1
    vf = "scale=iw*%d:ih*%d:flags=neighbor" % (a.scale, a.scale)
    if a.top:
        vf = "crop=256:192:0:0," + vf
    cmd = [ff, "-y", "-loglevel", "error", "-framerate", str(DS_FPS), "-start_number", str(a.frm),
           "-i", os.path.join(d, "p%d.png")]
    wav = os.path.join(d, "audio.wav")
    if os.path.exists(wav):                            # audio.wav = every frame from 1 to the run's last one
        samples = (os.path.getsize(wav) - 44) // 4
        per = samples / float(caps[-1])
        cmd += ["-ss", "%.4f" % ((a.frm - 1) * per / 32768.0), "-t", "%.4f" % (n / DS_FPS), "-i", wav]
    cmd += ["-frames:v", str(n), "-vf", vf, "-c:v", "libx264", "-preset", "slow", "-crf", str(a.crf),
            "-pix_fmt", "yuv420p", "-movflags", "+faststart"]
    if os.path.exists(wav):
        cmd += ["-c:a", "aac", "-b:a", "160k", "-ar", "48000"]      # AAC has no 32768 Hz: resample
    out = os.path.abspath(a.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    r = subprocess.run(cmd + [out]).returncode
    print("clip %s: %d frames (%.1f s) -> %s (%.1f MB)" % (os.path.basename(d), n, n / DS_FPS, out,
          os.path.getsize(out) / 1e6 if os.path.exists(out) else 0))
    return r


# ---- melonDS 1.1 reference (frame-exact headless core: tools/melonds-headless/, part 49 on Windows) ---------------
def _mh():
    sys.path.insert(0, os.path.join(REPO, "tools", "melonds-headless"))
    import mh
    return mh


def melon_run(out, cmds, state=None, quiet=False):
    """Scripted run of the original game in melonDS; returns the emulator. Commands (see `melon`):
    to:F  run:N  p:KEY[+KEY][:FRAMES]  t:X:Y[:FRAMES]  s:NAME  seq:N:COUNT[:FIRST[:PREFIX]]  w:ADDR:VAL16
    save:STATE  hp  ko:N:EVERY  win:N[:KEY]  sheet:a,b,c"""
    mh = _mh()
    rom, sav = find_rom(), find_sav()
    if not rom:
        sys.exit("no ROM found: put the user's dump in finished/ (any .nds name) or set ROM=")
    e = mh.MH(rom, sav)
    if state:
        e.load_state(state)
    os.makedirs(out, exist_ok=True)

    def shot(name):
        e.screens().save(os.path.join(out, name + ".png"))
        if not quiet:
            print("shot", name, e.frame)

    def w16(a, v):
        e.lib.mh_write8(a, v & 0xFF); e.lib.mh_write8(a + 1, (v >> 8) & 0xFF)
    team = lambda k: 0x021075C8 + k * 0x8E8          # fighter team records (DATA_NOTES): +0x24A = HP
    alias = {"press": "p", "hold": "p", "touch": "t", "shot": "s"}   # the Pilot's / old mhs.py command names
    for c in cmds:
        p = c.split(":")
        p[0] = alias.get(p[0], p[0])
        if p[0] == "to":
            e.run(max(0, int(p[1]) - e.frame))
        elif p[0] == "run": e.run(int(p[1]))
        elif p[0] == "p": e.press(p[1].split("+"), int(p[2]) if len(p) > 2 else 4)
        elif p[0] == "t": e.touch(int(p[1]), int(p[2]), int(p[3]) if len(p) > 3 else 6)
        elif p[0] == "s": shot(p[1])
        elif p[0] == "seq":                         # seq:N:COUNT[:FIRST[:PREFIX]] = COUNT x (run N, shot PREFIX<i>)
            n, cnt = int(p[1]), int(p[2])
            first = int(p[3]) if len(p) > 3 else 1
            pre = p[4] if len(p) > 4 else "r"
            for i in range(first, first + cnt):
                e.run(n); e.screens().save(os.path.join(out, "%s%d.png" % (pre, i)))
            if not quiet:
                print("seq %s%d..%s%d at frame %d" % (pre, first, pre, first + cnt - 1, e.frame))
        elif p[0] == "w": w16(int(p[1], 16), int(p[2]))
        elif p[0] == "save": e.save_state(p[1])
        elif p[0] == "hp":
            print("HP", e.frame, [(k, e.u8(team(k) + 0x1A), e.s16(team(k) + 0x24A)) for k in range(8)],
                  hex(e.u32(0x020DE3D0)))
        elif p[0] == "ko":                          # ko:N:EVERY: N frames, enemy HP zeroed every EVERY frames + A
            n, ev, t = int(p[1]), int(p[2]), 0
            while t < n:
                if e.s16(team(1) + 0x24A) > 0: w16(team(1) + 0x24A, 0)
                e.press(["A"], 4); e.run(ev - 4); t += ev
        elif p[0] == "win":                         # win:N[:KEY]: enemy HP 1, ours full, KEY (B) pressed
            n, key, t = int(p[1]), (p[2] if len(p) > 2 else "B"), 0
            while t < n:
                if e.s16(team(1) + 0x24A) > 1: w16(team(1) + 0x24A, 1)
                w16(team(0) + 0x24A, 0x2968)
                e.press([key], 3); e.run(9); t += 12
        elif p[0] == "sheet":
            sheet([Img.open(os.path.join(out, n + ".png")) for n in p[1].split(",")]).save(os.path.join(out, "sheet.png"))
        else:
            sys.exit("melon: unknown command " + c)
    return e


def _num(path):
    return int(re.findall(r"\d+", os.path.basename(path))[0])


def match_dirs(refdir, portdir, start=1, window=400, accept=2000, show=True):
    """Pairs each port capture p<N>.png with the closest melonDS shot r<i>.png (monotonic search: the original has
    lag frames while loading, the port does not). Returns [(N, i, differing pixels)]."""
    refs = {_num(f): f for f in glob.glob(os.path.join(refdir, "r*.png"))}
    if not refs:
        sys.exit("no r*.png in " + refdir)
    nref, cache, res, last = max(refs), {}, [], start

    def ref(i):
        if i not in cache:
            cache[i] = read_png(refs[i])[2]
        return cache[i]
    for f in sorted(glob.glob(os.path.join(portdir, "p*.png")), key=_num):
        w, h, px = read_png(f)
        best = None
        for i in range(last, min(nref, last + window) + 1):
            if i not in refs:
                continue
            d = diff_px(px, ref(i))
            if best is None or d < best[0]:
                best = (d, i)
            if d == 0:
                break
        if best is None:
            break
        res.append((_num(f), best[1], best[0]))
        if show:
            print("port %5d -> ref %5d  diff px %d" % (_num(f), best[1], best[0]))
        if best[0] < accept:
            last = best[1]
    return res


def match_summary(res):
    ds = sorted(d for _, _, d in res)
    if not ds:
        return "MATCH: no frames"
    return "MATCH: %d frames, %d pixel-identical, total %d px, median %d, max %d" % (
        len(ds), sum(1 for d in ds if d == 0), sum(ds), ds[len(ds) // 2], ds[-1])


def cmd_melon(a):
    t0 = time.time()
    e = melon_run(a.out, a.cmds, a.state)
    print("melon: frame %d, %.1f s -> %s" % (e.frame, time.time() - t0, a.out))


def cmd_match(a):
    res = match_dirs(a.ref, a.port, a.start, show=not a.quiet)
    print(match_summary(res))


def cmd_stagecmp(a):
    """The same stage in melonDS (from reference/states/st_stagesel.mst) and in the port, battle intro, every 6th
    frame. Part 9: Korin (2 0) median 26.4 k px (mostly the fighters' idle animation phase)."""
    st = os.path.join(REPO, "reference", "states", "st_stagesel.mst")
    if not os.path.exists(st):
        sys.exit("missing " + st)
    base = os.path.join(LOCAL, "stagecmp")
    ref, name = os.path.join(base, "ref_" + a.name), "stagecmp_" + a.name
    shutil.rmtree(ref, ignore_errors=True)
    cmds = ["run:30"] + ["p:Up", "run:26"] * a.up + ["p:Right", "run:26"] * a.right + ["p:A", "seq:6:110:0"]
    melon_run(ref, cmds, st, quiet=True)
    inp, f = BATTLE_PATH.rsplit(",", 1)[0], 3330         # the battle path up to the stage select
    for k in ["Up"] * a.up + ["Right"] * a.right:
        inp += ",%d:%s:4" % (f, k); f += 30
    inp += ",%d:A:4" % f
    run_game(name, 6, f + 330, f + 640, inp)
    res = match_dirs(ref, os.path.join(LOCAL, "runs", name), 0, show=False)
    with open(os.path.join(base, a.name + "_match.txt"), "w") as o:
        o.writelines("port %d -> ref %d  diff px %d\n" % r for r in res)
    print(match_summary(res))


def cmd_barcheck(a):
    """The scrolling MODE SELECT bar: along all 256 columns the top border must be black at row TOP-1, white at TOP,
    and the bottom border white at BOTTOM, black at BOTTOM+1 (mode select: 362 / 379, as in melonDS)."""
    yt, yb = a.top, a.bottom
    checks = ((yt - 1, "k"), (yt, "w"), (yt + 1, "d"), (yb - 1, "d"), (yb, "w"), (yb + 1, "k"))
    files = sorted(glob.glob(os.path.join(a.dir, "p*.png")), key=_num)
    nbad = 0
    for f in files:
        w, h, px = read_png(f)
        lum = lambda x, y: (px[(y * w + x) * 3] * 299 + px[(y * w + x) * 3 + 1] * 587 + px[(y * w + x) * 3 + 2] * 114) // 1000
        bad = [(x, y) for x in range(256) for y, e in checks
               if (e == "k" and lum(x, y) > 60) or (e == "w" and lum(x, y) < 180) or (e == "d" and lum(x, y) > 150)]
        if bad:
            nbad += 1; print(os.path.basename(f), len(bad), bad[:6])
    print("BARCHECK: frames with misplaced border pixels: %d of %d" % (nbad, len(files)))
    return 1 if nbad or not files else 0


def cmd_lockstep(a):
    """The translated game against melonDS RAM dumps (references: tools/melonds-headless/lockstep_ref.py)."""
    out = os.path.join(LOCAL, "lockstep", os.path.basename(os.path.normpath(a.ref)))
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    cmd = godot_cmd(False) + ["--quit-after", "5", "res://tools/lockstep.tscn", "--", "ref=" + os.path.abspath(a.ref),
                              "out=" + out, "frames=%d" % a.frames, "rom=" + find_rom(), "sav=" + (a.sav or find_sav())] + a.flags
    with open(out + ".log", "w", encoding="utf-8", errors="replace") as log:
        try:
            subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, timeout=a.timeout, cwd=PROJ)
        except subprocess.TimeoutExpired:
            log.write("\nssw2.py: TIMEOUT after %d s\n" % a.timeout)
    lines = open(out + ".log", encoding="utf-8", errors="replace").read().splitlines()
    for l in [l for l in lines if ("SCRIPT" in l or "ERROR" in l) and "ObjectDB" not in l and "resources still" not in l][:10]:
        print("  " + l)
    for l in [l for l in lines if "LOCKSTEP" in l][-3:]:
        print(l)
    return subprocess.run([sys.executable, os.path.join(REPO, "decomp", "tools", "lockstep_cmp.py"), a.ref, out]).returncode


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = p.add_subparsers(dest="cmd")
    sp.add_parser("env")
    q = sp.add_parser("parse"); q.add_argument("files", nargs="+")
    sp.add_parser("import")
    q = sp.add_parser("run"); q.add_argument("name")
    q.add_argument("--every", type=int, default=0); q.add_argument("--from", dest="frm", type=int, default=1)
    q.add_argument("--to", type=int, default=0); q.add_argument("--inputs", default="")
    q.add_argument("--battle", action="store_true"); q.add_argument("--cfg"); q.add_argument("--headless", action="store_true")
    q.add_argument("flags", nargs="*")
    q = sp.add_parser("offcheck"); q.add_argument("--battle", action="store_true"); q.add_argument("--intro", action="store_true")
    q.add_argument("--tag", default=default_tag())
    q = sp.add_parser("baseline"); q.add_argument("--tag", default=default_tag())
    q = sp.add_parser("pngdiff"); q.add_argument("a"); q.add_argument("b")
    q = sp.add_parser("melon"); q.add_argument("out"); q.add_argument("cmds", nargs="+"); q.add_argument("--state")
    q = sp.add_parser("match"); q.add_argument("ref"); q.add_argument("port"); q.add_argument("--start", type=int, default=1)
    q.add_argument("--quiet", action="store_true")
    q = sp.add_parser("stagecmp"); q.add_argument("up", type=int); q.add_argument("right", type=int); q.add_argument("name")
    q = sp.add_parser("barcheck"); q.add_argument("dir"); q.add_argument("--top", type=int, default=362)
    q.add_argument("--bottom", type=int, default=379)
    q = sp.add_parser("lockstep"); q.add_argument("ref"); q.add_argument("--frames", type=int, default=18)
    q.add_argument("--sav", default=""); q.add_argument("--timeout", type=int, default=600); q.add_argument("flags", nargs="*")
    q = sp.add_parser("export"); q.add_argument("--full", action="store_true")   # --full: with the GDScript bodies
    q = sp.add_parser("realtime"); q.add_argument("name"); q.add_argument("--scenario", default="fight")
    q.add_argument("--mask", default=""); q.add_argument("--exe", action="store_true"); q.add_argument("--flags", default="")
    q = sp.add_parser("bench"); q.add_argument("name"); q.add_argument("--mask", default=""); q.add_argument("--exe", action="store_true")
    q.add_argument("--shell", action="store_true")
    q.add_argument("--runs", type=int, default=2); q.add_argument("--flags", default="")
    q = sp.add_parser("cppdiff"); q.add_argument("scenario"); q.add_argument("--near", type=int, default=0)
    q.add_argument("--span", type=int, default=20)
    q = sp.add_parser("difflong"); q.add_argument("--only", default=""); q.add_argument("--frames", type=int, default=50000)
    q.add_argument("--every", type=int, default=500)
    q = sp.add_parser("cppsweep"); q.add_argument("--only", default=""); q.add_argument("--frames", type=int, default=6600)
    q.add_argument("--every", type=int, default=20)
    q = sp.add_parser("hashcheck"); q.add_argument("--record", action="store_true"); q.add_argument("--only", default="")
    q.add_argument("--every", type=int, default=20); q.add_argument("--flags", default="")
    q.add_argument("--shell", action="store_true")   # with the export shells in place of scripts/gen/ds_game*.gd
    q = sp.add_parser("clip"); q.add_argument("run"); q.add_argument("--from", dest="frm", type=int, required=True)
    q.add_argument("--to", type=int, required=True); q.add_argument("--out", required=True)
    q.add_argument("--scale", type=int, default=3); q.add_argument("--crf", type=int, default=18)
    q.add_argument("--top", action="store_true")
    a = p.parse_args()
    _shell_restore()                      # (an earlier run stopped while the export shells were in place)
    if a.cmd == "env":
        print("REPO ", REPO); print("PROJ ", PROJ); print("GODOT", find_godot()); print("ROM  ", find_rom() or "(none)")
        print("SAV  ", find_sav() or "(none)"); print("OUT  ", LOCAL); print("TAG  ", default_tag())
        print("baselines:", ", ".join(os.listdir(os.path.join(LOCAL, "baselines"))) if os.path.isdir(os.path.join(LOCAL, "baselines")) else "(none)")
    elif a.cmd == "parse":
        return cmd_parse(a)
    elif a.cmd == "import":
        return subprocess.run(godot_cmd(False) + ["--import"], cwd=PROJ).returncode
    elif a.cmd == "run":
        inp = a.inputs
        if a.battle:
            inp = BATTLE_PATH + ("," + inp if inp else "")
        run_game(a.name, a.every, a.frm, a.to, inp, a.flags, a.cfg, a.headless)
    elif a.cmd == "offcheck":
        return cmd_offcheck(a)
    elif a.cmd == "baseline":
        cmd_baseline(a)
    elif a.cmd == "pngdiff":
        same, diff, miss = cmp_dirs(a.a, a.b)
        print("identical %d, different %d %s, missing %d" % (same, len(diff), diff[:10], len(miss)))
    elif a.cmd == "melon":
        cmd_melon(a)
    elif a.cmd == "match":
        cmd_match(a)
    elif a.cmd == "stagecmp":
        cmd_stagecmp(a)
    elif a.cmd == "barcheck":
        return cmd_barcheck(a)
    elif a.cmd == "lockstep":
        return cmd_lockstep(a)
    elif a.cmd == "export":
        return cmd_export(a)
    elif a.cmd == "realtime":
        return cmd_realtime(a)
    elif a.cmd == "bench":
        return cmd_bench(a)
    elif a.cmd == "cppdiff":
        return cmd_cppdiff(a)
    elif a.cmd == "cppsweep":
        return cmd_cppsweep(a)
    elif a.cmd == "difflong":
        return cmd_difflong(a)
    elif a.cmd == "hashcheck":
        return cmd_hashcheck(a)
    elif a.cmd == "clip":
        return cmd_clip(a)
    else:
        p.print_help()
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
