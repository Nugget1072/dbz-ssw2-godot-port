extends Node
## Part 47: runs the translator unit tests' generated functions (decomp/tools/transpile/tests/test_translator.py
## writes the GDScript and the call list, then reads the "TT\t<name>\t<result>" lines this prints).
## args: ttgen=<generated .gd> ttcalls=<calls .json>


func _process(_d: float) -> void:
	set_process(false)
	var gen := ""
	var calls := ""
	for a in OS.get_cmdline_user_args():
		if a.begins_with("ttgen="):
			gen = a.substr(6)
		elif a.begins_with("ttcalls="):
			calls = a.substr(8)
	var s := GDScript.new()
	# (a script without a path cannot resolve class names in `extends`: name the base by path)
	s.source_code = FileAccess.get_file_as_string(gen).replace("extends DSCoreBase", "extends \"res://scripts/core/ds_core_base.gd\"")
	if s.reload() != OK:
		print("TTERR generated script does not compile")
		get_tree().quit(2)
		return
	var list = JSON.parse_string(FileAccess.get_file_as_string(calls))
	for c in list:
		var m = s.new()          # a fresh DSCoreBase per case (RAM, stack)
		var args: Array = []
		for v in c["args"]:
			args.append(int(v))
		var r = m.callv(c["fn"], args)
		print("TT\t%s\t%s" % [c["name"], str(r) if r is int else "ERR"])
	get_tree().quit(0)
