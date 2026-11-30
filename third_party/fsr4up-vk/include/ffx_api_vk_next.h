// SPDX-License-Identifier: MIT
// Optional pNext extension struct allowing a Vulkan layer to pass its next-layer
// VkInstance / vkGetInstanceProcAddr down to fsr4up-vk without calling top-level
// Vulkan loader trampolines.
#pragma once

#include <vulkan/vulkan.h>

#include "ffx/api/include/ffx_api.h"

#define FFX_API_DESC_TYPE_BACKEND_VK_INSTANCE_PROC FFX_API_MAKE_BACKEND_SUB_ID(FFX_API_BACKEND_ID_VK, 0xF0)

struct ffxBackendVKInstanceProcDesc
{
    ffxApiHeader              header;
    VkInstance                instance;
    PFN_vkGetInstanceProcAddr vkInstanceProcAddr;
};
