extends "res://base.gd"
## RenderSceneBuffersRD.set_ray_traced_lighting(): each channel dims its own kind of light and no other,
## reflections take the place of the sky's and indirect light that of ambient light, what's see-through is
## lit as usual, and it lasts one frame.
## Needs no ray tracing hardware: the lighting given is made up.

const FLOOR := Vector2(0.25, 0.5) # Where in the picture each thing is.
const METAL := Vector2(0.5, 0.5)
const GLASS := Vector2(0.75, 0.5)

var effect: CompositorEffect = load("res://lighting_effect.gd").new()
var around := WorldEnvironment.new()
var sun := DirectionalLight3D.new()
var lamp := OmniLight3D.new()
var spot := SpotLight3D.new()


func _run() -> void:
	if RenderingServer.get_rendering_device() == null:
		skip("needs Forward+")
		return
	_build()
	for how in ["plain", "msaa", "taa", "fsr2"]:
		root.msaa_3d = Viewport.MSAA_4X if how == "msaa" else Viewport.MSAA_DISABLED
		root.use_taa = how == "taa"
		root.scaling_3d_mode = Viewport.SCALING_3D_MODE_FSR2 if how == "fsr2" else Viewport.SCALING_3D_MODE_BILINEAR
		root.scaling_3d_scale = 0.5 if how == "fsr2" else 1.0
		await _channels(how)
		await _reflections(how)
		await _indirect(how)
	root.use_taa = false
	root.scaling_3d_mode = Viewport.SCALING_3D_MODE_BILINEAR
	root.scaling_3d_scale = 1.0
	await _shadowless_sun()
	await _one_frame()
	around.compositor = null
	await frames(2)
	RenderingServer.call_on_render_thread(effect.free_textures)
	await frames(2)


func _build() -> void:
	var camera := Camera3D.new()
	camera.position = Vector3(0, 4, 0)
	camera.rotation_degrees.x = -90.0
	root.add_child(camera)
	camera.make_current()
	around.environment = environment(Color(0.2, 0.2, 0.9), 0.0)
	around.environment.reflected_light_source = Environment.REFLECTION_SOURCE_DISABLED
	around.compositor = Compositor.new()
	around.compositor.compositor_effects = [effect]
	root.add_child(around)
	sun.rotation_degrees = Vector3(-60, 20, 0)
	sun.shadow_enabled = true
	lamp.position = Vector3(0, 2.5, 0)
	lamp.omni_range = 10.0
	lamp.light_energy = 6.0
	spot.position = Vector3(0, 3, 0)
	spot.rotation_degrees.x = -90.0
	spot.spot_range = 10.0
	spot.light_energy = 12.0
	spot.spot_angle = 60.0
	for light: Light3D in [sun, lamp, spot]:
		light.light_specular = 0.0
		root.add_child(light)
	var square := PlaneMesh.new()
	square.size = Vector2(2.6, 6)
	mesh(square, plain(Color(0.4, 0.4, 0.4)), Vector3(-2.65, 0, 0))
	mesh(square, plain(Color.WHITE, 1.0, 0.2), Vector3.ZERO)
	var glass := plain(Color(0.4, 0.4, 0.4, 0.999))
	glass.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	mesh(square, glass, Vector3(2.65, 0, 0))


func _only(light: Node, ambient := 0.0) -> void:
	for each: Light3D in [sun, lamp, spot]:
		each.visible = each == light
	around.environment.ambient_light_energy = ambient


func _light(visibility: Variant, reflections: Variant, where: Vector2) -> Color:
	effect.gives_visibility = visibility != null
	effect.gives_reflections = reflections != null
	if visibility != null:
		effect.visibility = visibility
	if reflections != null:
		effect.reflections = reflections
	await frames(12 if root.use_taa or root.scaling_3d_mode == Viewport.SCALING_3D_MODE_FSR2 else 4)
	return color_at(await picture(), where)


func _channels(how: String) -> void:
	for job in [["ambient light", null, 0], ["the sun", sun, 1], ["a lamp", lamp, 2], ["a spot light", spot, 2]]:
		_only(job[1], 0.6 if job[1] == null else 0.0)
		var usual := (await _light(null, null, FLOOR)).g
		var usual_glass := (await _light(null, null, GLASS)).g
		check(usual > 0.03, "%s: %s lights the floor (%.3f)" % [how, job[0], usual])
		for amount: float in [0.0, 0.5, 1.0]:
			var own := Color.WHITE
			own[job[2]] = amount
			var lit := (await _light(own, null, FLOOR)).g
			check(near(lit, usual * amount, 0.03 * usual + 0.003), "%s: its channel at %.1f leaves %.1f of %s (%.3f)" % [how, amount, amount, job[0], lit])
			var others := Color.BLACK
			others[job[2]] = 1.0
			if amount == 0.0:
				lit = (await _light(others, null, FLOOR)).g
				check(near(lit, usual, 0.03 * usual + 0.003), "%s: the other channels leave %s alone (%.3f)" % [how, job[0], lit])
				lit = (await _light(Color.BLACK, Color(0, 0, 0, 1), GLASS)).g
				check(near(lit, usual_glass, 0.03 * usual_glass + 0.003), "%s: glass gets %s as usual (%.3f, %.3f)" % [how, job[0], lit, usual_glass])

	check(effect.seen.normals, "%s: the effect finds normals and roughness" % how)
	check(effect.seen.get("normals_samples") == RenderingDevice.TEXTURE_SAMPLES_1 and effect.seen.depth_samples == RenderingDevice.TEXTURE_SAMPLES_1,
		"%s: they and the depth have one sample a pixel" % how)
	check(effect.seen.get("normals_size") == effect.seen.size, "%s: and the size of the 3D picture (%s)" % [how, effect.seen.size])


