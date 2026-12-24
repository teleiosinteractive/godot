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
#include "core/templates/rid.h"

namespace RendererRD {

class FSR3Context {
public:
	void *ffx_ctx = nullptr;
	Size2i internal_size;
	Size2i target_size;
	String provider_version;
	uint64_t provider_version_id = 0;
	bool first_frame = true;

	~FSR3Context();
};

class FSR3Effect {
public:
	struct Parameters {
		FSR3Context *context = nullptr;
		Size2i internal_size;
		Size2i target_size;
		float sharpness = 0.0f;
		RID color;
		RID depth;
		RID velocity;
		RID exposure;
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
	static String get_active_version();

	FSR3Context *create_context(Size2i p_internal_size, Size2i p_target_size);
	void upscale(const Parameters &p_params);
};

} // namespace RendererRD
