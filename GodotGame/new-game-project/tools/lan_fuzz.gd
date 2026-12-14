extends Node
## Part 47 (audit B-04): LAN robustness check without a network. Run as a scene:
##   godot --headless --path GodotGame/new-game-project res://tools/lan_fuzz.tscn
## 1) every message shape the port sends passes QoLLan._msg_ok; malformed ones (wrong types, nested containers,
##    oversized lists, a wrong save size) are refused; 2) 20,000 random / hostile input packets fed to _on_input raise
##    no script error and keep the remote-input store inside its window. Prints LANFUZZ PASS / FAIL.

var fails := 0


func _ok(cond: bool, what: String) -> void:
	if not cond:
		fails += 1
		print("LANFUZZ fail: ", what)


func _process(_d: float) -> void:
	set_process(false)
	var save := PackedByteArray()
	save.resize(QoLLan.SAVE_COPY_LEN)
	var good := [
		{"t": "HELLO", "magic": "x", "proto": 3, "build": "b", "rom": "r", "name": "N"},
		{"t": "WELCOME", "proto": 3, "build": "b", "rom": "r", "name": "N", "session": 77,
			"snapshot": {"v": 1, "cheats": {"a": true, "b": false}, "music_seed": 5, "weird": {"c": false}}},
		{"t": "STAGE_RESULT", "stage": 3, "teams": [[1, 2, 3], [4, 5]], "boss": [[true, false], [0, 1]], "seed": 123,
			"delay": 4, "save": save, "sid": 77, "battle": 2, "flow": 1, "round": 0, "debug": true},
		{"t": "STAGE_RESULT", "round": 1, "icons": [2, 3], "winner": 0, "stage": 7, "teams": [], "boss": [[], []]},
		{"t": "SELECT_READY", "round": 1, "team": [1, 2], "boss": [false, true], "sid": 77, "flow": 1},
		{"t": "STAGE_CURSOR", "round": 1, "icon": 4, "chosen": -1},
		{"t": "WHERE", "p": 3, "battle": 2}, {"t": "DESYNC", "frame": 100, "crc": 0xFFFFFFFF, "battle": 2},
		{"t": "BYE", "reason": "QUIT"}, {"t": "PROPOSE_SELECT", "flow": 2.0},
	]
	for m in good:
		_ok(QoLLan._msg_ok(m), "good refused: %s" % str(m))
	var bad := [
		{"t": []}, {"t": "WHERE", "p": "3"}, {"t": "WHERE", "battle": [1]}, {"t": "X", "sid": {}},
		{"t": "X", "flow": NAN}, {"t": "X", "flow": INF}, {"t": "X", "reason": 5}, {"t": "X", "name": "a".repeat(300)},
		{"t": "X", "team": "abc"}, {"t": "X", "team": [1, 2, 3, 4, 5, 6, 7, 8, 9]}, {"t": "X", "team": [[1]]},
		{"t": "X", "teams": [[[1]]]}, {"t": "X", "team": ["a"]}, {"t": "X", "team": [70000]}, {"t": "X", "team": [1.5]},
		{"t": "X", "save": PackedByteArray([1, 2])}, {"t": "X", "save": "s"}, {"t": "X", "snapshot": []},
		{"t": "X", "snapshot": {"cheats": {"a": []}}}, {"t": "X", "snapshot": {"music_seed": "x"}},
		{"t": "X", "snapshot": {"weird": {1: true}}}, {"t": "X", "debug": 1}, {1: 2, "t": "X"},
	]
	for m in bad:
		_ok(not QoLLan._msg_ok(m), "bad accepted: %s" % str(m))
	# input packets
	var lan := QoLLan.new()
	lan.lockstep = true
	lan.battle_no = 1
	lan._rem_bid = 1
	lan._rem_contig = 10
	var max_rem := 0
	var rng := RandomNumberGenerator.new()
	rng.seed = 47
	for i in 20000:
		var n := rng.randi_range(0, 255)
		var b := PackedByteArray()
		b.resize(maxi(24, 8 + n * QoLLan.REC_LEN + 16 + rng.randi_range(-20, 20)))
		for k in b.size():
			b[k] = rng.randi() & 0xFF
		b[0] = QoLLan.PKT_INPUT
		b.encode_u16(1, 1 if rng.randf() < 0.9 else rng.randi() & 0xFFFF)
		b.encode_u32(3, rng.randi() if rng.randf() < 0.5 else lan._rem_contig + rng.randi_range(-50, 50))
		b[7] = n
		lan._rem_bid = 1
		lan._on_input(b)
		max_rem = maxi(max_rem, lan._rem.size())
		_ok(lan._rem.size() <= QoLLan.REM_WINDOW + 64, "remote store grew to %d" % lan._rem.size())
		_ok(lan._rcrc.size() <= 2 * QoLLan.REM_WINDOW + 1, "crc store grew to %d" % lan._rcrc.size())
		if fails > 20:
			break
	print("LANFUZZ %s (%d good, %d bad messages, largest input store %d, crc store %d)" % ["PASS" if fails == 0 and max_rem > 0 else "FAIL",
		good.size(), bad.size(), max_rem, lan._rcrc.size()])
	get_tree().quit(0 if fails == 0 else 1)
