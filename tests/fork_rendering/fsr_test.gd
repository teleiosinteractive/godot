extends "res://base.gd"
## FSR 3 and 4: a still picture settles; still, moving and after a cut the picture is close to the real
## thing (drawn at twice the size with MSAA); something see-through that moves leaves no trail.

const SCALE := 0.5
const PAN := 40 # Frames.
const STEP := 0.043 # Metres a frame, sideways: about three pixels, never a whole number of them.
const PHASES := 32 # The frames after which FSR's jitter repeats at this scale.

var camera := Camera3D.new()
var card: MeshInstance3D
var around := WorldEnvironment.new()
var scenery := Node3D.new()


func _run() -> void:
	var rd := RenderingServer.get_rendering_device()
	var supported := rd != null and rd.has_feature(RenderingDevice.SUPPORTS_FSR3_UPSCALER)
	var reason := RenderingServer.get_fsr3_upscaler_unavailable_reason()
	var versions := RenderingServer.get_fsr3_upscaler_versions()
	check(supported == (reason == ""), "a reason is given just when it isn't supported (%s)" % reason)
	check(supported == not versions.is_empty(), "and versions just when it is (%s)" % ", ".join(versions))
	_build()
	if "--without-dlls" in OS.get_cmdline_user_args():
		await _without_dlls(supported, reason)
		return
	if not supported:
		skip("FSR 3 isn't supported here: %s" % reason)
		return

	var bilinear := await _measure(Viewport.SCALING_3D_MODE_BILINEAR, "bilinear")
	await _measure(Viewport.SCALING_3D_MODE_FSR2, "fsr2")
	check(RenderingServer.get_fsr3_upscaler_version() == versions[0], "the first version is the default (%s)" % versions[0])
	for version in versions:
		RenderingServer.set_fsr3_upscaler_version(version)
		var row := await _measure(Viewport.SCALING_3D_MODE_FSR3, "fsr" + version)
		check(RenderingServer.get_fsr3_upscaler_version() == version, "%s: is the version in use" % version)
		# About 0.2 when it works, 5 and more when it can't tell where a pixel was the frame before.
		check(row.flicker < 1.0, "%s: a still picture settles (%.3f)" % [version, row.flicker])
		check(row.still < bilinear.still * 0.85, "%s: still, it's closer to the real thing than plain scaling (%.2f, %.2f)" % [version, row.still, bilinear.still])
		check(row.moving < bilinear.moving, "%s: and with the camera moving (%.2f, %.2f)" % [version, row.moving, bilinear.moving])
		# 1.0 to 1.3 times as far off as when still; without knowing how things moved, FSR 4 is 1.43, the others 2 and more.
		check(row.moving < row.still * 1.36, "%s: which costs it little (%.2f, %.2f)" % [version, row.moving, row.still])
		check(row.cut < 0.5, "%s: nothing is left of the picture before a cut (%.2f)" % [version, row.cut])
		check(row.trail < bilinear.trail * 1.15, "%s: a moving pane of glass leaves no trail (%.2f, %.2f)" % [version, row.trail, bilinear.trail])

	# Each change makes it start again: none may fail or leave the picture empty.
	for size: Vector2i in [Vector2i(500, 300), Vector2i(641, 361), Vector2i(640, 360)]:
		root.size = size
		for scale: float in [0.33, 0.77, 1.0]:
			root.scaling_3d_scale = scale
			await frames(3)
			var seen := await picture()
			if color_at(seen, Vector2(0.5, 0.05)).b < 0.05:
				check(false, "draws at %s, scale %.2f" % [size, scale])
	check(true, "draws at other sizes and scales")
	RenderingServer.set_fsr3_upscaler_version("")
	check(RenderingServer.get_fsr3_upscaler_version() == versions[0], "back to the default version")


## Run from a folder that AMD's DLLs aren't in: FSR 2 is used, and the reason names the file.
func _without_dlls(supported: bool, reason: String) -> void:
	check(not supported and ".dll" in reason, "without AMD's DLLs it says which is missing (%s)" % reason)
	var fsr2 := await _measure(Viewport.SCALING_3D_MODE_FSR2, "fsr2")
	var fallback := await _measure(Viewport.SCALING_3D_MODE_FSR3, "fallback")
	check(near(fallback.still, fsr2.still, 0.1) and fallback.flicker < 1.0, "and draws with FSR 2 (off by %.2f, FSR 2 by %.2f)" % [fallback.still, fsr2.still])


