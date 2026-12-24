/**************************************************************************/
/*  fidelityfx_vulkan.h                                                   */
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

#if defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED)

#include "core/string/ustring.h"
#include "core/templates/pair.h"
#include "core/templates/vector.h"
#include "drivers/vulkan/godot_vulkan.h"

#include <thirdparty/amd-fsr3/api/include/ffx_api.h>

// Entry points of AMD's FidelityFX SDK loader (amd_fidelityfx_loader_vk.dll), loaded at runtime.
struct FidelityFXVulkan {
	PfnFfxCreateContext CreateContext = nullptr;
	PfnFfxDestroyContext DestroyContext = nullptr;
	PfnFfxConfigure Configure = nullptr;
	PfnFfxQuery Query = nullptr;
	PfnFfxDispatch Dispatch = nullptr;

	// Loads the DLL on first use and keeps it loaded. Returns nullptr if it isn't available. Thread-safe.
	static const FidelityFXVulkan *get();

	// The upscaler versions usable on this device, as ids and names (e.g. "4.1.2"), the one used by default first.
	// If there are none, r_unavailable_reason says why. The loader itself can be present without any upscaler, as
	// upscalers live in a DLL of their own (amd_fidelityfx_upscaler_vk.dll).
	static Vector<Pair<uint64_t, String>> query_upscaler_versions(VkDevice p_device, VkPhysicalDevice p_physical_device, PFN_vkGetDeviceProcAddr p_get_device_proc_addr, String &r_unavailable_reason);
};

#endif // defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED)
