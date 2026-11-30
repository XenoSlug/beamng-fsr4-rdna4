// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bng_fsr4 {

struct Fp8SupportInfo {
    bool supported = false;
    bool has_compute_derivatives = false;
    bool enable_compute_derivatives = false;

    std::string gpu_name;
    uint32_t vendor_id = 0;
    uint32_t device_id = 0;
    uint32_t driver_version = 0;
    uint32_t api_version = 0;
    std::string driver_name;
    std::string driver_info;

    std::vector<std::string> missing_extensions;
    std::vector<std::string> missing_features;

    [[nodiscard]] std::string FormatCapabilityReport() const;
};

/// Queries physical device extensions, properties, and features2 BEFORE any
/// modification to VkDeviceCreateInfo. Fails closed unless all required RDNA 4
/// FP8 cooperative matrix capabilities are present.
Fp8SupportInfo CheckFp8Support(
    VkPhysicalDevice pd,
    PFN_vkEnumerateDeviceExtensionProperties enum_ext,
    PFN_vkGetPhysicalDeviceFeatures2 get_features2,
    PFN_vkGetPhysicalDeviceProperties2 get_props2);

/// Owns a deep-copied VkDeviceCreateInfo, extension name array, optional
/// VkPhysicalDeviceFeatures copy, and deep-copied pNext nodes.
struct PatchedDeviceCreateInfo {
    bool patched = false;
    std::string error;

    VkDeviceCreateInfo ci{};
    VkPhysicalDeviceFeatures enabled_features{};
    bool has_enabled_features = false;
    std::vector<const char*> extensions;
    std::vector<std::unique_ptr<uint8_t[]>> owned_nodes;

    [[nodiscard]] const VkDeviceCreateInfo* get() const noexcept { return patched ? &ci : nullptr; }
};

/// Deep-copies `src` and patches extensions + pNext feature structs in-place
/// (appending missing non-conflicting structs without ever duplicating sType).
/// If `!support.supported`, returns `patched == false` leaving `src` untouched.
PatchedDeviceCreateInfo PatchDeviceCreateInfo(
    const VkDeviceCreateInfo* src,
    const Fp8SupportInfo& support,
    VkLayerDeviceLink* next_layer_link = nullptr);

/// Utility for tests and assertions: returns true iff every sType in `pNext`
/// appears at most once (excluding loader link nodes which can appear per-function).
bool HasNoDuplicateFeatureSTypes(const void* pNext);

} // namespace bng_fsr4
