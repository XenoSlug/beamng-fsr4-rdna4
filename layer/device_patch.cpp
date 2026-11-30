// SPDX-License-Identifier: GPL-2.0-or-later
#include "device_patch.hpp"

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <set>
#include <sstream>
#include <utility>

namespace bng_fsr4 {

namespace {

template <typename T>
inline T VkStruct(VkStructureType st, void* next = nullptr) {
    T v{};
    v.sType = st;
    v.pNext = next;
    return v;
}

bool HasExt(const std::vector<VkExtensionProperties>& exts, const char* name) {
    return std::any_of(exts.begin(), exts.end(), [name](const VkExtensionProperties& e) {
        return std::strcmp(e.extensionName, name) == 0;
    });
}

bool HasExtName(const std::vector<const char*>& exts, const char* name) {
    return std::any_of(exts.begin(), exts.end(), [name](const char* e) {
        return e && std::strcmp(e, name) == 0;
    });
}

std::string JoinList(const std::vector<std::string>& items) {
    std::ostringstream oss;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) oss << ", ";
        oss << items[i];
    }
    return oss.str();
}

template <typename T>
uint8_t* AllocClone(const void* src, std::vector<std::unique_ptr<uint8_t[]>>& owned) {
    auto buf = std::make_unique<uint8_t[]>(sizeof(T));
    std::memcpy(buf.get(), src, sizeof(T));
    reinterpret_cast<VkBaseOutStructure*>(buf.get())->pNext = nullptr;
    uint8_t* raw = buf.get();
    owned.push_back(std::move(buf));
    return raw;
}

template <typename T>
T* AllocNew(VkStructureType st, std::vector<std::unique_ptr<uint8_t[]>>& owned) {
    auto buf = std::make_unique<uint8_t[]>(sizeof(T));
    std::memset(buf.get(), 0, sizeof(T));
    auto* ptr = reinterpret_cast<T*>(buf.get());
    ptr->sType = st;
    ptr->pNext = nullptr;
    owned.push_back(std::move(buf));
    return ptr;
}

