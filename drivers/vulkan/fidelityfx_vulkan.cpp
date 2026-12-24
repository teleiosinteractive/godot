/**************************************************************************/
/*  fidelityfx_vulkan.cpp                                                 */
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

#include "fidelityfx_vulkan.h"

#if defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED)

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "core/templates/local_vector.h"

#include <thirdparty/amd-fsr3/api/include/vk/ffx_api_vk.h>
#include <thirdparty/amd-fsr3/upscalers/include/ffx_upscale.h>

template <typename T>
static bool _get_symbol(void *p_library, const char *p_name, T &r_function) {
	void *symbol = nullptr;
	if (OS::get_singleton()->get_dynamic_library_symbol_handle(p_library, p_name, symbol, true) != OK || symbol == nullptr) {
		return false;
	}
	r_function = reinterpret_cast<T>(symbol);
	return true;
}

static const char *LOADER_DLL = "amd_fidelityfx_loader_vk.dll";
static const char *UPSCALER_DLL = "amd_fidelityfx_upscaler_vk.dll";

// Both written once, by _load().
static String load_error;
static String loaded_from;

static bool _load(FidelityFXVulkan &r_ffx) {
	Vector<String> folders;
	folders.push_back(OS::get_singleton()->get_executable_path().get_base_dir());
	if (ProjectSettings::get_singleton() != nullptr) {
		folders.push_back(ProjectSettings::get_singleton()->globalize_path("res://bin/fsr3/windows"));
	}

	load_error = vformat("%s was not found.", LOADER_DLL);
	for (const String &folder : folders) {
		const String path = folder.path_join(LOADER_DLL);
		if (!FileAccess::exists(path)) {
			continue;
		}
		void *library = nullptr;
		if (OS::get_singleton()->open_dynamic_library(path, library) != OK || library == nullptr) {
			load_error = vformat("%s could not be loaded. The Microsoft Visual C++ runtime may be missing.", LOADER_DLL);
			continue;
		}
		if (_get_symbol(library, "ffxCreateContext", r_ffx.CreateContext) &&
				_get_symbol(library, "ffxDestroyContext", r_ffx.DestroyContext) &&
				_get_symbol(library, "ffxConfigure", r_ffx.Configure) &&
				_get_symbol(library, "ffxQuery", r_ffx.Query) &&
				_get_symbol(library, "ffxDispatch", r_ffx.Dispatch)) {
			print_verbose("FidelityFX: Loaded the Vulkan loader from: " + path);
			load_error = String();
			loaded_from = folder;
			return true;
		}
		load_error = vformat("%s is not a version that can be used.", LOADER_DLL);
		OS::get_singleton()->close_dynamic_library(library);
	}

	return false;
}

const FidelityFXVulkan *FidelityFXVulkan::get() {
	static FidelityFXVulkan ffx;
	static const bool loaded = _load(ffx);
	return loaded ? &ffx : nullptr;
}

Vector<Pair<uint64_t, String>> FidelityFXVulkan::query_upscaler_versions(VkDevice p_device, VkPhysicalDevice p_physical_device, PFN_vkGetDeviceProcAddr p_get_device_proc_addr, String &r_unavailable_reason) {
	Vector<Pair<uint64_t, String>> versions;
	r_unavailable_reason = String();

	const FidelityFXVulkan *ffx = get();
	if (ffx == nullptr) {
		r_unavailable_reason = load_error;
		return versions;
	}
	ERR_FAIL_COND_V(p_device == VK_NULL_HANDLE || p_physical_device == VK_NULL_HANDLE || p_get_device_proc_addr == nullptr, versions);

	VkDeviceContext device_context = {};
	device_context.vkDevice = p_device;
	device_context.vkPhysicalDevice = p_physical_device;
	device_context.vkDeviceProcAddr = p_get_device_proc_addr;

	uint64_t count = 0;
	ffxQueryDescGetVersions query = {};
	query.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
	query.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
	query.device = &device_context;
	query.outputCount = &count;
	if (ffx->Query(nullptr, &query.header) == FFX_API_RETURN_OK && count > 0) {
		LocalVector<uint64_t> ids;
		LocalVector<const char *> names;
		ids.resize(count);
		names.resize(count);
		for (const char *&name : names) {
			name = nullptr;
		}
		query.versionIds = ids.ptr();
		query.versionNames = names.ptr();
		if (ffx->Query(nullptr, &query.header) == FFX_API_RETURN_OK) {
			for (uint64_t i = 0; i < MIN(count, uint64_t(ids.size())); i++) {
				if (names[i] != nullptr) {
					versions.push_back(Pair<uint64_t, String>(ids[i], String::utf8(names[i])));
				}
			}
		}
	}

	if (versions.is_empty()) {
		if (!FileAccess::exists(loaded_from.path_join(UPSCALER_DLL))) {
			r_unavailable_reason = vformat("%s was not found.", UPSCALER_DLL);
		} else {
			r_unavailable_reason = vformat("%s could not be loaded, or has no upscaler for this GPU and driver.", UPSCALER_DLL);
		}
	}
	return versions;
}

#endif // defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED)
