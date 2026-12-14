extends Node
## Global game state and feature flags (autoload "Game").
## Command line: everything after `--` is parsed as key=value flags, e.g.
##   godot --path . res://scenes/GameDS.tscn -- capture=out cap_every=50 cap_to=5300
## (full list: docs/DEBUG_FLAGS.md)

const DS_W := 256
const DS_H := 192

var args: Dictionary = {}

## QoL feature flags (all default to the faithful DS behaviour)
var single_screen: bool = false


func _ready() -> void:
	for a in OS.get_cmdline_user_args():
		var kv := a.split("=", true, 1)
		args[kv[0]] = kv[1] if kv.size() > 1 else "1"
	single_screen = String(args.get("single_screen", "0")) == "1"


## Part 47 (audit B-02): the game's threads (the ARM9 main thread, the DS threads) stay parked inside translated code
## for the life of the process - translated code cannot be unwound. Godot's own teardown with them parked crashed in
## about 1 run in 8 on Windows (access violation in a background thread after every script had shut down; the GDScript
## and the C++ build alike; never under a debugger). So once GameDS has saved and stopped the machine and every other
## node has run its _exit_tree (this autoload's runs last), the process ends here. Output is flushed on every print
## (project setting application/run/flush_stdout_on_print). Not after an error exit code, not on other systems,
## not with `hardexit=0`.
var hard_exit: bool = false
var exit_code: int = 0


func _exit_tree() -> void:
	if hard_exit and exit_code == 0 and OS.get_name() == "Windows" and flag("hardexit", "1") != "0":
		OS.kill(OS.get_process_id())


func flag(name: String, default_value: String = "") -> String:
	return String(args.get(name, default_value))
