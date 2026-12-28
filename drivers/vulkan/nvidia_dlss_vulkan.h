/**************************************************************************/
/*  nvidia_dlss_vulkan.h                                                  */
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
#include "core/templates/vector.h"
#include "drivers/vulkan/godot_vulkan.h"

// Helpers for NVIDIA NGX Vulkan lifecycle and DLSS Super Resolution / DLAA discovery.
// Requires compiling with NVIDIA_DLSS_ENABLED (pointing SCons dlss_sdk_path at the NVIDIA DLSS SDK).
struct NvidiaDLSSVulkan {
	// Vulkan instance extensions NGX needs for DLSS (must be registered as optional before vkCreateInstance).
	static void get_required_instance_extensions(Vector<CharString> &r_extensions);

	// Vulkan device extensions NGX needs for DLSS on an NVIDIA physical device (register as optional before vkCreateDevice).
	static void get_required_device_extensions(VkInstance p_instance, VkPhysicalDevice p_physical_device, Vector<CharString> &r_extensions);

	// Initializes NGX for this Vulkan device and checks DLSS Super Resolution / DLAA support.
	// Returns true if DLSS is ready to create and evaluate; otherwise populates r_unavailable_reason.
	// On success, r_version is set to the nvngx_dlss.dll version (e.g. "310.9.16") when detectable.
	static bool initialize(
			VkInstance p_instance,
			VkPhysicalDevice p_physical_device,
			VkDevice p_device,
			PFN_vkGetInstanceProcAddr p_get_instance_proc_addr,
			PFN_vkGetDeviceProcAddr p_get_device_proc_addr,
			String &r_version,
			String &r_unavailable_reason);

	// Shuts down NGX for p_device. Must be called before vkDestroyDevice once all DLSS features are released.
	static void shutdown(VkDevice p_device);
};

#endif // defined(VULKAN_ENABLED) && defined(WINDOWS_ENABLED)