uint8_t* CloneKnownStruct(
    const VkBaseInStructure* node,
    std::vector<std::unique_ptr<uint8_t[]>>& owned,
    VkLayerDeviceLink* next_layer_link) {
    switch (node->sType) {
    case VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO: {
        uint8_t* raw = AllocClone<VkLayerDeviceCreateInfo>(node, owned);
        auto* ld = reinterpret_cast<VkLayerDeviceCreateInfo*>(raw);
        if (ld->function == VK_LAYER_LINK_INFO && next_layer_link != nullptr) {
            ld->u.pLayerInfo = next_layer_link;
        }
        return raw;
    }
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2:
        return AllocClone<VkPhysicalDeviceFeatures2>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES:
        return AllocClone<VkPhysicalDeviceVulkan11Features>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES:
        return AllocClone<VkPhysicalDeviceVulkan12Features>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES:
        return AllocClone<VkPhysicalDeviceVulkan13Features>(node, owned);
#ifdef VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES:
        return AllocClone<VkPhysicalDeviceVulkan14Features>(node, owned);
#endif
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR:
        return AllocClone<VkPhysicalDeviceCooperativeMatrixFeaturesKHR>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT:
        return AllocClone<VkPhysicalDeviceShaderFloat8FeaturesEXT>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR:
        return AllocClone<VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES:
        return AllocClone<VkPhysicalDevice16BitStorageFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES:
        return AllocClone<VkPhysicalDeviceVariablePointersFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES:
        return AllocClone<VkPhysicalDevice8BitStorageFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES:
        return AllocClone<VkPhysicalDeviceShaderFloat16Int8Features>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES:
        return AllocClone<VkPhysicalDeviceVulkanMemoryModelFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES:
        return AllocClone<VkPhysicalDeviceSubgroupSizeControlFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES:
        return AllocClone<VkPhysicalDeviceSynchronization2Features>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES:
        return AllocClone<VkPhysicalDeviceDynamicRenderingFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_FEATURES:
        return AllocClone<VkPhysicalDeviceMaintenance4Features>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES:
        return AllocClone<VkPhysicalDeviceShaderIntegerDotProductFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES:
        return AllocClone<VkPhysicalDeviceScalarBlockLayoutFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES:
        return AllocClone<VkPhysicalDeviceTimelineSemaphoreFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES:
        return AllocClone<VkPhysicalDeviceBufferDeviceAddressFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES:
        return AllocClone<VkPhysicalDeviceDescriptorIndexingFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES:
        return AllocClone<VkPhysicalDeviceMultiviewFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES:
        return AllocClone<VkPhysicalDeviceProtectedMemoryFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES:
        return AllocClone<VkPhysicalDeviceSamplerYcbcrConversionFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES:
        return AllocClone<VkPhysicalDeviceShaderDrawParametersFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES:
        return AllocClone<VkPhysicalDeviceHostQueryResetFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES:
        return AllocClone<VkPhysicalDeviceImagelessFramebufferFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_UNIFORM_BUFFER_STANDARD_LAYOUT_FEATURES:
        return AllocClone<VkPhysicalDeviceUniformBufferStandardLayoutFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES:
        return AllocClone<VkPhysicalDeviceSeparateDepthStencilLayoutsFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIVATE_DATA_FEATURES:
        return AllocClone<VkPhysicalDevicePrivateDataFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INLINE_UNIFORM_BLOCK_FEATURES:
        return AllocClone<VkPhysicalDeviceInlineUniformBlockFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES:
        return AllocClone<VkPhysicalDeviceShaderDemoteToHelperInvocationFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TERMINATE_INVOCATION_FEATURES:
        return AllocClone<VkPhysicalDeviceShaderTerminateInvocationFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ZERO_INITIALIZE_WORKGROUP_MEMORY_FEATURES:
        return AllocClone<VkPhysicalDeviceZeroInitializeWorkgroupMemoryFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES:
        return AllocClone<VkPhysicalDeviceImageRobustnessFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES:
        return AllocClone<VkPhysicalDevicePipelineCreationCacheControlFeatures>(node, owned);
    case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT:
        return AllocClone<VkPhysicalDeviceRobustness2FeaturesEXT>(node, owned);
    case VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO:
        return AllocClone<VkDeviceGroupDeviceCreateInfo>(node, owned);
    case VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR:
        return AllocClone<VkDeviceQueueGlobalPriorityCreateInfoKHR>(node, owned);
    default:
        return nullptr;
    }
}

VkBaseOutStructure* FindInChain(VkBaseOutStructure* head, VkStructureType st) {
    for (auto* p = head; p; p = p->pNext) {
        if (p->sType == st) return p;
    }
    return nullptr;
}

bool AnyInChain(VkBaseOutStructure* head, std::initializer_list<VkStructureType> types) {
    for (auto* p = head; p; p = p->pNext) {
        for (VkStructureType st : types) {
            if (p->sType == st) return true;
        }
    }
    return false;
}

void AppendNode(VkBaseOutStructure*& head, VkBaseOutStructure*& tail, VkBaseOutStructure* node) {
    node->pNext = nullptr;
    if (!head) {
        head = tail = node;
    } else {
        tail->pNext = node;
        tail = node;
    }
}

} // namespace

std::string Fp8SupportInfo::FormatCapabilityReport() const {
    std::ostringstream oss;
    oss << "GPU=\"" << (gpu_name.empty() ? "unknown" : gpu_name) << "\" "
        << "pci=0x" << std::hex << vendor_id << ":0x" << device_id << std::dec << " "
        << "driver=\"" << (driver_name.empty() ? "unknown" : driver_name)
        << (driver_info.empty() ? "" : (" / " + driver_info)) << "\" "
        << "apiVersion=" << VK_API_VERSION_MAJOR(api_version) << "."
        << VK_API_VERSION_MINOR(api_version) << "."
        << VK_API_VERSION_PATCH(api_version) << " -> ";
    if (supported) {
        oss << "FP8 capability check: PASS";
    } else {
        oss << "FP8 capability check: FAIL";
        if (!missing_extensions.empty()) {
            oss << " missing extensions=[" << JoinList(missing_extensions) << "]";
        }
        if (!missing_features.empty()) {
            oss << " missing features=[" << JoinList(missing_features) << "]";
        }
    }
    return oss.str();
}

