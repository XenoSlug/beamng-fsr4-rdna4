// SPDX-License-Identifier: GPL-2.0-or-later
#include "../layer/device_patch.hpp"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

// ---- Mock Vulkan physical device state for capability gate tests ----
struct MockPdState {
    uint32_t api_version = VK_API_VERSION_1_4;
    std::vector<const char*> exts = {
        VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME,
        VK_EXT_SHADER_FLOAT8_EXTENSION_NAME,
        VK_KHR_VULKAN_MEMORY_MODEL_EXTENSION_NAME,
        VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME,
        VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME,
    };

    VkBool32 shaderInt16 = VK_TRUE;
    VkBool32 shaderStorageImageWriteWithoutFormat = VK_TRUE;
    VkBool32 shaderStorageImageExtendedFormats = VK_TRUE;
    VkBool32 storageBuffer16BitAccess = VK_TRUE;
    VkBool32 variablePointers = VK_TRUE;
    VkBool32 variablePointersStorageBuffer = VK_TRUE;
    VkBool32 shaderInt8 = VK_TRUE;
    VkBool32 shaderFloat16 = VK_TRUE;
    VkBool32 vulkanMemoryModel = VK_TRUE;
    VkBool32 vulkanMemoryModelDeviceScope = VK_TRUE;
    VkBool32 subgroupSizeControl = VK_TRUE;
    VkBool32 computeFullSubgroups = VK_TRUE;
    VkBool32 cooperativeMatrix = VK_TRUE;
    VkBool32 shaderFloat8 = VK_TRUE;
    VkBool32 shaderFloat8CooperativeMatrix = VK_TRUE;
    VkBool32 computeDerivativeGroupLinear = VK_TRUE;

    uint32_t minSubgroupSize = 32;
    uint32_t maxSubgroupSize = 64;
    VkShaderStageFlags requiredSubgroupSizeStages = VK_SHADER_STAGE_COMPUTE_BIT;
};

MockPdState g_mock;

VKAPI_ATTR VkResult VKAPI_CALL MockEnumExts(
    VkPhysicalDevice, const char*, uint32_t* count, VkExtensionProperties* out) {
    if (!out) {
        *count = static_cast<uint32_t>(g_mock.exts.size());
        return VK_SUCCESS;
    }
    const uint32_t n = std::min(*count, static_cast<uint32_t>(g_mock.exts.size()));
    for (uint32_t i = 0; i < n; ++i) {
        std::memset(&out[i], 0, sizeof(out[i]));
        std::strncpy(out[i].extensionName, g_mock.exts[i], VK_MAX_EXTENSION_NAME_SIZE - 1);
        out[i].specVersion = 1;
    }
    *count = n;
    return n < g_mock.exts.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL MockProps2(VkPhysicalDevice, VkPhysicalDeviceProperties2* p) {
    std::memset(&p->properties, 0, sizeof(p->properties));
    p->properties.apiVersion = g_mock.api_version;
    p->properties.vendorID = 0x1002;
    p->properties.deviceID = 0x7550;
    p->properties.driverVersion = 0x06802000;
    std::strncpy(p->properties.deviceName, "AMD Radeon RX 9070 XT (Mock RDNA4)", VK_MAX_PHYSICAL_DEVICE_NAME_SIZE - 1);

    for (auto* node = reinterpret_cast<VkBaseOutStructure*>(p->pNext); node; node = node->pNext) {
        if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES) {
            auto* p13 = reinterpret_cast<VkPhysicalDeviceVulkan13Properties*>(node);
            p13->minSubgroupSize = g_mock.minSubgroupSize;
            p13->maxSubgroupSize = g_mock.maxSubgroupSize;
            p13->requiredSubgroupSizeStages = g_mock.requiredSubgroupSizeStages;
        } else if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES) {
            auto* dp = reinterpret_cast<VkPhysicalDeviceDriverProperties*>(node);
            std::strncpy(dp->driverName, "radv", VK_MAX_DRIVER_NAME_SIZE - 1);
            std::strncpy(dp->driverInfo, "Mesa 26.2.6 (Mock)", VK_MAX_DRIVER_INFO_SIZE - 1);
        }
    }
}

