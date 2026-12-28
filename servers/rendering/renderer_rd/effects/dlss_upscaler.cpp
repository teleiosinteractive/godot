/**************************************************************************/
/*  dlss_upscaler.cpp                                                     */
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

#include "dlss_upscaler.h"

#include "core/math/math_funcs.h"
#include "servers/rendering/rendering_device.h"

#if defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED) && defined(NVIDIA_DLSS_ENABLED)

#include "drivers/vulkan/rendering_device_driver_vulkan.h"

#include <nvsdk_ngx_helpers_vk.h>

using namespace RendererRD;

namespace {

static RenderingDeviceDriverVulkan *get_vk_driver() {
	RenderingDevice *rd = RD::get_singleton();
	if (rd == nullptr) {
		return nullptr;
	}
	RenderingDeviceDriver *rdd = rd->get_device_driver();
	if (rdd == nullptr || rdd->get_api_name() != "Vulkan") {
		return nullptr;
	}
	return static_cast<RenderingDeviceDriverVulkan *>(rdd);
}

static NVSDK_NGX_PerfQuality_Value choose_perf_quality(Size2i p_internal_size, Size2i p_target_size) {
	if (p_internal_size.width >= p_target_size.width && p_internal_size.height >= p_target_size.height) {
		return NVSDK_NGX_PerfQuality_Value_DLAA;
	}
	const float ratio = float(p_internal_size.width) / float(MAX(p_target_size.width, 1));
	if (ratio >= 0.99f) {
		return NVSDK_NGX_PerfQuality_Value_DLAA;
	}
	if (ratio >= 0.62f) {
		return NVSDK_NGX_PerfQuality_Value_MaxQuality;
	}
	if (ratio >= 0.54f) {
		return NVSDK_NGX_PerfQuality_Value_Balanced;
	}
	if (ratio >= 0.41f) {
		return NVSDK_NGX_PerfQuality_Value_MaxPerf;
	}
	return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
}

static NVSDK_NGX_Resource_VK make_ngx_resource_from_rid(RenderingDevice *p_rd, RID p_rid, bool p_is_depth, bool p_read_write) {
	if (!p_rid.is_valid()) {
		return NVSDK_NGX_Resource_VK{};
	}
	VkImage vk_image = reinterpret_cast<VkImage>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_rid));
	VkImageView vk_view = reinterpret_cast<VkImageView>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_VIEW, p_rid));
	if (vk_image == VK_NULL_HANDLE || vk_view == VK_NULL_HANDLE) {
		return NVSDK_NGX_Resource_VK{};
	}
	VkFormat vk_format = static_cast<VkFormat>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_DATA_FORMAT, p_rid));
	RD::TextureFormat tf = p_rd->texture_get_format(p_rid);

	VkImageSubresourceRange subresource_range = {};
	subresource_range.aspectMask = p_is_depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	subresource_range.baseMipLevel = 0;
	subresource_range.levelCount = MAX(tf.mipmaps, 1u);
	subresource_range.baseArrayLayer = 0;
	subresource_range.layerCount = 1;

	return NVSDK_NGX_Create_ImageView_Resource_VK(vk_view, vk_image, subresource_range, vk_format, tf.width, tf.height, p_read_write);
}

struct DLSSCallbackArgs {
	DLSSContext *context = nullptr;
	NVSDK_NGX_Resource_VK color = {};
	NVSDK_NGX_Resource_VK depth = {};
	NVSDK_NGX_Resource_VK velocity = {};
	NVSDK_NGX_Resource_VK output = {};
	Size2i internal_size;
	Size2i target_size;
	Vector2 jitter;
	float delta_time_ms = 16.67f;
	bool reset = false;
};

static String ngx_result_string(NVSDK_NGX_Result p_res) {
	const wchar_t *wstr = GetNGXResultAsString(p_res);
	return wstr != nullptr ? String(wstr) : vformat("0x%08x", uint32_t(p_res));
}

