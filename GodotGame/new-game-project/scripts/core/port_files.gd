class_name PortFiles
## Part 48 (audit round 3: S-01, S-05, S-06, S-07, G-01, G-02, G-03): how the exported game keeps the player's files
## (settings.cfg, DBZ_SSW2_Port.sav, the records / titles files) next to the exe.
##  - Writes are atomic: the new content goes to NAME.tmp, which then replaces NAME. A crash or a full disk during a
##    write leaves the old file, never a short one.
##  - A file that exists but cannot be read (a typo, a short save) is copied to NAME.bak before anything replaces it.
##  - Game folder not writable: the file goes to the user data folder as fallback_NAME (its own name: the editor build
##    has its own user folder since part 48, and older versions' user:// files are never read). It is read only when
##    NAME is missing next to the exe, and removed after the next good write next to the exe.
## Explicit test paths (`qolcfg=`, `asrec=`, `save=` ...) never use the fallback.
## No Game autoload here: GameDS (core) and the QoL pages both use it.

enum { OK_LOADED, MISSING, DAMAGED }


static func fallback(p: String) -> String:
	return "user://fallback_" + p.get_file()


## the exported game, a real player path (not a test's explicit file)
static func fallback_on(explicit: bool) -> bool:
	return OS.has_feature("template") and not explicit


## loads `p` (or its fallback) into `c`: OK_LOADED, MISSING (c empty) or DAMAGED (c empty; the file kept as .bak)
static func load_cfg(c: ConfigFile, p: String, fb: bool) -> int:
	c.clear()
	for q in ([p, fallback(p)] if fb else [p]):
		if not FileAccess.file_exists(q):
			continue
		if c.load(q) == OK:
			return OK_LOADED
		c.clear()
		keep_bak(q)
		return DAMAGED          # never fall through to an older copy: the next save must not hide the damage
	return MISSING


## ConfigFile -> `p` atomically; read-only folder -> the fallback. True when it reached the disk.
static func save_cfg(c: ConfigFile, p: String, fb: bool) -> bool:
	return save_bytes(c.encode_to_text().to_utf8_buffer(), p, fb)


static func save_bytes(b: PackedByteArray, p: String, fb: bool) -> bool:
	if write_atomic(p, b):
		if fb and FileAccess.file_exists(fallback(p)):
			DirAccess.remove_absolute(ProjectSettings.globalize_path(fallback(p)))
		return true
	return fb and write_atomic(fallback(p), b)


## NAME.tmp, then rename over NAME (MoveFileEx with replace on Windows, rename(2) elsewhere)
static func write_atomic(p: String, b: PackedByteArray) -> bool:
	var gp := ProjectSettings.globalize_path(p)
	var tmp := gp + ".tmp"
	var f := FileAccess.open(tmp, FileAccess.WRITE)
	if f == null:
		return false
	f.store_buffer(b)
	f.flush()
	var bad := f.get_error() != OK
	f.close()
	if bad or DirAccess.rename_absolute(tmp, gp) != OK:
		DirAccess.remove_absolute(tmp)
		return false
	return true


## the file as it is, to NAME.bak (a damaged file before it is replaced)
static func keep_bak(p: String) -> void:
	var gp := ProjectSettings.globalize_path(p)
	DirAccess.copy_absolute(gp, gp + ".bak")