VKAPI_ATTR void VKAPI_CALL MockFeatures2(VkPhysicalDevice, VkPhysicalDeviceFeatures2* f) {
    std::memset(&f->features, 0, sizeof(f->features));
    f->features.shaderInt16 = g_mock.shaderInt16;
    f->features.shaderStorageImageWriteWithoutFormat = g_mock.shaderStorageImageWriteWithoutFormat;
    f->features.shaderStorageImageExtendedFormats = g_mock.shaderStorageImageExtendedFormats;

    for (auto* node = reinterpret_cast<VkBaseOutStructure*>(f->pNext); node; node = node->pNext) {
        if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES) {
            auto* f11 = reinterpret_cast<VkPhysicalDeviceVulkan11Features*>(node);
            f11->storageBuffer16BitAccess = g_mock.storageBuffer16BitAccess;
            f11->variablePointers = g_mock.variablePointers;
            f11->variablePointersStorageBuffer = g_mock.variablePointersStorageBuffer;
        } else if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) {
            auto* f12 = reinterpret_cast<VkPhysicalDeviceVulkan12Features*>(node);
            f12->shaderInt8 = g_mock.shaderInt8;
            f12->shaderFloat16 = g_mock.shaderFloat16;
            f12->vulkanMemoryModel = g_mock.vulkanMemoryModel;
            f12->vulkanMemoryModelDeviceScope = g_mock.vulkanMemoryModelDeviceScope;
        } else if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES) {
            auto* f13 = reinterpret_cast<VkPhysicalDeviceVulkan13Features*>(node);
            f13->subgroupSizeControl = g_mock.subgroupSizeControl;
            f13->computeFullSubgroups = g_mock.computeFullSubgroups;
        } else if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR) {
            auto* fc = reinterpret_cast<VkPhysicalDeviceCooperativeMatrixFeaturesKHR*>(node);
            fc->cooperativeMatrix = g_mock.cooperativeMatrix;
        } else if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT) {
            auto* f8 = reinterpret_cast<VkPhysicalDeviceShaderFloat8FeaturesEXT*>(node);
            f8->shaderFloat8 = g_mock.shaderFloat8;
            f8->shaderFloat8CooperativeMatrix = g_mock.shaderFloat8CooperativeMatrix;
        } else if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR) {
            auto* fd = reinterpret_cast<VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR*>(node);
            fd->computeDerivativeGroupLinear = g_mock.computeDerivativeGroupLinear;
        }
    }
}

template <typename T>
const T* FindConst(const void* pNext, VkStructureType st) {
    for (const auto* p = reinterpret_cast<const VkBaseInStructure*>(pNext); p; p = p->pNext) {
        if (p->sType == st) return reinterpret_cast<const T*>(p);
    }
    return nullptr;
}

bool HasExtStr(const VkDeviceCreateInfo* ci, const char* name) {
    for (uint32_t i = 0; i < ci->enabledExtensionCount; ++i) {
        if (std::strcmp(ci->ppEnabledExtensionNames[i], name) == 0) return true;
    }
    return false;
}

size_t CountExtStr(const VkDeviceCreateInfo* ci, const char* name) {
    size_t c = 0;
    for (uint32_t i = 0; i < ci->enabledExtensionCount; ++i) {
        if (std::strcmp(ci->ppEnabledExtensionNames[i], name) == 0) ++c;
    }
    return c;
}