static void dlss_driver_callback(RDD *p_driver, RDD::CommandBufferID p_command_buffer, void *p_userdata) {
	DLSSCallbackArgs *args = static_cast<DLSSCallbackArgs *>(p_userdata);
	if (args == nullptr) {
		return;
	}
	DLSSContext *ctx = args->context;
	if (ctx == nullptr || ctx->ngx_params == nullptr || ctx->create_failed) {
		memdelete(args);
		return;
	}

	RenderingDeviceDriverVulkan *vk = static_cast<RenderingDeviceDriverVulkan *>(p_driver);
	VkCommandBuffer vk_cmd = vk->get_vk_command_buffer(p_command_buffer);
	if (vk_cmd == VK_NULL_HANDLE) {
		memdelete(args);
		return;
	}

	NVSDK_NGX_Parameter *ngx_params = static_cast<NVSDK_NGX_Parameter *>(ctx->ngx_params);

	// NGX Vulkan feature creation requires an open, recording command buffer, so create lazily on the first evaluate.
	if (ctx->ngx_handle == nullptr) {
		NVSDK_NGX_PerfQuality_Value perf_quality = choose_perf_quality(ctx->internal_size, ctx->target_size);

		// Use NVIDIA's default Transformer presets (Preset K for DLAA/Quality/Balanced, Preset M for Performance,
		// Preset L for Ultra Performance in DLSS 4.5 / 310.x) while preserving OTA preset improvements.
		NVSDK_NGX_Parameter_SetUI(ngx_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_DLSS_Hint_Render_Preset_Default);
		NVSDK_NGX_Parameter_SetUI(ngx_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, NVSDK_NGX_DLSS_Hint_Render_Preset_Default);
		NVSDK_NGX_Parameter_SetUI(ngx_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_DLSS_Hint_Render_Preset_Default);
		NVSDK_NGX_Parameter_SetUI(ngx_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, NVSDK_NGX_DLSS_Hint_Render_Preset_Default);
		NVSDK_NGX_Parameter_SetUI(ngx_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, NVSDK_NGX_DLSS_Hint_Render_Preset_Default);

		NVSDK_NGX_DLSS_Create_Params create_params = {};
		create_params.Feature.InWidth = uint32_t(ctx->internal_size.width);
		create_params.Feature.InHeight = uint32_t(ctx->internal_size.height);
		create_params.Feature.InTargetWidth = uint32_t(ctx->target_size.width);
		create_params.Feature.InTargetHeight = uint32_t(ctx->target_size.height);
		create_params.Feature.InPerfQualityValue = perf_quality;
		create_params.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR |
				NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
				NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
				NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
		create_params.InEnableOutputSubrects = false;

		NVSDK_NGX_Handle *handle = nullptr;
		NVSDK_NGX_Result create_res = NGX_VULKAN_CREATE_DLSS_EXT1(
				vk->get_vk_device(),
				vk_cmd,
				1,
				1,
				&handle,
				ngx_params,
				&create_params);
		if (NVSDK_NGX_FAILED(create_res) || handle == nullptr) {
			ctx->create_failed = true;
			ERR_PRINT_ONCE(vformat("DLSS: NGX_VULKAN_CREATE_DLSS_EXT1 failed (%s) for %dx%d -> %dx%d (mode %d).",
					ngx_result_string(create_res),
					ctx->internal_size.width, ctx->internal_size.height,
					ctx->target_size.width, ctx->target_size.height,
					int(perf_quality)));
			memdelete(args);
			return;
		}
		ctx->ngx_handle = handle;
		print_verbose(vformat("DLSS: Created upscaler context %dx%d -> %dx%d (PerfQuality=%d).",
				ctx->internal_size.width, ctx->internal_size.height,
				ctx->target_size.width, ctx->target_size.height,
				int(perf_quality)));
	}

	NVSDK_NGX_VK_DLSS_Eval_Params eval_params = {};
	eval_params.Feature.pInColor = &args->color;
	eval_params.Feature.pInOutput = &args->output;
	eval_params.Feature.InSharpness = 0.0f;
	eval_params.pInDepth = &args->depth;
	eval_params.pInMotionVectors = &args->velocity;
	// Godot shifts clip positions by +taa_jitter, moving rasterized pixels by +jitter; DLSS expects the offset
	// from the rasterized sample back to the unjittered pixel center (same direction convention as motion vectors).
	eval_params.InJitterOffsetX = -args->jitter.x;
	eval_params.InJitterOffsetY = -args->jitter.y;
	eval_params.InRenderSubrectDimensions.Width = uint32_t(args->internal_size.width);
	eval_params.InRenderSubrectDimensions.Height = uint32_t(args->internal_size.height);
	eval_params.InReset = args->reset ? 1 : 0;
	eval_params.InMVScaleX = float(args->internal_size.width);
	eval_params.InMVScaleY = float(args->internal_size.height);
	eval_params.InPreExposure = 1.0f;
	eval_params.InExposureScale = 1.0f;
	eval_params.InFrameTimeDeltaInMsec = MAX(args->delta_time_ms, 0.1f);

	NVSDK_NGX_Handle *handle = static_cast<NVSDK_NGX_Handle *>(ctx->ngx_handle);
	NVSDK_NGX_Result eval_res = NGX_VULKAN_EVALUATE_DLSS_EXT(vk_cmd, handle, ngx_params, &eval_params);
	if (NVSDK_NGX_FAILED(eval_res)) {
		ERR_PRINT_ONCE(vformat("DLSS: NGX_VULKAN_EVALUATE_DLSS_EXT failed (%s).", ngx_result_string(eval_res)));
	}

	memdelete(args);
}

} // namespace