Fp8SupportInfo CheckFp8Support(
    VkPhysicalDevice pd,
    PFN_vkEnumerateDeviceExtensionProperties enum_ext,
    PFN_vkGetPhysicalDeviceFeatures2 get_features2,
    PFN_vkGetPhysicalDeviceProperties2 get_props2) {
    Fp8SupportInfo info;
    if (!pd || !enum_ext || !get_features2 || !get_props2) {
        info.missing_features.push_back("physical device query entry points");
        return info;
    }

    uint32_t ext_count = 0;
    if (enum_ext(pd, nullptr, &ext_count, nullptr) != VK_SUCCESS) {
        info.missing_extensions.push_back("vkEnumerateDeviceExtensionProperties");
        return info;
    }
    std::vector<VkExtensionProperties> exts(ext_count);
    if (ext_count > 0) {
        enum_ext(pd, nullptr, &ext_count, exts.data());
        exts.resize(ext_count);
    }

    // Query base properties first so we know apiVersion before chaining 1.2/1.3 structs.
    auto props = VkStruct<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
    get_props2(pd, &props);
    info.gpu_name = props.properties.deviceName;
    info.vendor_id = props.properties.vendorID;
    info.device_id = props.properties.deviceID;
    info.driver_version = props.properties.driverVersion;
    info.api_version = props.properties.apiVersion;

    const bool has_driver_props = (info.api_version >= VK_API_VERSION_1_2) ||
                                  HasExt(exts, VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME);
    auto props2 = VkStruct<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
    auto p13 = VkStruct<VkPhysicalDeviceVulkan13Properties>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES);
    auto sub_props = VkStruct<VkPhysicalDeviceSubgroupSizeControlProperties>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES);
    auto drv_props = VkStruct<VkPhysicalDeviceDriverProperties>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES);

    void** p_tail = &props2.pNext;
    const bool has_v13_props = info.api_version >= VK_API_VERSION_1_3;
    const bool has_ext_subgroup = HasExt(exts, VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME);
    if (has_v13_props) {
        *p_tail = &p13;
        p_tail = &p13.pNext;
    } else if (has_ext_subgroup) {
        *p_tail = &sub_props;
        p_tail = &sub_props.pNext;
    }
    if (has_driver_props) {
        *p_tail = &drv_props;
        p_tail = &drv_props.pNext;
    }
    get_props2(pd, &props2);

    if (has_driver_props) {
        info.driver_name = drv_props.driverName;
        info.driver_info = drv_props.driverInfo;
    }

    const bool has_coop = HasExt(exts, VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME);
    const bool has_fp8 = HasExt(exts, VK_EXT_SHADER_FLOAT8_EXTENSION_NAME);
    const bool has_vmm = HasExt(exts, VK_KHR_VULKAN_MEMORY_MODEL_EXTENSION_NAME);
    const bool has_ssc = HasExt(exts, VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME);
    info.has_compute_derivatives = HasExt(exts, VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME);

    if (!has_coop) info.missing_extensions.push_back(VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME);
    if (!has_fp8) info.missing_extensions.push_back(VK_EXT_SHADER_FLOAT8_EXTENSION_NAME);
    if (!has_vmm) info.missing_extensions.push_back(VK_KHR_VULKAN_MEMORY_MODEL_EXTENSION_NAME);
    if (!has_ssc) info.missing_extensions.push_back(VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME);

    if (info.api_version < VK_API_VERSION_1_3) {
        info.missing_features.push_back("Vulkan 1.3");
        if (!HasExt(exts, VK_KHR_16BIT_STORAGE_EXTENSION_NAME)) {
            info.missing_extensions.push_back(VK_KHR_16BIT_STORAGE_EXTENSION_NAME);
        }
        if (!HasExt(exts, VK_KHR_8BIT_STORAGE_EXTENSION_NAME)) {
            info.missing_extensions.push_back(VK_KHR_8BIT_STORAGE_EXTENSION_NAME);
        }
        if (!HasExt(exts, VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME)) {
            info.missing_extensions.push_back(VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME);
        }
        if (!HasExt(exts, VK_KHR_VARIABLE_POINTERS_EXTENSION_NAME)) {
            info.missing_extensions.push_back(VK_KHR_VARIABLE_POINTERS_EXTENSION_NAME);
        }
    }

    auto f2 = VkStruct<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    auto f11 = VkStruct<VkPhysicalDeviceVulkan11Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    auto f12 = VkStruct<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    auto f13 = VkStruct<VkPhysicalDeviceVulkan13Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    auto fcoop = VkStruct<VkPhysicalDeviceCooperativeMatrixFeaturesKHR>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR);
    auto ffp8 = VkStruct<VkPhysicalDeviceShaderFloat8FeaturesEXT>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT);
    auto fderiv = VkStruct<VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR);

    void** f_tail = &f2.pNext;
    if (info.api_version >= VK_API_VERSION_1_2) {
        *f_tail = &f11; f_tail = &f11.pNext;
        *f_tail = &f12; f_tail = &f12.pNext;
    }
    if (info.api_version >= VK_API_VERSION_1_3) {
        *f_tail = &f13; f_tail = &f13.pNext;
    }
    if (has_coop) {
        *f_tail = &fcoop; f_tail = &fcoop.pNext;
    }
    if (has_fp8) {
        *f_tail = &ffp8; f_tail = &ffp8.pNext;
    }
    if (info.has_compute_derivatives) {
        *f_tail = &fderiv; f_tail = &fderiv.pNext;
    }
    get_features2(pd, &f2);

    auto req_feat = [&](bool ok, const char* name) {
        if (!ok) info.missing_features.emplace_back(name);
    };

    if (has_coop) req_feat(fcoop.cooperativeMatrix == VK_TRUE, "cooperativeMatrix");
    if (has_fp8) {
        req_feat(ffp8.shaderFloat8 == VK_TRUE, "shaderFloat8");
        req_feat(ffp8.shaderFloat8CooperativeMatrix == VK_TRUE, "shaderFloat8CooperativeMatrix");
    }

    req_feat(f2.features.shaderInt16 == VK_TRUE, "shaderInt16");
    req_feat(f2.features.shaderStorageImageWriteWithoutFormat == VK_TRUE, "shaderStorageImageWriteWithoutFormat");
    req_feat(f2.features.shaderStorageImageExtendedFormats == VK_TRUE, "shaderStorageImageExtendedFormats");

    if (info.api_version >= VK_API_VERSION_1_2) {
        req_feat(f11.storageBuffer16BitAccess == VK_TRUE, "storageBuffer16BitAccess");
        req_feat(f11.variablePointers == VK_TRUE, "variablePointers");
        req_feat(f11.variablePointersStorageBuffer == VK_TRUE, "variablePointersStorageBuffer");
        req_feat(f12.shaderInt8 == VK_TRUE, "shaderInt8");
        req_feat(f12.shaderFloat16 == VK_TRUE, "shaderFloat16");
        req_feat(f12.vulkanMemoryModel == VK_TRUE, "vulkanMemoryModel");
        req_feat(f12.vulkanMemoryModelDeviceScope == VK_TRUE, "vulkanMemoryModelDeviceScope");
    }

    if (info.api_version >= VK_API_VERSION_1_3) {
        req_feat(f13.subgroupSizeControl == VK_TRUE, "subgroupSizeControl");
        req_feat(f13.computeFullSubgroups == VK_TRUE, "computeFullSubgroups");
        req_feat(
            p13.minSubgroupSize <= 32 && p13.maxSubgroupSize >= 32 &&
                (p13.requiredSubgroupSizeStages & VK_SHADER_STAGE_COMPUTE_BIT),
            "32-wide compute subgroups");
    }

    info.enable_compute_derivatives =
        info.has_compute_derivatives && (fderiv.computeDerivativeGroupLinear == VK_TRUE);
    info.supported = info.missing_extensions.empty() && info.missing_features.empty();
    return info;
}