void TestCapabilityGate() {
    const auto fake_pd = reinterpret_cast<VkPhysicalDevice>(0x1234);

    // 1. Full FP8 capabilities pass
    g_mock = MockPdState{};
    auto full = bng_fsr4::CheckFp8Support(fake_pd, MockEnumExts, MockFeatures2, MockProps2);
    assert(full.supported);
    assert(full.missing_extensions.empty());
    assert(full.missing_features.empty());
    assert(full.enable_compute_derivatives);
    assert(full.FormatCapabilityReport().find("FP8 capability check: PASS") != std::string::npos);
    assert(full.FormatCapabilityReport().find("Mesa 26.2.6") != std::string::npos);

    // 2. Removing each required extension triggers clean rejection
    for (const char* drop_ext : {
             VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME,
             VK_EXT_SHADER_FLOAT8_EXTENSION_NAME,
             VK_KHR_VULKAN_MEMORY_MODEL_EXTENSION_NAME,
             VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME,
         }) {
        g_mock = MockPdState{};
        g_mock.exts.erase(
            std::remove_if(g_mock.exts.begin(), g_mock.exts.end(),
                           [drop_ext](const char* e) { return std::strcmp(e, drop_ext) == 0; }),
            g_mock.exts.end());
        auto res = bng_fsr4::CheckFp8Support(fake_pd, MockEnumExts, MockFeatures2, MockProps2);
        assert(!res.supported);
        assert(res.missing_extensions.size() == 1);
        assert(res.missing_extensions[0] == drop_ext);

        VkDeviceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        const auto patched = bng_fsr4::PatchDeviceCreateInfo(&ci, res);
        assert(!patched.patched);
        assert(patched.get() == nullptr);
    }

    // 3. Removing any single required feature triggers clean rejection & names exact missing feature
    struct FeatToggle {
        const char* name;
        VkBool32 MockPdState::* field;
    };
    const FeatToggle toggles[] = {
        {"shaderInt16", &MockPdState::shaderInt16},
        {"shaderStorageImageWriteWithoutFormat", &MockPdState::shaderStorageImageWriteWithoutFormat},
        {"shaderStorageImageExtendedFormats", &MockPdState::shaderStorageImageExtendedFormats},
        {"storageBuffer16BitAccess", &MockPdState::storageBuffer16BitAccess},
        {"variablePointers", &MockPdState::variablePointers},
        {"variablePointersStorageBuffer", &MockPdState::variablePointersStorageBuffer},
        {"shaderInt8", &MockPdState::shaderInt8},
        {"shaderFloat16", &MockPdState::shaderFloat16},
        {"vulkanMemoryModel", &MockPdState::vulkanMemoryModel},
        {"vulkanMemoryModelDeviceScope", &MockPdState::vulkanMemoryModelDeviceScope},
        {"subgroupSizeControl", &MockPdState::subgroupSizeControl},
        {"computeFullSubgroups", &MockPdState::computeFullSubgroups},
        {"cooperativeMatrix", &MockPdState::cooperativeMatrix},
        {"shaderFloat8", &MockPdState::shaderFloat8},
        {"shaderFloat8CooperativeMatrix", &MockPdState::shaderFloat8CooperativeMatrix},
    };
    for (const auto& t : toggles) {
        g_mock = MockPdState{};
        g_mock.*(t.field) = VK_FALSE;
        auto res = bng_fsr4::CheckFp8Support(fake_pd, MockEnumExts, MockFeatures2, MockProps2);
        assert(!res.supported);
        assert(!res.missing_features.empty());
        assert(res.FormatCapabilityReport().find(t.name) != std::string::npos);

        VkDeviceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        const auto patched = bng_fsr4::PatchDeviceCreateInfo(&ci, res);
        assert(!patched.patched);
    }

    // 4. Subgroup size range mismatch rejects cleanly
    g_mock = MockPdState{};
    g_mock.minSubgroupSize = 64;
    g_mock.maxSubgroupSize = 64;
    auto sg_fail = bng_fsr4::CheckFp8Support(fake_pd, MockEnumExts, MockFeatures2, MockProps2);
    assert(!sg_fail.supported);
    assert(sg_fail.FormatCapabilityReport().find("32-wide compute subgroups") != std::string::npos);

    // 5. Vulkan 1.2 device rejects cleanly
    g_mock = MockPdState{};
    g_mock.api_version = VK_API_VERSION_1_2;
    auto api_fail = bng_fsr4::CheckFp8Support(fake_pd, MockEnumExts, MockFeatures2, MockProps2);
    assert(!api_fail.supported);
    assert(api_fail.FormatCapabilityReport().find("Vulkan 1.3") != std::string::npos);
}

