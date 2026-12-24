/**************************************************************************/
/*  fsr3_upscaler.cpp                                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/

#include "fsr3_upscaler.h"

#include "core/math/math_funcs.h"
#include "servers/rendering/rendering_device.h"

#if defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED)

#include "drivers/vulkan/fidelityfx_vulkan.h"
#include "drivers/vulkan/rendering_device_driver_vulkan.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

#include <api/include/ffx_api.h>
#include <api/include/ffx_api_types.h>
#include <api/include/vk/ffx_api_vk.h>
#include <upscalers/include/ffx_upscale.h>

using namespace RendererRD;

namespace {

// Guards the versions below, which are used by both the main and the rendering threads.
static BinaryMutex version_mutex;
// The version asked for, if it isn't the default one.
static uint64_t selected_version_id = 0;
static String selected_version;
// Version of the last context created. It's what's really in use, which a driver override can make differ from
// the one asked for. Empty until there is a context of the version asked for.
static String active_version;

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

static void ffx_message_callback(uint32_t p_type, const wchar_t *p_message) {
	if (p_message == nullptr) {
		return;
	}
	String msg(p_message);
	if (p_type == FFX_API_MESSAGE_TYPE_ERROR) {
		ERR_PRINT("FSR3 [FFX Error]: " + msg);
	} else {
		WARN_PRINT("FSR3 [FFX Warning]: " + msg);
	}
}

struct FSR3CallbackArgs {
	FSR3Context *context = nullptr;
	FfxApiResource color = {};
	FfxApiResource depth = {};
	FfxApiResource velocity = {};
	FfxApiResource reactive = {};
	FfxApiResource output = {};
	Size2i internal_size;
	Size2i target_size;
	Vector2 jitter;
	float sharpness = 0.0f;
	float delta_time_ms = 16.67f;
	float z_near = 0.05f;
	float z_far = 4000.0f;
	float fovy_rad = 1.0f;
	bool reset = false;
};

static FfxApiResource make_vk_resource_from_rid(RenderingDevice *p_rd, RID p_rid, uint32_t p_state, uint32_t p_extra_usage = 0) {
	if (!p_rid.is_valid()) {
		return FfxApiResource{};
	}
	uint64_t native_img = p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_rid);
	if (native_img == 0) {
		return FfxApiResource{};
	}
	VkFormat vk_format = static_cast<VkFormat>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_DATA_FORMAT, p_rid));
	RD::TextureFormat tf = p_rd->texture_get_format(p_rid);

	FfxApiResourceDescription desc = {};
	desc.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
	desc.format = ffxApiGetSurfaceFormatVK(vk_format);
	desc.width = tf.width;
	desc.height = tf.height;
	desc.depth = MAX(tf.array_layers, 1u);
	desc.mipCount = MAX(tf.mipmaps, 1u);
	desc.flags = FFX_API_RESOURCE_FLAGS_NONE;
	desc.usage = FFX_API_RESOURCE_USAGE_READ_ONLY;
	if (ffxApiIsDepthFormat(vk_format)) {
		desc.usage |= FFX_API_RESOURCE_USAGE_DEPTHTARGET;
	}
	if (ffxApiIsStencilFormat(vk_format)) {
		desc.usage |= FFX_API_RESOURCE_USAGE_STENCILTARGET;
	}
	if ((tf.usage_bits & RD::TEXTURE_USAGE_STORAGE_BIT) != 0) {
		desc.usage |= FFX_API_RESOURCE_USAGE_UAV;
	}
	desc.usage |= p_extra_usage;

	return ffxApiGetResourceVK(reinterpret_cast<void *>(native_img), desc, p_state);
}

static void fsr3_driver_callback(RDD *p_driver, RDD::CommandBufferID p_command_buffer, void *p_userdata) {
	FSR3CallbackArgs *args = static_cast<FSR3CallbackArgs *>(p_userdata);
	if (args == nullptr) {
		return;
	}
	const FidelityFXVulkan *ffx = FidelityFXVulkan::get();
	if (args->context == nullptr || args->context->ffx_ctx == nullptr || ffx == nullptr) {
		memdelete(args);
		return;
	}

	RenderingDeviceDriverVulkan *vk = static_cast<RenderingDeviceDriverVulkan *>(p_driver);
	VkCommandBuffer vk_cmd = vk->get_vk_command_buffer(p_command_buffer);
	if (vk_cmd == VK_NULL_HANDLE) {
		memdelete(args);
		return;
	}

	ffxDispatchDescUpscale dispatch = {};
	dispatch.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
	dispatch.header.pNext = nullptr;
	dispatch.commandList = reinterpret_cast<void *>(vk_cmd);

	dispatch.color = args->color;
	dispatch.depth = args->depth;
	dispatch.motionVectors = args->velocity;
	dispatch.reactive = args->reactive; // Optional.
	dispatch.output = args->output;

	dispatch.jitterOffset.x = args->jitter.x;
	dispatch.jitterOffset.y = args->jitter.y;
	dispatch.motionVectorScale.x = float(args->internal_size.width);
	dispatch.motionVectorScale.y = float(args->internal_size.height);
	dispatch.renderSize.width = uint32_t(args->internal_size.width);
	dispatch.renderSize.height = uint32_t(args->internal_size.height);
	dispatch.upscaleSize.width = uint32_t(args->target_size.width);
	dispatch.upscaleSize.height = uint32_t(args->target_size.height);
	dispatch.enableSharpening = (args->sharpness > 1e-6f);
	dispatch.sharpness = CLAMP(args->sharpness, 0.0f, 1.0f);
	dispatch.frameTimeDelta = MAX(args->delta_time_ms, 0.1f);
	dispatch.preExposure = 1.0f;
	dispatch.reset = args->reset;
	dispatch.cameraNear = args->z_near;
	dispatch.cameraFar = args->z_far;
	dispatch.cameraFovAngleVertical = args->fovy_rad;
	dispatch.viewSpaceToMetersFactor = 1.0f;
	dispatch.flags = 0;

	ffxContext ctx = args->context->ffx_ctx;
	ffxReturnCode_t rc = ffx->Dispatch(&ctx, &dispatch.header);
	if (rc != FFX_API_RETURN_OK) {
		ERR_PRINT_ONCE(vformat("FSR3: ffxDispatch failed with code %d.", int(rc)));
	}

	memdelete(args);
}

} // namespace

FSR3Context::~FSR3Context() {
	const FidelityFXVulkan *ffx = FidelityFXVulkan::get();
	if (ffx_ctx != nullptr && ffx != nullptr) {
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
		ffx->DestroyContext(&ffx_ctx, nullptr);
		ffx_ctx = nullptr;
	}
}

FSR3Effect::FSR3Effect() {
}

FSR3Effect::~FSR3Effect() {
	if (reactive_mask.shader_version.is_valid()) {
		reactive_mask.shader.version_free(reactive_mask.shader_version);
	}
}

bool FSR3Effect::is_supported() {
	RenderingDevice *rd = RD::get_singleton();
	return rd != nullptr && rd->has_feature(RD::SUPPORTS_FSR3_UPSCALER) && get_vk_driver() != nullptr;
}

String FSR3Effect::get_unavailable_reason() {
	RenderingDeviceDriverVulkan *vk = get_vk_driver();
	if (vk == nullptr) {
		return "The Vulkan rendering driver is required.";
	}
	String reason;
	vk->get_fsr3_upscaler_versions(&reason);
	return reason;
}

PackedStringArray FSR3Effect::get_versions() {
	PackedStringArray names;
	RenderingDeviceDriverVulkan *vk = get_vk_driver();
	if (vk != nullptr) {
		for (const Pair<uint64_t, String> &version : vk->get_fsr3_upscaler_versions()) {
			names.push_back(version.second);
		}
	}
	return names;
}

void FSR3Effect::select_version(const String &p_version) {
	uint64_t id = 0;
	if (!p_version.is_empty()) {
		RenderingDeviceDriverVulkan *vk = get_vk_driver();
		if (vk != nullptr) {
			for (const Pair<uint64_t, String> &version : vk->get_fsr3_upscaler_versions()) {
				if (version.second == p_version) {
					id = version.first;
					break;
				}
			}
		}
		ERR_FAIL_COND_MSG(id == 0, vformat("FSR3: Version \"%s\" isn't available. The versions available are: [%s].", p_version, String(", ").join(get_versions())));
	}

	MutexLock lock(version_mutex);
	if (id != selected_version_id) {
		// The rendering thread makes a new context when it next draws.
		selected_version_id = id;
		selected_version = p_version;
		active_version = String();
	}
}

uint64_t FSR3Effect::get_selected_version_id() {
	MutexLock lock(version_mutex);
	return selected_version_id;
}

String FSR3Effect::get_active_version() {
	{
		MutexLock lock(version_mutex);
		if (!active_version.is_empty()) {
			return active_version;
		}
		if (!selected_version.is_empty()) {
			return selected_version;
		}
	}
	const PackedStringArray versions = get_versions();
	return versions.is_empty() ? String() : versions[0];
}

FSR3Context *FSR3Effect::create_context(Size2i p_internal_size, Size2i p_target_size, uint64_t p_version_id) {
	if (!is_supported()) {
		return nullptr;
	}

	RenderingDeviceDriverVulkan *vk = get_vk_driver();
	ERR_FAIL_NULL_V(vk, nullptr);
	const FidelityFXVulkan *ffx = FidelityFXVulkan::get();
	ERR_FAIL_NULL_V(ffx, nullptr);

	VkDeviceContext dev_ctx = {};
	dev_ctx.vkDevice = vk->get_vk_device();
	dev_ctx.vkPhysicalDevice = vk->get_vk_physical_device();
	dev_ctx.vkDeviceProcAddr = vk->get_vk_device_proc_addr();
	ERR_FAIL_COND_V(dev_ctx.vkDevice == VK_NULL_HANDLE || dev_ctx.vkPhysicalDevice == VK_NULL_HANDLE || dev_ctx.vkDeviceProcAddr == nullptr, nullptr);

	ffxCreateContextDescUpscaleVersion ver_desc = {};
	ver_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
	ver_desc.header.pNext = nullptr;
	ver_desc.version = FFX_UPSCALER_VERSION;

	ffxCreateBackendVKDesc backend_desc = {};
	backend_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
	backend_desc.header.pNext = &ver_desc.header;
	backend_desc.deviceContext = dev_ctx;

	ffxOverrideVersion override_desc = {};
	override_desc.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
	override_desc.versionId = p_version_id;
	if (p_version_id != 0) {
		ver_desc.header.pNext = &override_desc.header;
	}

	ffxCreateContextDescUpscale create_desc = {};
	create_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
	create_desc.header.pNext = &backend_desc.header;
	create_desc.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE |
			FFX_UPSCALE_ENABLE_DEPTH_INVERTED |
			FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
	create_desc.maxRenderSize.width = uint32_t(p_internal_size.width);
	create_desc.maxRenderSize.height = uint32_t(p_internal_size.height);
	create_desc.maxUpscaleSize.width = uint32_t(p_target_size.width);
	create_desc.maxUpscaleSize.height = uint32_t(p_target_size.height);
	create_desc.fpMessage = ffx_message_callback;

	ffxContext ffx_ctx = nullptr;
	ffxReturnCode_t rc = ffx->CreateContext(&ffx_ctx, &create_desc.header, nullptr);
	if (rc != FFX_API_RETURN_OK || ffx_ctx == nullptr) {
		ERR_PRINT(vformat("FSR3: ffxCreateContext failed with code %d (render %dx%d -> target %dx%d). Falling back to FSR 2.",
				int(rc), p_internal_size.width, p_internal_size.height, p_target_size.width, p_target_size.height));
		return nullptr;
	}

	FSR3Context *context = memnew(FSR3Context);
	context->ffx_ctx = ffx_ctx;
	context->internal_size = p_internal_size;
	context->target_size = p_target_size;
	context->first_frame = true;

	ffxQueryGetProviderVersion prov_ver = {};
	prov_ver.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
	if (ffx->Query(&ffx_ctx, &prov_ver.header) == FFX_API_RETURN_OK && prov_ver.versionName != nullptr) {
		context->provider_version = String::utf8(prov_ver.versionName);
		context->provider_version_id = prov_ver.versionId;
		{
			MutexLock lock(version_mutex);
			if (selected_version_id == p_version_id) {
				active_version = context->provider_version;
			}
		}
		print_verbose(vformat("FSR3: Created upscaler context %dx%d -> %dx%d using provider %s (0x%x).",
				p_internal_size.width, p_internal_size.height, p_target_size.width, p_target_size.height,
				context->provider_version, context->provider_version_id));
	}

	// FSR 4 has no use for a reactive mask, so don't spend time making one for it. Providers that don't know this
	// query are given one, as it's always allowed.
	uint64_t required_resources = 0;
	uint64_t optional_resources = 0;
	ffxQueryDescUpscaleGetResourceRequirements requirements = {};
	requirements.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GET_RESOURCE_REQUIREMENTS;
	if (ffx->Query(&ffx_ctx, &requirements.header) == FFX_API_RETURN_OK) {
		required_resources = requirements.required_resources;
		optional_resources = requirements.optional_resources;
		context->uses_reactive_mask = ((required_resources | optional_resources) & FFX_API_QUERY_RESOURCE_INPUT_REACTIVEMASK) != 0;
	}
	print_verbose(vformat("FSR3: Reactive mask %s (resources required 0x%x, optional 0x%x).",
			context->uses_reactive_mask ? "used" : "not used", required_resources, optional_resources));

	return context;
}

void FSR3Effect::make_reactive_mask(RID p_color, RID p_mask, Size2i p_size) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	if (reactive_mask.shader_version.is_null()) {
		// Compiled when first needed, as most runs never do.
		Vector<String> modes;
		modes.push_back("");
		reactive_mask.shader.initialize(modes);
		reactive_mask.shader_version = reactive_mask.shader.version_create();
		reactive_mask.pipeline = RD::get_singleton()->compute_pipeline_create(reactive_mask.shader.version_get_shader(reactive_mask.shader_version, 0));
	}

	RID shader = reactive_mask.shader.version_get_shader(reactive_mask.shader_version, 0);
	ERR_FAIL_COND(shader.is_null());

	RID default_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RD::Uniform u_color(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ default_sampler, p_color }));
	RD::Uniform u_mask(RD::UNIFORM_TYPE_IMAGE, 1, p_mask);

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, reactive_mask.pipeline);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_color, u_mask), 0);
	RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_size.width, p_size.height, 1);
	RD::get_singleton()->compute_list_end();
}

void FSR3Effect::upscale(const Parameters &p_params) {
	ERR_FAIL_NULL(p_params.context);
	ERR_FAIL_NULL(p_params.context->ffx_ctx);

	RenderingDevice *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	FSR3CallbackArgs *args = memnew(FSR3CallbackArgs);
	args->context = p_params.context;
	args->color = make_vk_resource_from_rid(rd, p_params.color, FFX_API_RESOURCE_STATE_COMPUTE_READ);
	args->depth = make_vk_resource_from_rid(rd, p_params.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
	args->velocity = make_vk_resource_from_rid(rd, p_params.velocity, FFX_API_RESOURCE_STATE_COMPUTE_READ);
	args->reactive = make_vk_resource_from_rid(rd, p_params.reactive, FFX_API_RESOURCE_STATE_COMPUTE_READ);
	args->output = make_vk_resource_from_rid(rd, p_params.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS, FFX_API_RESOURCE_USAGE_UAV);
	args->internal_size = p_params.internal_size;
	args->target_size = p_params.target_size;
	args->jitter = p_params.jitter;
	args->sharpness = p_params.sharpness;
	args->delta_time_ms = p_params.delta_time * 1000.0f;
	args->z_near = p_params.z_near;
	args->z_far = p_params.z_far;
	args->fovy_rad = Math::deg_to_rad(p_params.fovy);
	args->reset = p_params.reset_accumulation || p_params.context->first_frame;
	p_params.context->first_frame = false;

	RD::CallbackResource res[5];
	res[0].rid = p_params.color;
	res[0].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	res[1].rid = p_params.depth;
	res[1].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	res[2].rid = p_params.velocity;
	res[2].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	res[3].rid = p_params.output;
	res[3].usage = RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE;
	res[4].rid = p_params.reactive;
	res[4].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	uint32_t res_count = p_params.reactive.is_valid() ? 5 : 4;

	Error err = rd->driver_callback_add(fsr3_driver_callback, args, VectorView<RD::CallbackResource>(res, res_count));
	if (err != OK) {
		memdelete(args);
	}
}

#else

using namespace RendererRD;

FSR3Context::~FSR3Context() {}
FSR3Effect::FSR3Effect() {}
FSR3Effect::~FSR3Effect() {}
bool FSR3Effect::is_supported() { return false; }
String FSR3Effect::get_unavailable_reason() { return "Only Windows is supported, with the Vulkan rendering driver."; }
PackedStringArray FSR3Effect::get_versions() { return PackedStringArray(); }
void FSR3Effect::select_version(const String &) {}
uint64_t FSR3Effect::get_selected_version_id() { return 0; }
String FSR3Effect::get_active_version() { return String(); }
FSR3Context *FSR3Effect::create_context(Size2i, Size2i, uint64_t) { return nullptr; }
void FSR3Effect::make_reactive_mask(RID, RID, Size2i) {}
void FSR3Effect::upscale(const Parameters &) {}

#endif // defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED)