DLSSContext::~DLSSContext() {
	if (ngx_handle != nullptr || ngx_params != nullptr) {
		RenderingDeviceDriverVulkan *vk = get_vk_driver();
		if (vk != nullptr && vk->get_vk_device() != VK_NULL_HANDLE) {
			PFN_vkGetDeviceProcAddr get_proc = vk->get_vk_device_proc_addr();
			if (get_proc != nullptr) {
				PFN_vkDeviceWaitIdle wait_idle = reinterpret_cast<PFN_vkDeviceWaitIdle>(get_proc(vk->get_vk_device(), "vkDeviceWaitIdle"));
				if (wait_idle != nullptr) {
					wait_idle(vk->get_vk_device());
				}
			}
		}
		if (ngx_handle != nullptr) {
			NVSDK_NGX_VULKAN_ReleaseFeature(static_cast<NVSDK_NGX_Handle *>(ngx_handle));
			ngx_handle = nullptr;
		}
		if (ngx_params != nullptr) {
			NVSDK_NGX_VULKAN_DestroyParameters(static_cast<NVSDK_NGX_Parameter *>(ngx_params));
			ngx_params = nullptr;
		}
	}
}

DLSSEffect::DLSSEffect() {
}

DLSSEffect::~DLSSEffect() {
}

bool DLSSEffect::is_supported() {
	RenderingDevice *rd = RD::get_singleton();
	return rd != nullptr && rd->has_feature(RD::SUPPORTS_DLSS_UPSCALER) && get_vk_driver() != nullptr;
}

String DLSSEffect::get_unavailable_reason() {
	RenderingDeviceDriverVulkan *vk = get_vk_driver();
	if (vk == nullptr) {
		return "The Vulkan rendering driver is required.";
	}
	String reason;
	vk->is_dlss_upscaler_supported(&reason, nullptr);
	return reason;
}

String DLSSEffect::get_active_version() {
	RenderingDeviceDriverVulkan *vk = get_vk_driver();
	if (vk == nullptr) {
		return String();
	}
	String version;
	if (!vk->is_dlss_upscaler_supported(nullptr, &version)) {
		return String();
	}
	return version;
}

DLSSContext *DLSSEffect::create_context(Size2i p_internal_size, Size2i p_target_size) {
	if (!is_supported()) {
		return nullptr;
	}
	// DLSS requires target >= 64x32 and render >= 32x32.
	if (p_target_size.width < 64 || p_target_size.height < 32 || p_internal_size.width < 32 || p_internal_size.height < 32) {
		return nullptr;
	}

	NVSDK_NGX_Parameter *ngx_params = nullptr;
	NVSDK_NGX_Result res = NVSDK_NGX_VULKAN_AllocateParameters(&ngx_params);
	if (NVSDK_NGX_FAILED(res) || ngx_params == nullptr) {
		ERR_PRINT_ONCE(vformat("DLSS: NVSDK_NGX_VULKAN_AllocateParameters failed (%s). Falling back to FSR 2.", ngx_result_string(res)));
		return nullptr;
	}

	DLSSContext *context = memnew(DLSSContext);
	context->ngx_params = ngx_params;
	context->internal_size = p_internal_size;
	context->target_size = p_target_size;
	context->first_frame = true;
	context->create_failed = false;
	return context;
}

void DLSSEffect::upscale(const Parameters &p_params) {
	ERR_FAIL_NULL(p_params.context);
	ERR_FAIL_NULL(p_params.context->ngx_params);
	if (p_params.context->create_failed) {
		return;
	}

	RenderingDevice *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	DLSSCallbackArgs *args = memnew(DLSSCallbackArgs);
	args->context = p_params.context;
	args->color = make_ngx_resource_from_rid(rd, p_params.color, false, false);
	args->depth = make_ngx_resource_from_rid(rd, p_params.depth, true, false);
	args->velocity = make_ngx_resource_from_rid(rd, p_params.velocity, false, false);
	args->output = make_ngx_resource_from_rid(rd, p_params.output, false, true);
	args->internal_size = p_params.internal_size;
	args->target_size = p_params.target_size;
	args->jitter = p_params.jitter;
	args->delta_time_ms = p_params.delta_time * 1000.0f;
	args->reset = p_params.reset_accumulation || p_params.context->first_frame;
	p_params.context->first_frame = false;

	RD::CallbackResource res[4];
	res[0].rid = p_params.color;
	res[0].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	res[1].rid = p_params.depth;
	res[1].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	res[2].rid = p_params.velocity;
	res[2].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	res[3].rid = p_params.output;
	res[3].usage = RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE;

	Error err = rd->driver_callback_add(dlss_driver_callback, args, VectorView<RD::CallbackResource>(res, 4));
	if (err != OK) {
		memdelete(args);
	}
}

#else

using namespace RendererRD;

DLSSContext::~DLSSContext() {}
DLSSEffect::DLSSEffect() {}
DLSSEffect::~DLSSEffect() {}
bool DLSSEffect::is_supported() { return false; }

String DLSSEffect::get_unavailable_reason() {
#if !defined(WINDOWS_ENABLED)
	return "Only Windows is supported, with the Vulkan rendering driver.";
#elif !defined(VULKAN_ENABLED)
	return "The Vulkan rendering driver is required.";
#else
	return "This build was compiled without the NVIDIA DLSS SDK.";
#endif
}

String DLSSEffect::get_active_version() { return String(); }
DLSSContext *DLSSEffect::create_context(Size2i, Size2i) { return nullptr; }
void DLSSEffect::upscale(const Parameters &) {}

#endif // defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED) && defined(NVIDIA_DLSS_ENABLED)
