extends "res://base.gd"
## What games call is still there, with the numbers and names they know. Works without a graphics card.


func _run() -> void:
	check(ClassDB.class_get_integer_constant("Viewport", "SCALING_3D_MODE_FSR3") == RenderingServer.VIEWPORT_SCALING_3D_MODE_FSR3,
		"Viewport and RenderingServer agree on which mode FSR 3 is")
	check(RenderingServer.VIEWPORT_SCALING_3D_MODE_FSR3 == 6, "which is 6, as projects have it saved")
	check(ClassDB.class_get_integer_constant("Viewport", "SCALING_3D_MODE_DLSS") == RenderingServer.VIEWPORT_SCALING_3D_MODE_DLSS,
		"Viewport and RenderingServer agree on which mode DLSS is")
	check(RenderingServer.VIEWPORT_SCALING_3D_MODE_DLSS == 7, "which is 7, as projects have it saved")
	check(RenderingServer.VIEWPORT_SCALING_3D_MODE_MAX == 8, "and the last (upstream has added no mode with the same number)")
	var hint := ""
	for property in root.get_property_list():
		if property.name == "scaling_3d_mode":
			hint = property.hint_string
	check("FSR 3.1 (Vulkan):6" in hint, "the editor offers it (%s)" % hint)
	check("NVIDIA DLSS (Vulkan):7" in hint, "and offers NVIDIA DLSS (%s)" % hint)
	check(ClassDB.class_get_integer_constant("RenderingDevice", "SUPPORTS_FSR3_UPSCALER") > 0, "RenderingDevice has the feature")
	check(ClassDB.class_get_integer_constant("RenderingDevice", "SUPPORTS_DLSS_UPSCALER") > 0, "RenderingDevice has the DLSS feature")
	check(root.has_method("reset_temporal_upscaler"), "Viewport.reset_temporal_upscaler()")
	for method in ["viewport_reset_temporal_upscaler", "get_fsr3_upscaler_version", "get_fsr3_upscaler_versions",
			"set_fsr3_upscaler_version", "get_fsr3_upscaler_unavailable_reason",
			"get_dlss_upscaler_version", "get_dlss_upscaler_unavailable_reason"]:
		check(RenderingServer.has_method(method), "RenderingServer.%s()" % method)

	var arguments := []
	var defaults := 0
	for method in ClassDB.class_get_method_list("RenderSceneBuffersRD", true):
		if method.name == "set_ray_traced_lighting":
			arguments = method.args.map(func(a: Dictionary) -> int: return a.type)
			defaults = method.default_args.size()
	check(arguments == [TYPE_RID, TYPE_RID, TYPE_RID], "RenderSceneBuffersRD.set_ray_traced_lighting(RID, RID, RID)")
	check(defaults == 1, "whose last argument can be left out")

	# No graphics card, or none that can: says so, and the calls do nothing.
	if DisplayServer.get_name() == "headless":
		check(RenderingServer.get_fsr3_upscaler_versions().is_empty(), "headless: no FSR 3")
		check(RenderingServer.get_fsr3_upscaler_version() == "", "headless: no version of it")
		check(RenderingServer.get_fsr3_upscaler_unavailable_reason() != "", "headless: says why (%s)" % RenderingServer.get_fsr3_upscaler_unavailable_reason())
		check(RenderingServer.get_dlss_upscaler_version() == "", "headless: no DLSS version")
		check(RenderingServer.get_dlss_upscaler_unavailable_reason() != "", "headless: says why no DLSS (%s)" % RenderingServer.get_dlss_upscaler_unavailable_reason())
		root.scaling_3d_mode = Viewport.SCALING_3D_MODE_FSR3
		root.reset_temporal_upscaler()
		await process_frame
		root.scaling_3d_mode = Viewport.SCALING_3D_MODE_DLSS
		root.reset_temporal_upscaler()
		await process_frame
		check(true, "headless: choosing it anyway is harmless")
