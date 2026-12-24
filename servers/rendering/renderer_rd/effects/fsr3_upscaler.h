/**************************************************************************/
/*  fsr3_upscaler.h                                                       */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/

#pragma once

#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "core/string/ustring.h"
#include "core/variant/variant.h"
#include "core/templates/rid.h"
#include "servers/rendering/renderer_rd/shaders/effects/fsr3_reactive_mask.glsl.gen.h"

namespace RendererRD {

class FSR3Context {
public:
	void *ffx_ctx = nullptr;
	Size2i internal_size;
	Size2i target_size;
	String provider_version;
	uint64_t provider_version_id = 0;
	bool uses_reactive_mask = true;
	bool first_frame = true;

	~FSR3Context();
};

class FSR3Effect {
	struct ReactiveMask {
		Fsr3ReactiveMaskShaderRD shader;
		RID shader_version;
		RID pipeline;
	} reactive_mask;

public:
	struct Parameters {
		FSR3Context *context = nullptr;
		Size2i internal_size;
		Size2i target_size;
		float sharpness = 0.0f;
		RID color;
		RID depth;
		RID velocity; // Must be valid for every pixel: unlike Godot's FSR 2, AMD's DLL doesn't derive missing vectors from depth.
		RID reactive; // Optional, see make_reactive_mask().
		RID output;
		float z_near = 0.0f;
		float z_far = 0.0f;
		float fovy = 0.0f; // Vertical FOV in degrees (converted to radians internally).
		Vector2 jitter;
		float delta_time = 0.0f; // Seconds (converted to milliseconds internally).
		bool reset_accumulation = false;
	};

	FSR3Effect();
	~FSR3Effect();

	static bool is_supported();
	static String get_unavailable_reason(); // Empty if it's supported.

	static PackedStringArray get_versions(); // The default one first.
	static void select_version(const String &p_version); // Empty for the default one.
	static uint64_t get_selected_version_id(); // 0 for the default one.
	static String get_active_version();

	// p_version_id is one of the DLL's, see get_selected_version_id().
	FSR3Context *create_context(Size2i p_internal_size, Size2i p_target_size, uint64_t p_version_id = 0);
	// Writes a mask of the alpha-blended parts of p_color to p_mask (R8 UNORM). AMD's DLL makes its own view of a
	// texture's image, so it can't be given a swizzled view of the color texture as FSR 2 is.
	void make_reactive_mask(RID p_color, RID p_mask, Size2i p_size);
	void upscale(const Parameters &p_params);
};

} // namespace RendererRD
