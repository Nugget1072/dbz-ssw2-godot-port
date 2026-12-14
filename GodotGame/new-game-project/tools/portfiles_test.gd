extends SceneTree
## Part 48: PortFiles self-test (atomic replace, .bak of a damaged file, the fallback's order).
##   godot --headless --path GodotGame/new-game-project --script res://tools/portfiles_test.gd -- DIR
## DIR = an empty scratch folder (e.g. local/tmp/pf); prints PORTFILES: PASS / FAIL.

var _bad := 0


func _check(what: String, ok: bool) -> void:
	print(("ok   " if ok else "FAIL ") + what)
	if not ok:
		_bad += 1


func _process(_d: float) -> bool:
	var args := OS.get_cmdline_user_args()
	var dir: String = args[0] if args.size() > 0 else ProjectSettings.globalize_path("res://").path_join("../../local/tmp/pf")
	DirAccess.make_dir_recursive_absolute(dir)
	var p := dir.path_join("t.cfg")
	for q in [p, p + ".bak", p + ".tmp", ProjectSettings.globalize_path(PortFiles.fallback(p))]:
		DirAccess.remove_absolute(q)
	# 1. atomic write creates, then replaces an existing file
	_check("create", PortFiles.write_atomic(p, "a".to_utf8_buffer()) and FileAccess.get_file_as_string(p) == "a")
	_check("replace", PortFiles.write_atomic(p, "bb".to_utf8_buffer()) and FileAccess.get_file_as_string(p) == "bb")
	_check("no .tmp left", not FileAccess.file_exists(p + ".tmp"))
	# 2. a damaged config: DAMAGED, kept as .bak, the fallback not read over it
	PortFiles.write_atomic(p, "[records]\nr1={\"frames\": 5\n".to_utf8_buffer())
	var fbp := ProjectSettings.globalize_path(PortFiles.fallback(p))
	PortFiles.write_atomic(fbp, "[records]\nr1=1\n".to_utf8_buffer())
	var c := ConfigFile.new()
	_check("damaged", PortFiles.load_cfg(c, p, true) == PortFiles.DAMAGED)
	_check(".bak kept", FileAccess.get_file_as_string(p + ".bak").begins_with("[records]\nr1={"))
	# 3. missing file: the fallback is read; a good save next to it removes the fallback
	DirAccess.remove_absolute(p)
	_check("fallback read", PortFiles.load_cfg(c, p, true) == PortFiles.OK_LOADED and c.get_value("records", "r1") == 1)
	_check("no fallback without fb", PortFiles.load_cfg(c, p, false) == PortFiles.MISSING)
	c.set_value("records", "r1", 2)
	_check("save", PortFiles.save_cfg(c, p, true) and not FileAccess.file_exists(fbp))
	_check("reload", PortFiles.load_cfg(c, p, true) == PortFiles.OK_LOADED and c.get_value("records", "r1") == 2)
	# 4. a folder that cannot be written: the fallback
	var ro := dir.path_join("no_such_dir").path_join("t2.cfg")
	var fb2 := ProjectSettings.globalize_path(PortFiles.fallback(ro))
	DirAccess.remove_absolute(fb2)
	_check("unwritable -> fallback", PortFiles.save_cfg(c, ro, true) and FileAccess.file_exists(fb2))
	_check("unwritable, no fb", not PortFiles.save_cfg(c, ro, false))
	DirAccess.remove_absolute(fb2)
	print("PORTFILES: %s" % ("PASS" if _bad == 0 else "FAIL (%d)" % _bad))
	quit(1 if _bad else 0)
	return true
