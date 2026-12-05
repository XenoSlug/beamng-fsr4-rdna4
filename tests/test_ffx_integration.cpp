// SPDX-License-Identifier: GPL-2.0-or-later
// Integration tests against build/amd_fidelityfx_upscaler_vk.so:
// - Verifies FFX API entry points, version ID (0xf5a5ca1e01001002), and query math.
// - Verifies next-layer vkGetInstanceProcAddr override via ffxBackendVKInstanceProcDesc.
// - Verifies strict FP8-only gate: unsupported/RDNA2/RDNA3 mock devices return
//   0 providers from GET_VERSIONS and FFX_API_RETURN_NO_PROVIDER from ffxCreateContext
//   without ever falling back to INT8.

#include <vulkan/vulkan.h>

#ifndef __declspec
#define __declspec(x)
#endif
#include "ffx/api/include/ffx_api.h"
#include "ffx/api/include/ffx_api_types.h"
#include "ffx/api/include/vk/ffx_api_vk.h"
#include "ffx/upscalers/include/ffx_upscale.h"
#include "ffx_api_vk_next.h"

#include <cassert>
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <iostream>

namespace {

// Mock RDNA 3 GPU (supports shaderIntegerDotProduct & shaderInt8, lacks FP8 / shaderFloat8)
VKAPI_ATTR VkResult VKAPI_CALL MockRdna3EnumExts(
    VkPhysicalDevice, const char*, uint32_t* count, VkExtensionProperties* out) {
    static const char* kExts[] = {
        VK_KHR_VULKAN_MEMORY_MODEL_EXTENSION_NAME,
        VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME,
        VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME,
    };
    constexpr uint32_t total = sizeof(kExts) / sizeof(kExts[0]);
    if (!out) {
        *count = total;
        return VK_SUCCESS;
    }
    const uint32_t n = (*count < total) ? *count : total;
    for (uint32_t i = 0; i < n; ++i) {
        std::memset(&out[i], 0, sizeof(out[i]));
        std::strncpy(out[i].extensionName, kExts[i], VK_MAX_EXTENSION_NAME_SIZE - 1);
    }
    *count = n;
    return n < total ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL MockRdna3Features2(VkPhysicalDevice, VkPhysicalDeviceFeatures2* f) {
    std::memset(&f->features, 0, sizeof(f->features));
    f->features.shaderInt16 = VK_TRUE;
    f->features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    f->features.shaderStorageImageExtendedFormats = VK_TRUE;
    for (auto* p = reinterpret_cast<VkBaseOutStructure*>(f->pNext); p; p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES) {
            auto* f11 = reinterpret_cast<VkPhysicalDeviceVulkan11Features*>(p);
            f11->storageBuffer16BitAccess = VK_TRUE;
            f11->variablePointers = VK_TRUE;
            f11->variablePointersStorageBuffer = VK_TRUE;
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) {
            auto* f12 = reinterpret_cast<VkPhysicalDeviceVulkan12Features*>(p);
            f12->shaderInt8 = VK_TRUE;
            f12->shaderFloat16 = VK_TRUE;
            f12->vulkanMemoryModel = VK_TRUE;
            f12->vulkanMemoryModelDeviceScope = VK_TRUE;
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES) {
            auto* f13 = reinterpret_cast<VkPhysicalDeviceVulkan13Features*>(p);
            f13->shaderIntegerDotProduct = VK_TRUE;
            f13->subgroupSizeControl = VK_TRUE;
            f13->computeFullSubgroups = VK_TRUE;
        }
    }
}

VKAPI_ATTR void VKAPI_CALL MockRdna3Props2(VkPhysicalDevice, VkPhysicalDeviceProperties2* p) {
    std::memset(&p->properties, 0, sizeof(p->properties));
    p->properties.apiVersion = VK_API_VERSION_1_4;
    p->properties.vendorID = 0x1002;
    p->properties.deviceID = 0x744c; // Navi 31
    for (auto* node = reinterpret_cast<VkBaseOutStructure*>(p->pNext); node; node = node->pNext) {
        if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES) {
            auto* p13 = reinterpret_cast<VkPhysicalDeviceVulkan13Properties*>(node);
            p13->minSubgroupSize = 32;
            p13->maxSubgroupSize = 64;
            p13->requiredSubgroupSizeStages = VK_SHADER_STAGE_COMPUTE_BIT;
        }
    }
}

