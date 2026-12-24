extends SceneTree
## What the tests share. Each is a --script run of its own that prints its checks and ends with "FAILS: <n>".

const SHOTS := "res://shots"

var fails := 0


func _initialize() -> void:
	await process_frame
	await _run()
	print("FAILS: %d" % fails)
	quit(1 if fails > 0 else 0)


func _run() -> void:
	pass


func check(ok: bool, what: String) -> void:
	print(("  ok   " if ok else "  FAIL ") + what)
	if not ok:
		fails += 1


## The runner fails on these unless told not to: a merge that breaks how support is found looks the same.
func skip(what: String) -> void:
	print("  SKIP " + what)


func near(value: float, wanted: float, tolerance: float) -> bool:
	return absf(value - wanted) <= tolerance


func frames(count: int) -> void:
	for i in count:
		await RenderingServer.frame_post_draw


func picture(save := "") -> Image:
	await RenderingServer.frame_post_draw
	var made := root.get_texture().get_image()
	made.convert(Image.FORMAT_RGB8)
	if save != "":
		DirAccess.make_dir_recursive_absolute(ProjectSettings.globalize_path(SHOTS))
		made.save_png("%s/%s.png" % [SHOTS, save])
	return made


## The mean colour around a place in the picture (0 to 1 across and down), in linear light.
func color_at(from: Image, where: Vector2, radius := 6) -> Color:
	var middle := Vector2i(where * Vector2(from.get_size()))
	var sum := Color(0, 0, 0)
	var count := 0
	for y in range(middle.y - radius, middle.y + radius + 1):
		for x in range(middle.x - radius, middle.x + radius + 1):
			sum += from.get_pixel(x, y).srgb_to_linear()
			count += 1
	return sum / count


func environment(background: Color, ambient: float) -> Environment:
	var made := Environment.new()
	made.background_mode = Environment.BG_COLOR
	made.background_color = background
	made.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	made.ambient_light_color = Color.WHITE
	made.ambient_light_energy = ambient
	made.tonemap_mode = Environment.TONE_MAPPER_LINEAR
	return made


func mesh(shape: Mesh, material: Material, at: Vector3, parent: Node = root) -> MeshInstance3D:
	var made := MeshInstance3D.new()
	made.mesh = shape
	made.material_override = material
	made.position = at
	parent.add_child(made)
	return made


func plain(color: Color, metallic := 0.0, roughness := 1.0) -> StandardMaterial3D:
	var made := StandardMaterial3D.new()
	made.albedo_color = color
	made.metallic = metallic
	made.roughness = roughness
	return made