func _build() -> void:
	root.add_child(camera)
	camera.make_current()
	var sun := DirectionalLight3D.new()
	sun.rotation_degrees = Vector3(-50, 30, 0)
	root.add_child(sun)
	root.add_child(scenery)
	around.environment = environment(Color(0.35, 0.5, 0.7), 0.4)
	root.add_child(around)
	for i in 60:
		var box := BoxMesh.new()
		box.size = Vector3(0.02, 3.0, 0.02)
		mesh(box, null, Vector3(-6.0 + i * 0.2, 1.5, -2.0 - (i % 5)), scenery).rotation_degrees.z = -12.0 + i * 0.4
	var checks := Image.create(256, 256, true, Image.FORMAT_RGB8)
	for y in 256:
		for x in 256:
			checks.set_pixel(x, y, Color(0.85, 0.85, 0.8) if (x >> 3 & 1) == (y >> 3 & 1) else Color(0.15, 0.15, 0.2))
	checks.generate_mipmaps()
	var tiles := plain(Color.WHITE)
	tiles.albedo_texture = ImageTexture.create_from_image(checks)
	tiles.uv1_scale = Vector3(6, 6, 6)
	tiles.texture_filter = BaseMaterial3D.TEXTURE_FILTER_LINEAR_WITH_MIPMAPS_ANISOTROPIC
	var plane := PlaneMesh.new()
	plane.size = Vector2(40, 40)
	mesh(plane, tiles, Vector3.ZERO, scenery)
	var glass := plain(Color(1.0, 0.3, 0.1, 0.6))
	glass.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	glass.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	var quad := QuadMesh.new()
	quad.size = Vector2(0.8, 0.8)
	card = mesh(quad, glass, Vector3(0, 0.7, 2.5))
	card.visible = false


func _measure(mode: Viewport.Scaling3DMode, what: String) -> Dictionary:
	# The real thing, at the start and at the end of the camera's move, and with the pane where it ends.
	root.scaling_3d_mode = Viewport.SCALING_3D_MODE_BILINEAR
	root.scaling_3d_scale = 2.0
	root.msaa_3d = Viewport.MSAA_8X
	var real_end := await _see(PAN, 5)
	var real := await _see(0, 5)
	card.visible = true
	card.position.x = 1.0
	var real_card := await _see(0, 5)
	card.visible = false

	root.msaa_3d = Viewport.MSAA_DISABLED
	root.scaling_3d_scale = SCALE
	root.scaling_3d_mode = mode
	root.fsr_sharpness = 2.0
	await _see(0, 60)
	var last := await picture(what + "_still")
	var row := {"flicker": 0.0, "still": _apart(last, real)}
	for i in 8:
		var next := await _see(0, 1)
		row.flicker += _apart(last, next) / 8.0
		last = next
	for i in range(1, PAN):
		camera.position = _place(i)
		await frames(1)
	row.moving = _apart(await _see(PAN, 1), real_end)

	row.cut = _apart(await _after_cut(Color.RED), await _after_cut(Color.GREEN))

	card.visible = true
	for i in 31:
		card.position.x = -1.0 + i / 15.0
		camera.position = _place(0)
		await frames(1)
	var trail := await picture(what + "_trail")
	card.visible = false
	# Only where the pane went by.
	row.trail = _apart(trail, real_card, Rect2(0.3, 0.45, 0.35, 0.25))
	print("  %-9s flicker %.3f, off by %.2f still, %.2f moving, %.2f left after a cut, %.2f behind glass" % [
		what, row.flicker, row.still, row.moving, row.cut, row.trail])
	return row


## The first picture after a cut from one that was this colour all over.
func _after_cut(from: Color) -> Image:
	var usual := around.environment.background_color
	scenery.visible = false
	around.environment.background_color = from
	await _see(0, 20)
	# With the same jitter each time.
	while Engine.get_frames_drawn() % PHASES != 0:
		await frames(1)
	scenery.visible = true
	around.environment.background_color = usual
	root.reset_temporal_upscaler()
	return await _see(0, 1)


func _place(step: int) -> Vector3:
	return Vector3(step * STEP, 1.6, 6.0)


func _see(step: int, count: int) -> Image:
	camera.position = _place(step)
	await frames(count - 1)
	return await picture()


## How far apart two pictures are on average, of 255.
func _apart(a: Image, b: Image, part := Rect2(0, 0, 1, 1)) -> float:
	var where := Rect2i(part.position * Vector2(a.get_size()), part.size * Vector2(a.get_size()))
	var x := a.get_region(where).get_data()
	var y := b.get_region(where).get_data()
	var sum := 0
	for i in range(0, x.size(), 2):
		sum += absi(x[i] - y[i])
	return 2.0 * sum / x.size()