VKAPI_ATTR void VKAPI_CALL MockMemProps(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* mp) {
    std::memset(mp, 0, sizeof(*mp));
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL MockNextGipa(VkInstance, const char* name) {
    if (std::strcmp(name, "vkEnumerateDeviceExtensionProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(MockRdna3EnumExts);
    if (std::strcmp(name, "vkGetPhysicalDeviceFeatures2") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(MockRdna3Features2);
    if (std::strcmp(name, "vkGetPhysicalDeviceProperties2") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(MockRdna3Props2);
    if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(MockMemProps);
    return nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL MockGdpa(VkDevice, const char*) {
    return nullptr;
}

} // namespace

int main(int argc, char** argv) {
    const char* so_path = argc > 1 ? argv[1] : "build/amd_fidelityfx_upscaler_vk.so";
    void* lib = dlopen(so_path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        std::cerr << "dlopen(" << so_path << ") failed: " << dlerror() << "\n";
        return 1;
    }

    auto create = reinterpret_cast<PfnFfxCreateContext>(dlsym(lib, "ffxCreateContext"));
    auto destroy = reinterpret_cast<PfnFfxDestroyContext>(dlsym(lib, "ffxDestroyContext"));
    auto configure = reinterpret_cast<PfnFfxConfigure>(dlsym(lib, "ffxConfigure"));
    auto query = reinterpret_cast<PfnFfxQuery>(dlsym(lib, "ffxQuery"));
    auto dispatch = reinterpret_cast<PfnFfxDispatch>(dlsym(lib, "ffxDispatch"));
    assert(create && destroy && configure && query && dispatch);

    // 1. Provider version reports 0xf5a5ca1e01001002
    ffxQueryGetProviderVersion pv{};
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    assert(query(nullptr, &pv.header) == FFX_API_RETURN_OK);
    assert(pv.versionId == 0xf5a5ca1e01001002ull);
    assert(pv.versionName && std::strstr(pv.versionName, "4.1.2") != nullptr);
    assert(std::strstr(pv.versionName, "FP8") != nullptr);

    // 2. Quality mode / jitter phase / jitter offset queries
    float ratio = 0.0f;
    ffxQueryDescUpscaleGetUpscaleRatioFromQualityMode qr{};
    qr.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETUPSCALERATIOFROMQUALITYMODE;
    qr.qualityMode = FFX_UPSCALE_QUALITY_MODE_QUALITY;
    qr.pOutUpscaleRatio = &ratio;
    assert(query(nullptr, &qr.header) == FFX_API_RETURN_OK);
    assert(std::fabs(ratio - 1.5f) < 1e-6f);

    uint32_t rw = 0, rh = 0;
    ffxQueryDescUpscaleGetRenderResolutionFromQualityMode qrr{};
    qrr.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETRENDERRESOLUTIONFROMQUALITYMODE;
    qrr.displayWidth = 2560;
    qrr.displayHeight = 1440;
    qrr.qualityMode = FFX_UPSCALE_QUALITY_MODE_QUALITY;
    qrr.pOutRenderWidth = &rw;
    qrr.pOutRenderHeight = &rh;
    assert(query(nullptr, &qrr.header) == FFX_API_RETURN_OK);
    assert(rw == 1706 && rh == 960);

    int32_t phases = 0;
    ffxQueryDescUpscaleGetJitterPhaseCount qjp{};
    qjp.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTERPHASECOUNT;
    qjp.renderWidth = 1706;
    qjp.displayWidth = 2560;
    qjp.pOutPhaseCount = &phases;
    assert(query(nullptr, &qjp.header) == FFX_API_RETURN_OK);
    assert(phases > 0);

    float jx = 0.0f, jy = 0.0f;
    ffxQueryDescUpscaleGetJitterOffset qjo{};
    qjo.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTEROFFSET;
    qjo.index = 0;
    qjo.phaseCount = phases;
    qjo.pOutX = &jx;
    qjo.pOutY = &jy;
    assert(query(nullptr, &qjo.header) == FFX_API_RETURN_OK);
    assert(std::fabs(jx) <= 0.5f && std::fabs(jy) <= 0.5f);

    // 3. Strict FP8 gate: mock RDNA 3 INT8-capable device must get 0 providers & NO_PROVIDER
    const auto fake_inst = reinterpret_cast<VkInstance>(0x1001);
    const auto fake_pd = reinterpret_cast<VkPhysicalDevice>(0x1002);
    const auto fake_dev = reinterpret_cast<VkDevice>(0x1003);

    ffxBackendVKInstanceProcDesc proc_ext{};
    proc_ext.header.type = FFX_API_DESC_TYPE_BACKEND_VK_INSTANCE_PROC;
    proc_ext.instance = fake_inst;
    proc_ext.vkInstanceProcAddr = MockNextGipa;

    VkDeviceContext dc{fake_dev, fake_pd, MockGdpa};
    uint64_t count = 99;
    uint64_t ids[4]{};
    const char* names[4]{};
    ffxQueryDescGetVersions qv{};
    qv.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    qv.header.pNext = &proc_ext.header;
    qv.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    qv.device = &dc;
    qv.outputCount = &count;
    qv.versionIds = ids;
    qv.versionNames = names;
    assert(query(nullptr, &qv.header) == FFX_API_RETURN_OK);
    assert(count == 0);

    ffxCreateBackendVKDesc be{};
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    be.header.pNext = &proc_ext.header;
    be.deviceContext = dc;

    ffxCreateContextDescUpscale cc{};
    cc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    cc.header.pNext = &be.header;
    cc.maxRenderSize = {1706, 960};
    cc.maxUpscaleSize = {2560, 1440};

    ffxContext ctx = nullptr;
    const ffxReturnCode_t rc = create(&ctx, &cc.header, nullptr);
    assert(rc == FFX_API_RETURN_NO_PROVIDER);
    assert(ctx == nullptr);

    // 4. Wrong override versionId is rejected with NO_PROVIDER
    ffxOverrideVersion ov{};
    ov.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    ov.header.pNext = &be.header;
    ov.versionId = 0x1111111111111111ull;
    cc.header.pNext = &ov.header;
    assert(create(&ctx, &cc.header, nullptr) == FFX_API_RETURN_NO_PROVIDER);

    // 5. >4K / ultrawide dimensions (5120x1440, 5120x2880, 7680x4320) pass dimension validation,
    //    while sizes above 7680x4320 or zero return ERROR_PARAMETER (and recover on return to valid sizes).
    ffxCreateContextDescUpscale cc_dim{};
    cc_dim.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    cc_dim.header.pNext = &be.header;

    const struct { uint32_t rw, rh, ow, oh; } valid_ultrawide_sizes[] = {
        {3413, 960, 5120, 1440},
        {3413, 1920, 5120, 2880},
        {5120, 2880, 7680, 4320},
    };
    for (const auto& s : valid_ultrawide_sizes) {
        qrr.displayWidth = s.ow;
        qrr.displayHeight = s.oh;
        qrr.qualityMode = FFX_UPSCALE_QUALITY_MODE_QUALITY;
        assert(query(nullptr, &qrr.header) == FFX_API_RETURN_OK);
        assert(rw > 0 && rh > 0 && rw <= s.ow && rh <= s.oh);

        cc_dim.maxRenderSize = {s.rw, s.rh};
        cc_dim.maxUpscaleSize = {s.ow, s.oh};
        ctx = nullptr;
        assert(create(&ctx, &cc_dim.header, nullptr) == FFX_API_RETURN_NO_PROVIDER);
        assert(ctx == nullptr);
    }

    const struct { uint32_t rw, rh, ow, oh; } invalid_sizes[] = {
        {5120, 2880, 7681, 4320},
        {5120, 2880, 7680, 4321},
        {7681, 4320, 7680, 4320},
        {1706, 960, 0, 1440},
        {0, 960, 5120, 1440},
    };
    for (const auto& s : invalid_sizes) {
        cc_dim.maxRenderSize = {s.rw, s.rh};
        cc_dim.maxUpscaleSize = {s.ow, s.oh};
        ctx = nullptr;
        assert(create(&ctx, &cc_dim.header, nullptr) == FFX_API_RETURN_ERROR_PARAMETER);
        assert(ctx == nullptr);
    }

    // Returning to 5120x1440 after an out-of-range error succeeds dimension checks cleanly
    cc_dim.maxRenderSize = {3413, 960};
    cc_dim.maxUpscaleSize = {5120, 1440};
    assert(create(&ctx, &cc_dim.header, nullptr) == FFX_API_RETURN_NO_PROVIDER);

    dlclose(lib);
    std::cout << "test_ffx_integration: ALL TESTS PASSED\n";
    return 0;
}