PatchedDeviceCreateInfo PatchDeviceCreateInfo(
    const VkDeviceCreateInfo* src,
    const Fp8SupportInfo& support,
    VkLayerDeviceLink* next_layer_link) {
    PatchedDeviceCreateInfo out;
    if (!src) {
        out.error = "null VkDeviceCreateInfo";
        return out;
    }
    if (!support.supported) {
        out.error = "FP8 not supported";
        return out;
    }

    out.ci = *src;
    if (src->enabledExtensionCount > 0 && src->ppEnabledExtensionNames) {
        out.extensions.assign(src->ppEnabledExtensionNames,
                              src->ppEnabledExtensionNames + src->enabledExtensionCount);
    }
    auto add_ext = [&](const char* name) {
        if (!HasExtName(out.extensions, name)) out.extensions.push_back(name);
    };
    add_ext(VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME);
    add_ext(VK_EXT_SHADER_FLOAT8_EXTENSION_NAME);
    add_ext(VK_KHR_VULKAN_MEMORY_MODEL_EXTENSION_NAME);
    add_ext(VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME);
    if (support.enable_compute_derivatives) {
        add_ext(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME);
    }
    out.ci.enabledExtensionCount = static_cast<uint32_t>(out.extensions.size());
    out.ci.ppEnabledExtensionNames = out.extensions.empty() ? nullptr : out.extensions.data();

    // Deep-copy the caller's pNext chain so we never mutate caller memory and
    // never duplicate any feature sType.
    VkBaseOutStructure* head = nullptr;
    VkBaseOutStructure* tail = nullptr;
    const auto* cursor = reinterpret_cast<const VkBaseInStructure*>(src->pNext);
    while (cursor) {
        uint8_t* cloned = CloneKnownStruct(cursor, out.owned_nodes, next_layer_link);
        if (!cloned) {
            // Check whether any downstream node is a struct we might need to patch.
            for (const auto* rem = cursor->pNext; rem; rem = rem->pNext) {
                if (rem->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 ||
                    rem->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES ||
                    rem->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES ||
                    rem->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES ||
                    rem->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR ||
                    rem->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT ||
                    rem->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR) {
                    out.error = "unsupported unknown pNext struct before patchable feature struct (sType=" +
                                std::to_string(static_cast<int>(cursor->sType)) + ")";
                    out.owned_nodes.clear();
                    return out;
                }
            }
            // Safe to preserve the unknown suffix read-only at the tail, and
            // prepend new structs before head so we never touch unknown->pNext.
            break;
        }
        AppendNode(head, tail, reinterpret_cast<VkBaseOutStructure*>(cloned));
        cursor = cursor->pNext;
    }

    auto insert_new = [&](VkBaseOutStructure* node) {
        AppendNode(head, tail, node);
    };

    // 1. Core features: VkPhysicalDeviceFeatures2 vs pEnabledFeatures (mutually exclusive in Vulkan).
    if (auto* f2 = reinterpret_cast<VkPhysicalDeviceFeatures2*>(
            FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2))) {
        if (src->pEnabledFeatures) {
            // Merge any caller flags if an app erroneously provided both, then clear pEnabledFeatures.
            const auto& ef = *src->pEnabledFeatures;
            const auto* src_fields = reinterpret_cast<const VkBool32*>(&ef);
            auto* dst_fields = reinterpret_cast<VkBool32*>(&f2->features);
            constexpr size_t count = sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32);
            for (size_t i = 0; i < count; ++i) {
                if (src_fields[i]) dst_fields[i] = VK_TRUE;
            }
        }
        f2->features.shaderInt16 = VK_TRUE;
        f2->features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
        f2->features.shaderStorageImageExtendedFormats = VK_TRUE;
        out.ci.pEnabledFeatures = nullptr;
    } else if (src->pEnabledFeatures) {
        out.enabled_features = *src->pEnabledFeatures;
        out.enabled_features.shaderInt16 = VK_TRUE;
        out.enabled_features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
        out.enabled_features.shaderStorageImageExtendedFormats = VK_TRUE;
        out.has_enabled_features = true;
        out.ci.pEnabledFeatures = &out.enabled_features;
    } else {
        auto* f2_new = AllocNew<VkPhysicalDeviceFeatures2>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, out.owned_nodes);
        f2_new->features.shaderInt16 = VK_TRUE;
        f2_new->features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
        f2_new->features.shaderStorageImageExtendedFormats = VK_TRUE;
        insert_new(reinterpret_cast<VkBaseOutStructure*>(f2_new));
        out.ci.pEnabledFeatures = nullptr;
    }

    // 2. Vulkan 1.1 features (storageBuffer16BitAccess, variablePointers, variablePointersStorageBuffer).
    if (auto* f11 = reinterpret_cast<VkPhysicalDeviceVulkan11Features*>(
            FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES))) {
        f11->storageBuffer16BitAccess = VK_TRUE;
        f11->variablePointers = VK_TRUE;
        f11->variablePointersStorageBuffer = VK_TRUE;
    } else if (AnyInChain(head, {
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES,
               })) {
        if (auto* s16 = reinterpret_cast<VkPhysicalDevice16BitStorageFeatures*>(
                FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES))) {
            s16->storageBuffer16BitAccess = VK_TRUE;
        } else {
            auto* s16_new = AllocNew<VkPhysicalDevice16BitStorageFeatures>(
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES, out.owned_nodes);
            s16_new->storageBuffer16BitAccess = VK_TRUE;
            insert_new(reinterpret_cast<VkBaseOutStructure*>(s16_new));
        }
        if (auto* vp = reinterpret_cast<VkPhysicalDeviceVariablePointersFeatures*>(
                FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES))) {
            vp->variablePointers = VK_TRUE;
            vp->variablePointersStorageBuffer = VK_TRUE;
        } else {
            auto* vp_new = AllocNew<VkPhysicalDeviceVariablePointersFeatures>(
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES, out.owned_nodes);
            vp_new->variablePointers = VK_TRUE;
            vp_new->variablePointersStorageBuffer = VK_TRUE;
            insert_new(reinterpret_cast<VkBaseOutStructure*>(vp_new));
        }
    } else {
        auto* f11_new = AllocNew<VkPhysicalDeviceVulkan11Features>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, out.owned_nodes);
        f11_new->storageBuffer16BitAccess = VK_TRUE;
        f11_new->variablePointers = VK_TRUE;
        f11_new->variablePointersStorageBuffer = VK_TRUE;
        insert_new(reinterpret_cast<VkBaseOutStructure*>(f11_new));
    }

    // 3. Vulkan 1.2 features (shaderInt8, shaderFloat16, vulkanMemoryModel, vulkanMemoryModelDeviceScope).
    if (auto* f12 = reinterpret_cast<VkPhysicalDeviceVulkan12Features*>(
            FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES))) {
        f12->shaderInt8 = VK_TRUE;
        f12->shaderFloat16 = VK_TRUE;
        f12->vulkanMemoryModel = VK_TRUE;
        f12->vulkanMemoryModelDeviceScope = VK_TRUE;
    } else if (AnyInChain(head, {
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_UNIFORM_BUFFER_STANDARD_LAYOUT_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES,
               })) {
        if (auto* f16i8 = reinterpret_cast<VkPhysicalDeviceShaderFloat16Int8Features*>(
                FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES))) {
            f16i8->shaderInt8 = VK_TRUE;
            f16i8->shaderFloat16 = VK_TRUE;
        } else {
            auto* f16i8_new = AllocNew<VkPhysicalDeviceShaderFloat16Int8Features>(
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES, out.owned_nodes);
            f16i8_new->shaderInt8 = VK_TRUE;
            f16i8_new->shaderFloat16 = VK_TRUE;
            insert_new(reinterpret_cast<VkBaseOutStructure*>(f16i8_new));
        }
        if (auto* vmm = reinterpret_cast<VkPhysicalDeviceVulkanMemoryModelFeatures*>(
                FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES))) {
            vmm->vulkanMemoryModel = VK_TRUE;
            vmm->vulkanMemoryModelDeviceScope = VK_TRUE;
        } else {
            auto* vmm_new = AllocNew<VkPhysicalDeviceVulkanMemoryModelFeatures>(
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES, out.owned_nodes);
            vmm_new->vulkanMemoryModel = VK_TRUE;
            vmm_new->vulkanMemoryModelDeviceScope = VK_TRUE;
            insert_new(reinterpret_cast<VkBaseOutStructure*>(vmm_new));
        }
    } else {
        auto* f12_new = AllocNew<VkPhysicalDeviceVulkan12Features>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, out.owned_nodes);
        f12_new->shaderInt8 = VK_TRUE;
        f12_new->shaderFloat16 = VK_TRUE;
        f12_new->vulkanMemoryModel = VK_TRUE;
        f12_new->vulkanMemoryModelDeviceScope = VK_TRUE;
        insert_new(reinterpret_cast<VkBaseOutStructure*>(f12_new));
    }

    // 4. Vulkan 1.3 features (subgroupSizeControl, computeFullSubgroups).
    if (auto* f13 = reinterpret_cast<VkPhysicalDeviceVulkan13Features*>(
            FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES))) {
        f13->subgroupSizeControl = VK_TRUE;
        f13->computeFullSubgroups = VK_TRUE;
    } else if (AnyInChain(head, {
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIVATE_DATA_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INLINE_UNIFORM_BLOCK_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TERMINATE_INVOCATION_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ZERO_INITIALIZE_WORKGROUP_MEMORY_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES,
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES,
               })) {
        if (auto* ssc = reinterpret_cast<VkPhysicalDeviceSubgroupSizeControlFeatures*>(
                FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES))) {
            ssc->subgroupSizeControl = VK_TRUE;
            ssc->computeFullSubgroups = VK_TRUE;
        } else {
            auto* ssc_new = AllocNew<VkPhysicalDeviceSubgroupSizeControlFeatures>(
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES, out.owned_nodes);
            ssc_new->subgroupSizeControl = VK_TRUE;
            ssc_new->computeFullSubgroups = VK_TRUE;
            insert_new(reinterpret_cast<VkBaseOutStructure*>(ssc_new));
        }
    } else {
        auto* f13_new = AllocNew<VkPhysicalDeviceVulkan13Features>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, out.owned_nodes);
        f13_new->subgroupSizeControl = VK_TRUE;
        f13_new->computeFullSubgroups = VK_TRUE;
        insert_new(reinterpret_cast<VkBaseOutStructure*>(f13_new));
    }

    // 5. Cooperative Matrix KHR.
    if (auto* fcoop = reinterpret_cast<VkPhysicalDeviceCooperativeMatrixFeaturesKHR*>(
            FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR))) {
        fcoop->cooperativeMatrix = VK_TRUE;
    } else {
        auto* fcoop_new = AllocNew<VkPhysicalDeviceCooperativeMatrixFeaturesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR, out.owned_nodes);
        fcoop_new->cooperativeMatrix = VK_TRUE;
        insert_new(reinterpret_cast<VkBaseOutStructure*>(fcoop_new));
    }

    // 6. Shader Float8 EXT.
    if (auto* ffp8 = reinterpret_cast<VkPhysicalDeviceShaderFloat8FeaturesEXT*>(
            FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT))) {
        ffp8->shaderFloat8 = VK_TRUE;
        ffp8->shaderFloat8CooperativeMatrix = VK_TRUE;
    } else {
        auto* ffp8_new = AllocNew<VkPhysicalDeviceShaderFloat8FeaturesEXT>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT, out.owned_nodes);
        ffp8_new->shaderFloat8 = VK_TRUE;
        ffp8_new->shaderFloat8CooperativeMatrix = VK_TRUE;
        insert_new(reinterpret_cast<VkBaseOutStructure*>(ffp8_new));
    }

    // 7. Compute Shader Derivatives KHR (for SPD auto-exposure) when supported.
    if (support.enable_compute_derivatives) {
        if (auto* fderiv = reinterpret_cast<VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR*>(
                FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR))) {
            fderiv->computeDerivativeGroupLinear = VK_TRUE;
        } else {
            auto* fderiv_new = AllocNew<VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR>(
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR, out.owned_nodes);
            fderiv_new->computeDerivativeGroupLinear = VK_TRUE;
            insert_new(reinterpret_cast<VkBaseOutStructure*>(fderiv_new));
        }
    }

    // If an unknown suffix exists after all cloned nodes, attach it at tail without modifying it.
    if (cursor && tail) {
        tail->pNext = const_cast<VkBaseOutStructure*>(reinterpret_cast<const VkBaseOutStructure*>(cursor));
    } else if (cursor && !head) {
        head = const_cast<VkBaseOutStructure*>(reinterpret_cast<const VkBaseOutStructure*>(cursor));
    }

    out.ci.pNext = head;
    out.patched = HasNoDuplicateFeatureSTypes(out.ci.pNext) &&
                  !(out.ci.pEnabledFeatures && FindInChain(head, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2));
    if (!out.patched) {
        out.error = "internal pNext validation failed";
    }
    return out;
}

bool HasNoDuplicateFeatureSTypes(const void* pNext) {
    std::set<int32_t> seen;
    for (const auto* p = reinterpret_cast<const VkBaseInStructure*>(pNext); p; p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO) continue;
        if (!seen.insert(static_cast<int32_t>(p->sType)).second) return false;
    }
    return true;
}

} // namespace bng_fsr4
