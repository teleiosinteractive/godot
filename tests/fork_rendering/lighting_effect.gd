extends CompositorEffect
## Gives the picture ray traced lighting that is the same all over, and notes what it has to work with.

var visibility := Color.WHITE
var reflections := Color(0, 0, 0, 0)
var indirect := Color(0, 0, 0, 0)
## Which of them are given at all.
var gives_visibility := true
var gives_reflections := true
var gives_indirect := false
## Frames left to give them.
var turns := 1 << 30
## What the picture's buffers were like the last time.
var seen := {}
var _made := {}


func _init() -> void:
	effect_callback_type = EFFECT_CALLBACK_TYPE_PRE_OPAQUE
	access_resolved_depth = true
	needs_normal_roughness = true


func _render_callback(_type: int, data: RenderData) -> void:
	var buffers: RenderSceneBuffersRD = data.get_render_scene_buffers()
	var rd := RenderingServer.get_rendering_device()
	var normals := &"normal_roughness"
	seen = {"size": buffers.get_internal_size(), "normals": buffers.has_texture(&"forward_clustered", normals)}
	if seen.normals:
		var format := rd.texture_get_format(buffers.get_texture(&"forward_clustered", normals))
		seen.normals_samples = format.samples
		seen.normals_size = Vector2i(format.width, format.height)
	seen.depth_samples = rd.texture_get_format(buffers.get_depth_layer(0, false)).samples
	if turns <= 0:
		return
	turns -= 1
	buffers.set_ray_traced_lighting(_texture(rd, visibility) if gives_visibility else RID(),
			_texture(rd, reflections) if gives_reflections else RID(), _texture(rd, indirect) if gives_indirect else RID())


func _texture(rd: RenderingDevice, color: Color) -> RID:
	if not _made.has(color):
		var format := RDTextureFormat.new()
		format.width = 8
		format.height = 8
		format.format = RenderingDevice.DATA_FORMAT_R32G32B32A32_SFLOAT
		format.usage_bits = RenderingDevice.TEXTURE_USAGE_SAMPLING_BIT
		var texels := PackedColorArray()
		texels.resize(64)
		texels.fill(color)
		_made[color] = rd.texture_create(format, RDTextureView.new(), [texels.to_byte_array()])
	return _made[color]


func free_textures() -> void:
	for texture: RID in _made.values():
		RenderingServer.get_rendering_device().free_rid(texture)
	_made.clear()
