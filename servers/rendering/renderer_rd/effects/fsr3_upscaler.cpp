/**************************************************************************/
/*  fsr3_upscaler.cpp                                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/

#include "fsr3_upscaler.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/math/math_funcs.h"
#include "core/os/os.h"
#include "servers/rendering/rendering_device.h"

#if defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED)

#include "drivers/vulkan/rendering_device_driver_vulkan.h"

#include <api/include/ffx_api.h>
#include <api/include/ffx_api_types.h>
#include <api/include/vk/ffx_api_vk.h>
#include <upscalers/include/ffx_upscale.h>

using namespace RendererRD;

namespace {

struct FfxApiDispatchTable {
	void *library = nullptr;
	PfnFfxCreateContext CreateContext = nullptr;
	PfnFfxDestroyContext DestroyContext = nullptr;
	PfnFfxConfigure Configure = nullptr;
	PfnFfxQuery Query = nullptr;
	PfnFfxDispatch Dispatch = nullptr;
	bool load_attempted = false;
	bool loaded = false;
};

static FfxApiDispatchTable g_ffx;
static String g_active_version;

static bool ensure_ffx_loaded() {
	if (g_ffx.load_attempted) {
		return g_ffx.loaded;
	}
	g_ffx.load_attempted = true;

	Vector<String> candidates;
	String exe_dir = OS::get_singleton()->get_executable_path().get_base_dir();
	if (!exe_dir.is_empty()) {
		candidates.push_back(exe_dir.path_join("amd_fidelityfx_loader_vk.dll"));
	}
	if (ProjectSettings::get_singleton() != nullptr) {
		String proj_dll = ProjectSettings::get_singleton()->globalize_path("res://bin/fsr3/windows/amd_fidelityfx_loader_vk.dll");
		if (!proj_dll.is_empty() && FileAccess::exists(proj_dll)) {
			candidates.push_back(proj_dll);
		}
	}
	candidates.push_back("amd_fidelityfx_loader_vk.dll");

	for (const String &path : candidates) {
		void *lib = nullptr;
		if (OS::get_singleton()->open_dynamic_library(path, lib) != OK || lib == nullptr) {
			continue;
		}
		void *s_create = nullptr;
		void *s_destroy = nullptr;
		void *s_configure = nullptr;
		void *s_query = nullptr;
		void *s_dispatch = nullptr;
		if (OS::get_singleton()->get_dynamic_library_symbol_handle(lib, "ffxCreateContext", s_create, true) == OK &&
				OS::get_singleton()->get_dynamic_library_symbol_handle(lib, "ffxDestroyContext", s_destroy, true) == OK &&
				OS::get_singleton()->get_dynamic_library_symbol_handle(lib, "ffxConfigure", s_configure, true) == OK &&
				OS::get_singleton()->get_dynamic_library_symbol_handle(lib, "ffxQuery", s_query, true) == OK &&
				OS::get_singleton()->get_dynamic_library_symbol_handle(lib, "ffxDispatch", s_dispatch, true) == OK &&
				s_create != nullptr && s_destroy != nullptr && s_query != nullptr && s_dispatch != nullptr) {
			g_ffx.library = lib;
			g_ffx.CreateContext = reinterpret_cast<PfnFfxCreateContext>(s_create);
			g_ffx.DestroyContext = reinterpret_cast<PfnFfxDestroyContext>(s_destroy);
			g_ffx.Configure = reinterpret_cast<PfnFfxConfigure>(s_configure);
			g_ffx.Query = reinterpret_cast<PfnFfxQuery>(s_query);
			g_ffx.Dispatch = reinterpret_cast<PfnFfxDispatch>(s_dispatch);
			g_ffx.loaded = true;
			print_verbose("FSR3: Loaded FidelityFX Vulkan loader from: " + path);
			return true;
		}
		OS::get_singleton()->close_dynamic_library(lib);
	}

	return false;
}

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
	FfxApiResource exposure = {};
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
	if (args->context == nullptr || args->context->ffx_ctx == nullptr || !g_ffx.loaded) {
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
	if (args->exposure.resource != nullptr) {
		dispatch.exposure = args->exposure;
	}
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
	ffxReturnCode_t rc = g_ffx.Dispatch(&ctx, &dispatch.header);
	if (rc != FFX_API_RETURN_OK) {
		ERR_PRINT_ONCE(vformat("FSR3: ffxDispatch failed with code %d.", int(rc)));
	}

	memdelete(args);
}

} // namespace

FSR3Context::~FSR3Context() {
	if (ffx_ctx != nullptr && g_ffx.loaded && g_ffx.DestroyContext != nullptr) {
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
		g_ffx.DestroyContext(&ffx_ctx, nullptr);
		ffx_ctx = nullptr;
	}
}

FSR3Effect::FSR3Effect() {
}

FSR3Effect::~FSR3Effect() {
}

bool FSR3Effect::is_supported() {
	RenderingDevice *rd = RD::get_singleton();
	if (rd == nullptr || !rd->has_feature(RD::SUPPORTS_FSR3_UPSCALER)) {
		return false;
	}
	return ensure_ffx_loaded() && get_vk_driver() != nullptr;
}

String FSR3Effect::get_active_version() {
	if (!g_active_version.is_empty()) {
		return g_active_version;
	}
	if (!is_supported()) {
		return String();
	}
	RenderingDeviceDriverVulkan *vk = get_vk_driver();
	if (vk == nullptr) {
		return String();
	}
	VkDeviceContext dev_ctx = {};
	dev_ctx.vkDevice = vk->get_vk_device();
	dev_ctx.vkPhysicalDevice = vk->get_vk_physical_device();
	dev_ctx.vkDeviceProcAddr = vk->get_vk_device_proc_addr();

	ffxQueryDescGetVersions q = {};
	q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
	q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
	q.device = &dev_ctx;
	uint64_t count = 0;
	q.outputCount = &count;
	if (g_ffx.Query(nullptr, &q.header) == FFX_API_RETURN_OK && count > 0) {
		LocalVector<uint64_t> ids;
		LocalVector<const char *> names;
		ids.resize(count);
		names.resize(count);
		q.versionIds = ids.ptr();
		q.versionNames = names.ptr();
		if (g_ffx.Query(nullptr, &q.header) == FFX_API_RETURN_OK && count > 0 && names[0] != nullptr) {
			return String::utf8(names[0]);
		}
	}
	return String();
}

FSR3Context *FSR3Effect::create_context(Size2i p_internal_size, Size2i p_target_size) {
	if (!is_supported()) {
		return nullptr;
	}

	RenderingDeviceDriverVulkan *vk = get_vk_driver();
	ERR_FAIL_NULL_V(vk, nullptr);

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
	ffxReturnCode_t rc = g_ffx.CreateContext(&ffx_ctx, &create_desc.header, nullptr);
	if (rc != FFX_API_RETURN_OK || ffx_ctx == nullptr) {
		ERR_PRINT(vformat("FSR3: ffxCreateContext failed with code %d (render %dx%d -> target %dx%d).",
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
	if (g_ffx.Query(&ffx_ctx, &prov_ver.header) == FFX_API_RETURN_OK && prov_ver.versionName != nullptr) {
		context->provider_version = String::utf8(prov_ver.versionName);
		context->provider_version_id = prov_ver.versionId;
		g_active_version = context->provider_version;
		print_verbose(vformat("FSR3: Created upscaler context %dx%d -> %dx%d using provider %s (0x%x).",
				p_internal_size.width, p_internal_size.height, p_target_size.width, p_target_size.height,
				context->provider_version, context->provider_version_id));
	}

	return context;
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
	if (p_params.exposure.is_valid()) {
		args->exposure = make_vk_resource_from_rid(rd, p_params.exposure, FFX_API_RESOURCE_STATE_COMPUTE_READ);
	}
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
	res[4].rid = p_params.exposure;
	res[4].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	uint32_t res_count = p_params.exposure.is_valid() ? 5 : 4;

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
String FSR3Effect::get_active_version() { return String(); }
FSR3Context *FSR3Effect::create_context(Size2i, Size2i) { return nullptr; }
void FSR3Effect::upscale(const Parameters &) {}

#endif // defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED)