void TestPNextPatching() {
    g_mock = MockPdState{};
    const auto fake_pd = reinterpret_cast<VkPhysicalDevice>(0x1234);
    const auto support = bng_fsr4::CheckFp8Support(fake_pd, MockEnumExts, MockFeatures2, MockProps2);
    assert(support.supported);

    // Case A: Raw pEnabledFeatures without VkPhysicalDeviceFeatures2 in pNext
    {
        VkPhysicalDeviceFeatures raw{};
        raw.shaderInt64 = VK_TRUE;
        const char* orig_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME};
        VkDeviceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        ci.pEnabledFeatures = &raw;
        ci.enabledExtensionCount = 2;
        ci.ppEnabledExtensionNames = orig_exts;

        const auto patched = bng_fsr4::PatchDeviceCreateInfo(&ci, support);
        assert(patched.patched);
        const VkDeviceCreateInfo* out = patched.get();
        assert(out != nullptr);
        // Must NEVER specify both pEnabledFeatures and VkPhysicalDeviceFeatures2 simultaneously.
        assert(out->pEnabledFeatures != nullptr);
        assert(FindConst<VkPhysicalDeviceFeatures2>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) == nullptr);
        assert(out->pEnabledFeatures->shaderInt64 == VK_TRUE);
        assert(out->pEnabledFeatures->shaderInt16 == VK_TRUE);
        assert(out->pEnabledFeatures->shaderStorageImageWriteWithoutFormat == VK_TRUE);
        // Original caller struct must remain untouched.
        assert(raw.shaderInt16 == VK_FALSE);
        // Extensions must not duplicate VK_KHR_cooperative_matrix.
        assert(CountExtStr(out, VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME) == 1);
        assert(HasExtStr(out, VK_EXT_SHADER_FLOAT8_EXTENSION_NAME));
        assert(HasExtStr(out, VK_KHR_VULKAN_MEMORY_MODEL_EXTENSION_NAME));
        assert(HasExtStr(out, VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME));
        assert(bng_fsr4::HasNoDuplicateFeatureSTypes(out->pNext));
    }

    // Case B: Existing VkLayerDeviceCreateInfo + VkPhysicalDeviceFeatures2 + Vulkan11/12/13 (RAII save/restore)
    {
        VkLayerDeviceLink links[2]{};
        links[0].pNext = &links[1];
        links[1].pNext = nullptr;

        VkPhysicalDeviceVulkan13Features f13{};
        f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        f13.synchronization2 = VK_TRUE;

        VkPhysicalDeviceVulkan12Features f12{};
        f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        f12.pNext = &f13;
        f12.timelineSemaphore = VK_TRUE;

        VkPhysicalDeviceVulkan11Features f11{};
        f11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        f11.pNext = &f12;

        VkPhysicalDeviceFeatures2 f2{};
        f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        f2.pNext = &f11;
        f2.features.robustBufferAccess = VK_TRUE;

        VkLayerDeviceCreateInfo ldci{};
        ldci.sType = VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO;
        ldci.function = VK_LAYER_LINK_INFO;
        ldci.pNext = &f2;
        ldci.u.pLayerInfo = &links[0];

        VkDeviceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        ci.pNext = &ldci;

        {
            const auto patched = bng_fsr4::PatchDeviceCreateInfo(&ci, support);
            assert(patched.patched);
            const VkDeviceCreateInfo* out = patched.get();
            assert(out->pEnabledFeatures == nullptr);
            assert(bng_fsr4::HasNoDuplicateFeatureSTypes(out->pNext));

            // Loader node & caller structs remain untouched in pointer identity and order.
            const auto* out_ld = FindConst<VkLayerDeviceCreateInfo>(out->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
            assert(out_ld == &ldci && out_ld->u.pLayerInfo == &links[0] && out_ld->pNext == &f2);
            const auto* out_f2 = FindConst<VkPhysicalDeviceFeatures2>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
            assert(out_f2 == &f2);
            assert(out_f2->features.robustBufferAccess == VK_TRUE);
            assert(out_f2->features.shaderInt16 == VK_TRUE);
            assert(out_f2->features.shaderStorageImageWriteWithoutFormat == VK_TRUE);
            assert(out_f2->features.shaderStorageImageExtendedFormats == VK_TRUE);
            const auto* out_f11 = FindConst<VkPhysicalDeviceVulkan11Features>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
            assert(out_f11 == &f11 && out_f11->storageBuffer16BitAccess == VK_TRUE && out_f11->variablePointers == VK_TRUE && out_f11->variablePointersStorageBuffer == VK_TRUE);
            const auto* out_f12 = FindConst<VkPhysicalDeviceVulkan12Features>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
            assert(out_f12 == &f12 && out_f12->timelineSemaphore == VK_TRUE && out_f12->shaderInt8 == VK_TRUE && out_f12->shaderFloat16 == VK_TRUE && out_f12->vulkanMemoryModel == VK_TRUE && out_f12->vulkanMemoryModelDeviceScope == VK_TRUE);
            const auto* out_f13 = FindConst<VkPhysicalDeviceVulkan13Features>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
            assert(out_f13 == &f13 && out_f13->synchronization2 == VK_TRUE && out_f13->subgroupSizeControl == VK_TRUE && out_f13->computeFullSubgroups == VK_TRUE);
            const auto* out_coop = FindConst<VkPhysicalDeviceCooperativeMatrixFeaturesKHR>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR);
            assert(out_coop && out_coop->cooperativeMatrix == VK_TRUE);
            const auto* out_fp8 = FindConst<VkPhysicalDeviceShaderFloat8FeaturesEXT>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT);
            assert(out_fp8 && out_fp8->shaderFloat8 == VK_TRUE && out_fp8->shaderFloat8CooperativeMatrix == VK_TRUE);
            const auto* out_deriv = FindConst<VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR);
            assert(out_deriv && out_deriv->computeDerivativeGroupLinear == VK_TRUE);
        }

        // After RAII guard exits scope, all flipped caller fields must be restored cleanly.
        assert(f2.features.robustBufferAccess == VK_TRUE);
        assert(f2.features.shaderInt16 == VK_FALSE);
        assert(f2.features.shaderStorageImageWriteWithoutFormat == VK_FALSE);
        assert(f2.features.shaderStorageImageExtendedFormats == VK_FALSE);
        assert(f11.storageBuffer16BitAccess == VK_FALSE);
        assert(f11.variablePointers == VK_FALSE);
        assert(f11.variablePointersStorageBuffer == VK_FALSE);
        assert(f12.timelineSemaphore == VK_TRUE);
        assert(f12.shaderInt8 == VK_FALSE);
        assert(f12.shaderFloat16 == VK_FALSE);
        assert(f12.vulkanMemoryModel == VK_FALSE);
        assert(f12.vulkanMemoryModelDeviceScope == VK_FALSE);
        assert(f13.synchronization2 == VK_TRUE);
        assert(f13.subgroupSizeControl == VK_FALSE);
        assert(f13.computeFullSubgroups == VK_FALSE);
        assert(ldci.u.pLayerInfo == &links[0]);
    }

    // Case C: Legacy promoted structs (16BitStorage + ShaderFloat16Int8 + SubgroupSizeControl) must NOT add conflicting Vulkan11/12/13 structs
    {
        VkPhysicalDeviceSubgroupSizeControlFeatures ssc{};
        ssc.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES;
        VkPhysicalDeviceShaderFloat16Int8Features f16i8{};
        f16i8.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES;
        f16i8.pNext = &ssc;
        VkPhysicalDevice16BitStorageFeatures s16{};
        s16.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
        s16.pNext = &f16i8;

        VkDeviceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        ci.pNext = &s16;

        {
            const auto patched = bng_fsr4::PatchDeviceCreateInfo(&ci, support);
            assert(patched.patched);
            const VkDeviceCreateInfo* out = patched.get();
            assert(bng_fsr4::HasNoDuplicateFeatureSTypes(out->pNext));
            assert(FindConst<VkPhysicalDeviceVulkan11Features>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES) == nullptr);
            assert(FindConst<VkPhysicalDeviceVulkan12Features>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) == nullptr);
            assert(FindConst<VkPhysicalDeviceVulkan13Features>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES) == nullptr);
            const auto* out_s16 = FindConst<VkPhysicalDevice16BitStorageFeatures>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES);
            assert(out_s16 == &s16 && out_s16->storageBuffer16BitAccess == VK_TRUE);
            const auto* out_vmm = FindConst<VkPhysicalDeviceVulkanMemoryModelFeatures>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES);
            assert(out_vmm && out_vmm->vulkanMemoryModel == VK_TRUE && out_vmm->vulkanMemoryModelDeviceScope == VK_TRUE);
            const auto* out_ssc = FindConst<VkPhysicalDeviceSubgroupSizeControlFeatures>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES);
            assert(out_ssc == &ssc && out_ssc->subgroupSizeControl == VK_TRUE && out_ssc->computeFullSubgroups == VK_TRUE);
        }
        assert(s16.storageBuffer16BitAccess == VK_FALSE);
        assert(f16i8.shaderInt8 == VK_FALSE && f16i8.shaderFloat16 == VK_FALSE);
        assert(ssc.subgroupSizeControl == VK_FALSE && ssc.computeFullSubgroups == VK_FALSE);
    }

    // Case D: Unknown extension pNext structs (including BeamNG's sType=1000203000) placed BEFORE
    // Vulkan12/Vulkan13 feature structs must pass through cleanly in original order and restore on scope exit.
    {
        struct UnknownBarycentricStruct {
            VkStructureType sType;
            void* pNext;
            VkBool32 fragmentShaderBarycentric;
        };
        struct ArbitraryUnknownStruct {
            VkStructureType sType;
            void* pNext;
            uint64_t magic;
        };

        VkPhysicalDeviceVulkan13Features f13{};
        f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        f13.pNext = nullptr;
        f13.synchronization2 = VK_TRUE;

        VkPhysicalDeviceVulkan12Features f12{};
        f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        f12.pNext = &f13;
        f12.timelineSemaphore = VK_TRUE;

        ArbitraryUnknownStruct unk{};
        unk.sType = static_cast<VkStructureType>(1000999001);
        unk.pNext = &f12;
        unk.magic = 0xCAFEBABEDEADBEEFull;

        UnknownBarycentricStruct bary{};
        bary.sType = static_cast<VkStructureType>(1000203000);
        bary.pNext = &unk;
        bary.fragmentShaderBarycentric = VK_TRUE;

        VkLayerDeviceLink link{};
        VkLayerDeviceCreateInfo ldci{};
        ldci.sType = VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO;
        ldci.function = VK_LAYER_LINK_INFO;
        ldci.pNext = &bary;
        ldci.u.pLayerInfo = &link;

        VkDeviceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        ci.pNext = &ldci;

        {
            const auto patched = bng_fsr4::PatchDeviceCreateInfo(&ci, support);
            assert(patched.patched);
            const VkDeviceCreateInfo* out = patched.get();
            assert(out != nullptr);
            assert(out->pEnabledFeatures == nullptr);
            assert(bng_fsr4::HasNoDuplicateFeatureSTypes(out->pNext));

            // Walk chain and verify prepended structs precede the exact untouched suffix:
            // prepended... -> ldci -> bary(1000203000) -> unk(1000999001) -> f12 -> f13 -> nullptr
            bool seen_ldci = false;
            const VkBaseInStructure* prev = nullptr;
            for (const auto* p = reinterpret_cast<const VkBaseInStructure*>(out->pNext); p; p = p->pNext) {
                if (p == reinterpret_cast<const VkBaseInStructure*>(&ldci)) {
                    seen_ldci = true;
                    assert(p->pNext == reinterpret_cast<const VkBaseInStructure*>(&bary));
                }
                prev = p;
            }
            assert(seen_ldci);
            assert(prev == reinterpret_cast<const VkBaseInStructure*>(&f13));
            assert(bary.pNext == &unk && bary.fragmentShaderBarycentric == VK_TRUE);
            assert(unk.pNext == &f12 && unk.magic == 0xCAFEBABEDEADBEEFull);
            assert(f12.pNext == &f13 && f13.pNext == nullptr);

            // Verify required FP8, 1.1, 1.2, and 1.3 features are VK_TRUE during the call.
            const auto* out_f2 = FindConst<VkPhysicalDeviceFeatures2>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
            assert(out_f2 && out_f2->features.shaderInt16 == VK_TRUE &&
                   out_f2->features.shaderStorageImageWriteWithoutFormat == VK_TRUE &&
                   out_f2->features.shaderStorageImageExtendedFormats == VK_TRUE);
            const auto* out_f11 = FindConst<VkPhysicalDeviceVulkan11Features>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
            assert(out_f11 && out_f11->storageBuffer16BitAccess == VK_TRUE &&
                   out_f11->variablePointers == VK_TRUE && out_f11->variablePointersStorageBuffer == VK_TRUE);
            const auto* out_f12 = FindConst<VkPhysicalDeviceVulkan12Features>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
            assert(out_f12 == &f12 && out_f12->timelineSemaphore == VK_TRUE &&
                   out_f12->shaderInt8 == VK_TRUE && out_f12->shaderFloat16 == VK_TRUE &&
                   out_f12->vulkanMemoryModel == VK_TRUE && out_f12->vulkanMemoryModelDeviceScope == VK_TRUE);
            const auto* out_f13 = FindConst<VkPhysicalDeviceVulkan13Features>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
            assert(out_f13 == &f13 && out_f13->synchronization2 == VK_TRUE &&
                   out_f13->subgroupSizeControl == VK_TRUE && out_f13->computeFullSubgroups == VK_TRUE);
            const auto* out_coop = FindConst<VkPhysicalDeviceCooperativeMatrixFeaturesKHR>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR);
            assert(out_coop && out_coop->cooperativeMatrix == VK_TRUE);
            const auto* out_fp8 = FindConst<VkPhysicalDeviceShaderFloat8FeaturesEXT>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT);
            assert(out_fp8 && out_fp8->shaderFloat8 == VK_TRUE && out_fp8->shaderFloat8CooperativeMatrix == VK_TRUE);
        }

        // Exiting the RAII guard scope must restore caller structs cleanly.
        assert(f12.timelineSemaphore == VK_TRUE);
        assert(f12.shaderInt8 == VK_FALSE);
        assert(f12.shaderFloat16 == VK_FALSE);
        assert(f12.vulkanMemoryModel == VK_FALSE);
        assert(f12.vulkanMemoryModelDeviceScope == VK_FALSE);
        assert(f13.synchronization2 == VK_TRUE);
        assert(f13.subgroupSizeControl == VK_FALSE);
        assert(f13.computeFullSubgroups == VK_FALSE);
        assert(bary.fragmentShaderBarycentric == VK_TRUE && bary.pNext == &unk);
        assert(unk.magic == 0xCAFEBABEDEADBEEFull && unk.pNext == &f12);
    }

    // Case E: Unknown struct before existing standalone 8-bit/coop-matrix/fp8 structs + RAII move safety
    {
        struct UnknownNode {
            VkStructureType sType;
            void* pNext;
        };

        VkPhysicalDeviceShaderFloat8FeaturesEXT fp8{};
        fp8.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT;
        fp8.shaderFloat8 = VK_FALSE;
        fp8.shaderFloat8CooperativeMatrix = VK_TRUE;

        VkPhysicalDeviceCooperativeMatrixFeaturesKHR coop{};
        coop.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR;
        coop.pNext = &fp8;
        coop.cooperativeMatrix = VK_FALSE;

        VkPhysicalDevice8BitStorageFeatures s8{};
        s8.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES;
        s8.pNext = &coop;
        s8.storageBuffer8BitAccess = VK_FALSE;

        UnknownNode unk{static_cast<VkStructureType>(1000203000), &s8};

        VkPhysicalDeviceFeatures raw{};
        raw.shaderInt64 = VK_TRUE;

        VkDeviceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        ci.pEnabledFeatures = &raw;
        ci.pNext = &unk;

        {
            auto guard1 = bng_fsr4::PatchDeviceCreateInfo(&ci, support);
            auto guard2 = std::move(guard1);
            assert(!guard1.patched);
            assert(guard2.patched);
            const VkDeviceCreateInfo* out = guard2.get();
            assert(out != nullptr);
            assert(out->pEnabledFeatures == &guard2.enabled_features);
            assert(out->pEnabledFeatures->shaderInt64 == VK_TRUE);
            assert(out->pEnabledFeatures->shaderInt16 == VK_TRUE);
            assert(s8.storageBuffer8BitAccess == VK_TRUE);
            assert(coop.cooperativeMatrix == VK_TRUE);
            assert(fp8.shaderFloat8 == VK_TRUE);
            assert(fp8.shaderFloat8CooperativeMatrix == VK_TRUE);
            assert(FindConst<VkPhysicalDeviceVulkan12Features>(out->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) == nullptr);
            assert(bng_fsr4::HasNoDuplicateFeatureSTypes(out->pNext));
        }

        // Destroyed guard2 must restore modified caller structs while keeping pre-existing VK_TRUE intact.
        assert(s8.storageBuffer8BitAccess == VK_FALSE);
        assert(coop.cooperativeMatrix == VK_FALSE);
        assert(fp8.shaderFloat8 == VK_FALSE);
        assert(fp8.shaderFloat8CooperativeMatrix == VK_TRUE);
        assert(raw.shaderInt16 == VK_FALSE);
    }
}

} // namespace

int main() {
    TestCapabilityGate();
    TestPNextPatching();
    std::cout << "test_device_patch: ALL TESTS PASSED\n";
    return 0;
}
