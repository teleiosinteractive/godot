/**************************************************************************/
/*  nvidia_dlss_vulkan.cpp                                                */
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

#include "nvidia_dlss_vulkan.h"

#if defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED)

#if defined(NVIDIA_DLSS_ENABLED)

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "core/templates/local_vector.h"
#include "core/version.h"

#include <nvsdk_ngx_vk.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef ERROR
#undef ERROR
#endif

namespace {

static const char *DEFAULT_PROJECT_ID = "a7c4f912-6b3e-4e8a-9d15-2f8c3a6e4b10";
static const char *DLSS_DLL = "nvngx_dlss.dll";

static void NVSDK_CONV _ngx_log_callback(const char *p_message, NVSDK_NGX_Logging_Level p_level, NVSDK_NGX_Feature p_source) {
	if (p_message == nullptr || p_message[0] == '\0') {
		return;
	}
	String msg = String::utf8(p_message).strip_edges();
	if (!msg.is_empty()) {
		print_verbose(vformat("DLSS [NGX %d]: %s", int(p_source), msg));
	}
}

struct NGXDiscoveryContext {
	CharString project_id;
	CharString engine_version;
	Char16String app_data_path;
	LocalVector<Char16String> search_dirs_storage;
	LocalVector<const wchar_t *> search_dir_ptrs;
	NVSDK_NGX_FeatureCommonInfo common_info = {};
	NVSDK_NGX_FeatureDiscoveryInfo discovery_info = {};
	String found_dll_path;

	void build() {
		String pid = DEFAULT_PROJECT_ID;
		if (ProjectSettings::get_singleton() != nullptr && ProjectSettings::get_singleton()->has_setting("rendering/scaling_3d/dlss_project_id")) {
			String configured = String(GLOBAL_GET("rendering/scaling_3d/dlss_project_id")).strip_edges();
			if (!configured.is_empty()) {
				pid = configured;
			}
		}
		project_id = pid.utf8();
		engine_version = String(VERSION_NUMBER).utf8();

		String data_dir;
		if (OS::get_singleton() != nullptr) {
			data_dir = OS::get_singleton()->get_user_data_dir();
			if (!data_dir.is_empty()) {
				data_dir = data_dir.path_join("ngx");
				DirAccess::make_dir_recursive_absolute(data_dir);
			} else {
				data_dir = OS::get_singleton()->get_executable_path().get_base_dir();
			}
		}
		if (data_dir.is_empty()) {
			data_dir = ".";
		}
		app_data_path = data_dir.replace("/", "\\").utf16();

		Vector<String> folders;
		if (OS::get_singleton() != nullptr) {
			String exe_dir = OS::get_singleton()->get_executable_path().get_base_dir();
			if (!exe_dir.is_empty()) {
				folders.push_back(exe_dir);
			}
		}
		if (ProjectSettings::get_singleton() != nullptr) {
			String res_dir = ProjectSettings::get_singleton()->globalize_path("res://bin/dlss/windows");
			if (!res_dir.is_empty() && !folders.has(res_dir)) {
				folders.push_back(res_dir);
			}
		}

		search_dirs_storage.clear();
		search_dir_ptrs.clear();
		search_dirs_storage.reserve(folders.size());
		for (const String &folder : folders) {
			String dll_candidate = folder.path_join(DLSS_DLL);
			if (found_dll_path.is_empty() && FileAccess::exists(dll_candidate)) {
				found_dll_path = dll_candidate;
			}
			search_dirs_storage.push_back(folder.replace("/", "\\").utf16());
		}
		search_dir_ptrs.reserve(search_dirs_storage.size());
		for (uint32_t i = 0; i < search_dirs_storage.size(); i++) {
			search_dir_ptrs.push_back(reinterpret_cast<const wchar_t *>(search_dirs_storage[i].get_data()));
		}

		common_info = {};
		common_info.PathListInfo.Path = search_dir_ptrs.is_empty() ? nullptr : search_dir_ptrs.ptr();
		common_info.PathListInfo.Length = search_dir_ptrs.size();

		const bool verbose = OS::get_singleton() != nullptr && OS::get_singleton()->is_stdout_verbose();
		common_info.LoggingInfo.LoggingCallback = _ngx_log_callback;
		common_info.LoggingInfo.MinimumLoggingLevel = verbose ? NVSDK_NGX_LOGGING_LEVEL_VERBOSE : NVSDK_NGX_LOGGING_LEVEL_OFF;
		common_info.LoggingInfo.DisableOtherLoggingSinks = !verbose;

		discovery_info = {};
		discovery_info.SDKVersion = NVSDK_NGX_Version_API;
		discovery_info.FeatureID = NVSDK_NGX_Feature_SuperSampling;
		discovery_info.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
		discovery_info.Identifier.v.ProjectDesc.ProjectId = project_id.get_data();
		discovery_info.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
		discovery_info.Identifier.v.ProjectDesc.EngineVersion = engine_version.get_data();
		discovery_info.ApplicationDataPath = reinterpret_cast<const wchar_t *>(app_data_path.get_data());
		discovery_info.FeatureInfo = &common_info;
	}
};

static String _read_dll_file_version(const String &p_path) {
	if (p_path.is_empty()) {
		return String();
	}
	Char16String wpath = p_path.replace("/", "\\").utf16();
	DWORD handle = 0;
	DWORD size = GetFileVersionInfoSizeW(reinterpret_cast<LPCWSTR>(wpath.get_data()), &handle);
	if (size == 0) {
		return String();
	}
	LocalVector<uint8_t> buf;
	buf.resize(size);
	if (!GetFileVersionInfoW(reinterpret_cast<LPCWSTR>(wpath.get_data()), 0, size, buf.ptr())) {
		return String();
	}
	VS_FIXEDFILEINFO *info = nullptr;
	UINT info_len = 0;
	if (!VerQueryValueW(buf.ptr(), L"\\", reinterpret_cast<LPVOID *>(&info), &info_len) || info == nullptr || info_len < sizeof(VS_FIXEDFILEINFO)) {
		return String();
	}
	uint32_t major = HIWORD(info->dwProductVersionMS);
	uint32_t minor = LOWORD(info->dwProductVersionMS);
	uint32_t build = HIWORD(info->dwProductVersionLS);
	uint32_t rev = LOWORD(info->dwProductVersionLS);
	if (rev != 0) {
		return vformat("%u.%u.%u.%u", major, minor, build, rev);
	}
	return vformat("%u.%u.%u", major, minor, build);
}

static String _ngx_result_to_string(NVSDK_NGX_Result p_res) {
	const wchar_t *wstr = GetNGXResultAsString(p_res);
	if (wstr != nullptr) {
		return String(wstr);
	}
	return vformat("0x%08x", uint32_t(p_res));
}

} // namespace