func _reflections(how: String) -> void:
	_only(null)
	var none := await _light(null, null, METAL)
	check(none.get_luminance() < 0.01, "%s: metal with nothing to reflect is black" % how)
	var green := await _light(null, Color(0, 0.5, 0, 1), METAL)
	check(green.g > 0.35 and green.g < 0.6 and green.r < 0.02, "%s: metal shows the reflections it's given (%s)" % [how, green])
	var floor_green := await _light(null, Color(0, 0.5, 0, 1), FLOOR)
	check(floor_green.g < 0.02, "%s: rough things don't" % how)
	around.environment.ambient_light_energy = 1.0 # The sky's reflections go by this too.
	around.environment.reflected_light_source = Environment.REFLECTION_SOURCE_SKY
	around.environment.sky = Sky.new()
	around.environment.sky.sky_material = ProceduralSkyMaterial.new()
	var sky := await _light(null, null, METAL)
	var kept := await _light(null, Color(0, 0, 0, 0), METAL)
	check(sky.get_luminance() > 0.01 and near(kept.b, sky.b, 0.05 * sky.b + 0.005), "%s: the sky's stay where none are given (%s, %s)" % [how, kept, sky])
	var instead := await _light(null, Color(0, 0.5, 0, 1), METAL)
	check(near(instead.b, green.b, 0.01) and near(instead.g, green.g, 0.02), "%s: and go where some are (%s)" % [how, instead])
	around.environment.reflected_light_source = Environment.REFLECTION_SOURCE_DISABLED
	around.environment.sky = null


func _indirect_light(indirect: Color, where: Vector2, visibility: Variant = null) -> Color:
	effect.gives_indirect = true
	effect.indirect = indirect
	var lit := await _light(visibility, null, where)
	effect.gives_indirect = false
	return lit


func _indirect(how: String) -> void:
	_only(null, 0.6)
	var usual := await _light(null, null, FLOOR)
	var usual_glass := await _light(null, null, GLASS)
	var green := Color(0, 0.5, 0, 1)
	for ssil: bool in [false, true]:
		around.environment.ssil_enabled = ssil
		var name := how + (", SSIL on" if ssil else "")
		var lit := await _indirect_light(green, FLOOR)
		# Ambient light of 0.6 gives `usual`, so 0.5 gives this.
		var wanted := usual.g * 0.5 / 0.6
		check(near(lit.g, wanted, 0.05 * wanted + 0.003) and lit.r < 0.01 and lit.b < 0.01, "%s: indirect light takes the place of ambient light (%s, %.3f wanted)" % [name, lit, wanted])
		lit = await _indirect_light(Color(0, 0, 0, 0), FLOOR)
		check(near(lit.g, usual.g, 0.03 * usual.g + 0.003), "%s: which stays where none is given (%.3f, %.3f)" % [name, lit.g, usual.g])
	around.environment.ssil_enabled = false
	var half := await _indirect_light(Color(0, 0, 0, 0.5), FLOOR)
	check(near(half.g, usual.g * 0.5, 0.03 * usual.g + 0.003), "%s: and in part where some is (%.3f)" % [how, half.g])
	var glass := await _indirect_light(green, GLASS)
	check(near(glass.r, usual_glass.r, 0.03 * usual_glass.r + 0.003), "%s: glass gets ambient light as usual (%s, %s)" % [how, glass, usual_glass])
	_only(sun)
	var direct := await _light(null, null, FLOOR)
	var kept := await _indirect_light(Color(0, 0, 0, 1), FLOOR)
	check(near(kept.g, direct.g, 0.03 * direct.g + 0.003), "%s: indirect light leaves the sun's alone (%.3f, %.3f)" % [how, kept.g, direct.g])


func _shadowless_sun() -> void:
	_only(sun)
	sun.shadow_enabled = false
	var usual := (await _light(null, null, FLOOR)).g
	var lit := (await _light(Color.BLACK, null, FLOOR)).g
	check(near(lit, usual, 0.01), "a sun without shadows isn't dimmed (%.3f, %.3f)" % [lit, usual])
	sun.shadow_enabled = true


func _one_frame() -> void:
	_only(sun)
	var usual := (await _light(null, null, FLOOR)).g
	check((await _light(Color.BLACK, null, FLOOR)).g < 0.01, "the lighting is used on the frame it's given")
	effect.turns = 0
	await frames(2)
	check(near(color_at(await picture(), FLOOR).g, usual, 0.01), "and forgotten after it")
	effect.turns = 1 << 30
	_only(null, 0.6)
	usual = (await _light(null, null, FLOOR)).g
	effect.gives_indirect = true
	effect.indirect = Color(0, 0, 0, 1)
	await frames(3)
	check(color_at(await picture(), FLOOR).g < 0.01, "so is the indirect light")
	effect.turns = 0
	await frames(2)
	check(near(color_at(await picture(), FLOOR).g, usual, 0.01), "which is forgotten too")
	effect.turns = 1 << 30
	effect.gives_indirect = false
