extends "res://base.gd"
## What ray tracing in a game needs of Godot itself, which is marked experimental: rays traced in compute
## shaders against a scene that is built again every frame, and pictures of the sky.

const SHADER := """
#version 460
#extension GL_EXT_ray_query : require
layout(local_size_x = 1) in;
layout(set = 0, binding = 0) uniform accelerationStructureEXT scene;
layout(std430, set = 0, binding = 1) buffer Rays { vec4 rays[]; }; // From and mask in; distance, instance, number, triangle out.
void main() {
	vec4 ray = rays[gl_WorkGroupID.x];
	rayQueryEXT rq;
	rayQueryInitializeEXT(rq, scene, gl_RayFlagsOpaqueEXT, uint(ray.w), ray.xyz, 0.01, vec3(0.0, -1.0, 0.0), 100.0);
	while (rayQueryProceedEXT(rq)) {}
	rays[gl_WorkGroupID.x] = rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT ? vec4(-1.0)
		: vec4(rayQueryGetIntersectionTEXT(rq, true), rayQueryGetIntersectionInstanceIdEXT(rq, true),
			rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true), rayQueryGetIntersectionPrimitiveIndexEXT(rq, true));
}
"""

var rd: RenderingDevice
var results := []


func _run() -> void:
	rd = RenderingServer.get_rendering_device()
	if rd == null or not rd.has_feature(RenderingDevice.SUPPORTS_RAY_QUERY):
		skip("this graphics card can't trace rays")
	else:
		RenderingServer.call_on_render_thread(_trace)
		await frames(3)
		check(results.size() == 3, "the scene was built and traced three times")
		for turn in results.size():
			var hits: PackedFloat32Array = results[turn]
			var up := float(turn) # The second square is a metre higher each time.
			check(near(hits[0], 10.0, 0.001) and hits[1] == 0.0 and hits[2] == 7.0, "a ray meets the first square (%s)" % hits.slice(0, 4))
			check(near(hits[4], 10.0 - up, 0.001) and hits[5] == 1.0 and hits[6] == 8.0, "and the second where it is now (%s)" % hits.slice(4, 8))
			check(hits[8] == -1.0, "passes by where nothing is")
			check(hits[12] == -1.0, "and through what its mask leaves out")
	await _sky()


func _trace() -> void:
	var source := RDShaderSource.new()
	source.source_compute = SHADER
	var spirv := rd.shader_compile_spirv_from_source(source)
	if spirv.compile_error_compute != "":
		push_error(spirv.compile_error_compute)
		return
	var shader := rd.shader_create_from_spirv(spirv)
	var pipeline := rd.compute_pipeline_create(shader)
	var bits := RenderingDevice.BUFFER_CREATION_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT | RenderingDevice.BUFFER_CREATION_DEVICE_ADDRESS_BIT
	var points := PackedFloat32Array([-1, 0, -1, 1, 0, -1, 1, 0, 1, -1, 0, 1]).to_byte_array()
	var corners := PackedInt32Array([0, 1, 2, 0, 2, 3]).to_byte_array()
	var vertices := rd.vertex_buffer_create(points.size(), points, bits)
	var indices := rd.index_buffer_create(6, RenderingDevice.INDEX_BUFFER_FORMAT_UINT32, corners, false, bits)
	var square := RDAccelerationStructureGeometry.new()
	square.flags = RenderingDevice.ACCELERATION_STRUCTURE_GEOMETRY_OPAQUE_BIT
	square.vertex_buffer = vertices
	square.vertex_stride = 12
	square.vertex_count = 4
	square.vertex_format = RenderingDevice.DATA_FORMAT_R32G32B32_SFLOAT
	square.index_buffer = indices
	square.index_count = 6
	var blas := rd.blas_create([square], RenderingDevice.ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT)
	rd.blas_build(blas)
	var tlas := rd.tlas_create(8, RenderingDevice.ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT)
	for turn in 3:
		var instances: Array[RDAccelerationStructureInstance] = []
		for i in 2:
			var instance := RDAccelerationStructureInstance.new()
			instance.blas = blas
			instance.transform = Transform3D(Basis(), Vector3(i * 5, turn * i, 0))
			instance.id = 7 + i
			instance.mask = 1 + i
			instance.hit_sbt_range = RenderingDevice.INVALID_ID
			instance.flags = RenderingDevice.ACCELERATION_STRUCTURE_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT
			instances.append(instance)
		if rd.tlas_build(tlas, instances) != OK:
			return
		var rays := PackedFloat32Array([0, 10, 0, 255, 5, 10, 0, 255, 2.5, 10, 0, 255, 5, 10, 0, 1]).to_byte_array()
		var buffer := rd.storage_buffer_create(rays.size(), rays)
		var bound: Array[RDUniform] = []
		for pair in [[RenderingDevice.UNIFORM_TYPE_ACCELERATION_STRUCTURE, tlas], [RenderingDevice.UNIFORM_TYPE_STORAGE_BUFFER, buffer]]:
			var uniform := RDUniform.new()
			uniform.uniform_type = pair[0]
			uniform.binding = bound.size()
			uniform.add_id(pair[1])
			bound.append(uniform)
		var set_rid := rd.uniform_set_create(bound, shader, 0)
		var list := rd.compute_list_begin()
		rd.compute_list_bind_compute_pipeline(list, pipeline)
		rd.compute_list_bind_uniform_set(list, set_rid, 0)
		rd.compute_list_dispatch(list, 4, 1, 1)
		rd.compute_list_end()
		results.append(rd.buffer_get_data(buffer).to_float32_array())
		rd.free_rid(set_rid)
		rd.free_rid(buffer)
	for rid: RID in [tlas, blas, indices, vertices, pipeline, shader]:
		rd.free_rid(rid)


func _sky() -> void:
	var camera := Camera3D.new()
	root.add_child(camera)
	var around := WorldEnvironment.new()
	var sky := Sky.new()
	var material := ProceduralSkyMaterial.new()
	material.sky_top_color = Color.BLUE
	material.sky_horizon_color = Color.BLUE
	material.ground_bottom_color = Color.RED
	material.ground_horizon_color = Color.RED
	sky.sky_material = material
	around.environment = Environment.new()
	around.environment.background_mode = Environment.BG_SKY
	around.environment.sky = sky
	root.add_child(around)
	await frames(10)
	for irradiance: bool in [false, true]:
		var seen := RenderingServer.sky_bake_panorama(sky.get_rid(), 0.5, irradiance, Vector2i(32, 16))
		var what := "ambient light" if irradiance else "picture"
		if seen == null or seen.is_empty():
			check(false, "the sky's %s can be had" % what)
			continue
		var up := seen.get_pixel(16, 0)
		var down := seen.get_pixel(16, 15)
		check(near(up.b, 0.5, 0.15) and up.r < 0.15 and near(down.r, 0.5, 0.15) and down.b < 0.15,
			"the sky's %s has its colours, energy and right way up (%s, %s)" % [what, up, down])
