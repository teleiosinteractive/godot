/**************************************************************************/
/*  dlss_upscaler.h                                                       */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "core/string/ustring.h"
#include "core/templates/rid.h"

namespace RendererRD {

class DLSSContext {
public:
	void *ngx_handle = nullptr;
	void *ngx_params = nullptr;
	Size2i internal_size;
	Size2i target_size;
	bool first_frame = true;
	bool create_failed = false;

	~DLSSContext();
};

class DLSSEffect {
public:
	struct Parameters {
		DLSSContext *context = nullptr;
		Size2i internal_size;
		Size2i target_size;
		RID color;
		RID depth;
		RID velocity; // Dense per-pixel motion vectors (prev_uv - curr_uv), unjittered.
		RID output;
		Vector2 jitter; // Render-pixel jitter offset (+taa_jitter * internal_size * 0.5).
		float delta_time = 0.0f; // Seconds (converted to milliseconds internally).
		bool reset_accumulation = false;
	};

	DLSSEffect();
	~DLSSEffect();

	static bool is_supported();
	static String get_unavailable_reason(); // Empty if supported.
	static String get_active_version();

	DLSSContext *create_context(Size2i p_internal_size, Size2i p_target_size);
	void upscale(const Parameters &p_params);
};

} // namespace RendererRD