void NvidiaDLSSVulkan::get_required_instance_extensions(Vector<CharString> &r_extensions) {
	NGXDiscoveryContext ctx;
	ctx.build();

	uint32_t ext_count = 0;
	VkExtensionProperties *ext_props = nullptr;
	NVSDK_NGX_Result res = NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&ctx.discovery_info, &ext_count, &ext_props);
	if (NVSDK_NGX_SUCCEED(res) && ext_props != nullptr) {
		for (uint32_t i = 0; i < ext_count; i++) {
			CharString name(ext_props[i].extensionName);
			if (!name.is_empty() && !r_extensions.has(name)) {
				r_extensions.push_back(name);
			}
		}
	}
}

void NvidiaDLSSVulkan::get_required_device_extensions(VkInstance p_instance, VkPhysicalDevice p_physical_device, Vector<CharString> &r_extensions) {
	if (p_instance == VK_NULL_HANDLE || p_physical_device == VK_NULL_HANDLE) {
		return;
	}

	NGXDiscoveryContext ctx;
	ctx.build();

	uint32_t ext_count = 0;
	VkExtensionProperties *ext_props = nullptr;
	NVSDK_NGX_Result res = NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(p_instance, p_physical_device, &ctx.discovery_info, &ext_count, &ext_props);
	if (NVSDK_NGX_SUCCEED(res) && ext_props != nullptr) {
		for (uint32_t i = 0; i < ext_count; i++) {
			CharString name(ext_props[i].extensionName);
			if (!name.is_empty() && !r_extensions.has(name)) {
				r_extensions.push_back(name);
			}
		}
	}
}

bool NvidiaDLSSVulkan::initialize(
		VkInstance p_instance,
		VkPhysicalDevice p_physical_device,
		VkDevice p_device,
		PFN_vkGetInstanceProcAddr p_get_instance_proc_addr,
		PFN_vkGetDeviceProcAddr p_get_device_proc_addr,
		String &r_version,
		String &r_unavailable_reason) {
	r_version = String();
	r_unavailable_reason = String();

	if (p_instance == VK_NULL_HANDLE || p_physical_device == VK_NULL_HANDLE || p_device == VK_NULL_HANDLE) {
		r_unavailable_reason = "Vulkan device is not initialized.";
		return false;
	}

	NGXDiscoveryContext ctx;
	ctx.build();

	NVSDK_NGX_FeatureRequirement req = {};
	NVSDK_NGX_Result req_res = NVSDK_NGX_VULKAN_GetFeatureRequirements(p_instance, p_physical_device, &ctx.discovery_info, &req);
	if (NVSDK_NGX_SUCCEED(req_res) && req.FeatureSupported != NVSDK_NGX_FeatureSupportResult_Supported) {
		if ((req.FeatureSupported & NVSDK_NGX_FeatureSupportResult_AdapterUnsupported) != 0) {
			r_unavailable_reason = "An NVIDIA GeForce RTX GPU is required.";
		} else if ((req.FeatureSupported & NVSDK_NGX_FeatureSupportResult_DriverVersionUnsupported) != 0) {
			r_unavailable_reason = "A newer NVIDIA graphics driver is required.";
		} else if ((req.FeatureSupported & NVSDK_NGX_FeatureSupportResult_OSVersionBelowMinimumSupported) != 0) {
			r_unavailable_reason = vformat("Windows %s or newer is required.", String::utf8(req.MinOSVersion));
		} else {
			r_unavailable_reason = "NVIDIA DLSS is not supported on this GPU and driver.";
		}
		return false;
	}

	NVSDK_NGX_Result init_res = NVSDK_NGX_VULKAN_Init_with_ProjectID(
			ctx.project_id.get_data(),
			NVSDK_NGX_ENGINE_TYPE_CUSTOM,
			ctx.engine_version.get_data(),
			reinterpret_cast<const wchar_t *>(ctx.app_data_path.get_data()),
			p_instance,
			p_physical_device,
			p_device,
			p_get_instance_proc_addr,
			p_get_device_proc_addr,
			&ctx.common_info,
			NVSDK_NGX_Version_API);
	if (NVSDK_NGX_FAILED(init_res)) {
		if (init_res == NVSDK_NGX_Result_FAIL_OutOfDate) {
			r_unavailable_reason = "A newer NVIDIA graphics driver is required.";
		} else if (init_res == NVSDK_NGX_Result_FAIL_FeatureNotSupported) {
			r_unavailable_reason = "An NVIDIA GeForce RTX GPU with NGX driver support is required.";
		} else if (ctx.found_dll_path.is_empty()) {
			r_unavailable_reason = vformat("%s was not found.", DLSS_DLL);
		} else {
			r_unavailable_reason = vformat("NVIDIA NGX initialization failed (%s).", _ngx_result_to_string(init_res));
		}
		return false;
	}

	NVSDK_NGX_Parameter *cap_params = nullptr;
	NVSDK_NGX_Result cap_res = NVSDK_NGX_VULKAN_GetCapabilityParameters(&cap_params);
	if (NVSDK_NGX_FAILED(cap_res) || cap_params == nullptr) {
		NVSDK_NGX_VULKAN_Shutdown1(p_device);
		if (cap_res == NVSDK_NGX_Result_FAIL_OutOfDate) {
			r_unavailable_reason = "A newer NVIDIA graphics driver is required.";
		} else {
			r_unavailable_reason = vformat("Failed to query NVIDIA DLSS capabilities (%s).", _ngx_result_to_string(cap_res));
		}
		return false;
	}

	int needs_updated_driver = 0;
	unsigned int min_driver_major = 0;
	unsigned int min_driver_minor = 0;
	if (NVSDK_NGX_SUCCEED(cap_params->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needs_updated_driver)) && needs_updated_driver != 0) {
		bool has_min = NVSDK_NGX_SUCCEED(cap_params->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &min_driver_major)) &&
				NVSDK_NGX_SUCCEED(cap_params->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &min_driver_minor));
		NVSDK_NGX_VULKAN_DestroyParameters(cap_params);
		NVSDK_NGX_VULKAN_Shutdown1(p_device);
		if (has_min && min_driver_major > 0) {
			r_unavailable_reason = vformat("NVIDIA graphics driver %u.%u or newer is required.", min_driver_major, min_driver_minor);
		} else {
			r_unavailable_reason = "A newer NVIDIA graphics driver is required.";
		}
		return false;
	}

	int dlss_available = 0;
	NVSDK_NGX_Result avail_res = cap_params->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &dlss_available);
	if (NVSDK_NGX_FAILED(avail_res) || dlss_available == 0) {
		int init_detail = 0;
		NVSDK_NGX_Result detail_res = cap_params->Get(NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &init_detail);
		NVSDK_NGX_VULKAN_DestroyParameters(cap_params);
		NVSDK_NGX_VULKAN_Shutdown1(p_device);
		if (NVSDK_NGX_SUCCEED(detail_res) && static_cast<NVSDK_NGX_Result>(init_detail) == NVSDK_NGX_Result_FAIL_Denied) {
			r_unavailable_reason = "NVIDIA DLSS is disabled for this application by the driver.";
		} else if (ctx.found_dll_path.is_empty()) {
			r_unavailable_reason = vformat("%s was not found.", DLSS_DLL);
		} else {
			r_unavailable_reason = "NVIDIA DLSS is not available on this GPU and driver.";
		}
		return false;
	}

	int feature_init_result = int(NVSDK_NGX_Result_Success);
	if (NVSDK_NGX_SUCCEED(cap_params->Get(NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &feature_init_result)) &&
			NVSDK_NGX_FAILED(static_cast<NVSDK_NGX_Result>(feature_init_result))) {
		NVSDK_NGX_VULKAN_DestroyParameters(cap_params);
		NVSDK_NGX_VULKAN_Shutdown1(p_device);
		if (static_cast<NVSDK_NGX_Result>(feature_init_result) == NVSDK_NGX_Result_FAIL_Denied) {
			r_unavailable_reason = "NVIDIA DLSS is disabled for this application by the driver.";
		} else if (ctx.found_dll_path.is_empty()) {
			r_unavailable_reason = vformat("%s was not found.", DLSS_DLL);
		} else {
			r_unavailable_reason = vformat("NVIDIA DLSS could not be initialized (%s).", _ngx_result_to_string(static_cast<NVSDK_NGX_Result>(feature_init_result)));
		}
		return false;
	}

	NVSDK_NGX_VULKAN_DestroyParameters(cap_params);

	r_version = _read_dll_file_version(ctx.found_dll_path);
	if (r_version.is_empty()) {
		r_version = "DLSS";
	}
	print_verbose(vformat("DLSS: NVIDIA NGX initialized on Vulkan (version %s).", r_version));
	return true;
}

void NvidiaDLSSVulkan::shutdown(VkDevice p_device) {
	if (p_device != VK_NULL_HANDLE) {
		NVSDK_NGX_VULKAN_Shutdown1(p_device);
	}
}

#else

void NvidiaDLSSVulkan::get_required_instance_extensions(Vector<CharString> &r_extensions) {}
void NvidiaDLSSVulkan::get_required_device_extensions(VkInstance, VkPhysicalDevice, Vector<CharString> &) {}

bool NvidiaDLSSVulkan::initialize(
		VkInstance,
		VkPhysicalDevice,
		VkDevice,
		PFN_vkGetInstanceProcAddr,
		PFN_vkGetDeviceProcAddr,
		String &r_version,
		String &r_unavailable_reason) {
	r_version = String();
	r_unavailable_reason = "This build was compiled without the NVIDIA DLSS SDK.";
	return false;
}

void NvidiaDLSSVulkan::shutdown(VkDevice) {}

#endif // defined(NVIDIA_DLSS_ENABLED)

#endif // defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED)
