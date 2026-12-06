# Architecture

<p align="center">
  <img src="../assets/architecture.svg" alt="beamng-fsr4-rdna4 runtime architecture diagram" width="100%" />
</p>

## Overview & Path Selection

Two integration approaches were evaluated after auditing [`Mob1K7105/beamng-fsr4-linux`](https://github.com/Mob1K7105/beamng-fsr4-linux) and [`auz466/fsr4up-vk`](https://github.com/auz466/fsr4up-vk):

1. **Preferred Path (Chosen): Minimal Backend Integration via `ffx*` API**
   - `libVkLayer_bng_fsr4.so` retains BeamNG's Vulkan interception (`fsrCustom` pass identification, GPU constant-buffer readback for Halton jitter & `cbRCAS` sharpness, FSR 3 skip/handback, and fail-open passthrough) with all INT8/Lite code removed.
   - The upscale pass is executed by a stripped, **FP8-only** build of `fsr4up-vk` (`amd_fidelityfx_upscaler_vk.so`), invoked through AMD's `ffxCreateContext` / `ffxQuery` / `ffxDispatch` / `ffxDestroyContext` API pinned to version ID `0xf5a5ca1e01001002`.
2. **Alternative Path (Not Needed): Native FP8 Replay**
   - Replacing `fsr411` with custom FP8 shader replay is unnecessary because BeamNG's `fsrCustom` input/output image usage flags (`VK_IMAGE_USAGE_SAMPLED_BIT` for color/depth/motion, `VK_IMAGE_USAGE_STORAGE_BIT` for output) already satisfy `fsr4up-vk` directly, and `fsr4up-vk`'s FP8 path has already been verified bit-identical against AMD's signed DLL on RDNA 4 / Mesa RADV across 197 test cases.

## Upstream Audit Findings & Fixes

During the audit of both upstream codebases, two subtle incompatibilities between stock `fsr4up-vk` and a Vulkan implicit layer running inside BeamNG.drive were identified and fixed:

1. **Layer Reentrancy & Dispatchable Handle Isolation (`ffx_api_vk_next.h`):**
   - Stock `fsr4up-vk` obtains physical-device query functions (`vkGetPhysicalDeviceFeatures2`, `vkGetPhysicalDeviceProperties2`, `vkEnumerateDeviceExtensionProperties`, `vkGetPhysicalDeviceMemoryProperties`) via `dlopen("libvulkan.so.1")` + `dlsym`. Inside a Vulkan implicit layer, calling top-level loader trampolines with layer-level `VkPhysicalDevice` handles risks loader trampoline/reentrancy issues.
   - **Fix:** `libVkLayer_bng_fsr4.so` passes its **next-layer** `vkGetDeviceProcAddr` in `ffxCreateBackendVKDesc::deviceContext.vkDeviceProcAddr` AND passes its **next-layer** `(VkInstance, PFN_vkGetInstanceProcAddr)` via an optional chained descriptor `ffxBackendVKInstanceProcDesc` (`FFX_API_DESC_TYPE_BACKEND_VK_INSTANCE_PROC`). `fsr4up-vk` uses those next-layer dispatch pointers exclusively when provided, bypassing our layer hooks and top-level loader trampolines completely.

2. **BeamNG Depth Format (`VK_FORMAT_D32_SFLOAT_S8_UINT`) Aspect Handling:**
   - BeamNG's `r_input_depth` (`fsr3PrepareInputs` binding 48) is `VK_FORMAT_D32_SFLOAT_S8_UINT`, whereas `fsr4up-vk`'s standalone harness used `VK_FORMAT_R32_SFLOAT`. Stock `fsr4up.cpp` mapped `FFX_API_SURFACE_FORMAT_R32_FLOAT` to `VK_FORMAT_R32_SFLOAT` and hardcoded `VK_IMAGE_ASPECT_COLOR_BIT` when creating `VkImageView`s and layout barriers—which is invalid for `D32_SFLOAT_S8_UINT`.
   - **Fix:** `fsr4up.cpp` now inspects `FfxApiResourceDescription::usage` (`FFX_API_RESOURCE_USAGE_DEPTHTARGET` and `FFX_API_RESOURCE_USAGE_STENCILTARGET`) so `D32_SFLOAT_S8_UINT` views are created as `VK_FORMAT_D32_SFLOAT_S8_UINT` with `VK_IMAGE_ASPECT_DEPTH_BIT`, and layout barriers use `VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT`.

## Capability Gate & Spec-Compliant `VkDeviceCreateInfo` Patching

Implemented in [`layer/device_patch.cpp`](../layer/device_patch.cpp):

1. **Pre-Modification Query:** In `L_CreateDevice`, before touching `VkDeviceCreateInfo`, the layer calls `CheckFp8Support` via the next-layer `vkGetInstanceProcAddr` to verify:
   - Vulkan `apiVersion >= 1.3`
   - Extensions: `VK_KHR_cooperative_matrix`, `VK_EXT_shader_float8`, `VK_KHR_vulkan_memory_model`, `VK_EXT_subgroup_size_control`
   - Features: `cooperativeMatrix`, `shaderFloat8`, `shaderFloat8CooperativeMatrix`, `shaderInt8`, `shaderInt16`, `shaderFloat16`, `storageBuffer16BitAccess`, `vulkanMemoryModel`, `vulkanMemoryModelDeviceScope`, `subgroupSizeControl`, `computeFullSubgroups`, `variablePointers`, `variablePointersStorageBuffer`, `shaderStorageImageWriteWithoutFormat`, `shaderStorageImageExtendedFormats`
   - Properties: `minSubgroupSize <= 32 && maxSubgroupSize >= 32` with `VK_SHADER_STAGE_COMPUTE_BIT`
   - Optional: `VK_KHR_compute_shader_derivatives` (`computeDerivativeGroupLinear`) for SPD auto-exposure.
2. **Untouched Passthrough on Unsupported Hardware:** If any extension or feature is missing—or if `amd_fidelityfx_upscaler_vk.so` fails to load—`VkDeviceCreateInfo` is forwarded completely unmodified, exact missing items are logged to `~/.cache/bng-fsr4/events.log`, `status.json` records `"passthrough"`, and interception stays disabled on that device.
3. **In-Place RAII Save/Restore & Non-Conflicting Prepend `pNext` Patching:** When supported, `PatchDeviceCreateInfo` leaves unknown extension `pNext` structs and `VkLayerDeviceCreateInfo` loader nodes completely untouched in their original chain order, patches existing feature structs (`VkPhysicalDeviceFeatures2`, `VkPhysicalDeviceVulkan11/12/13Features`, standalone 16-bit/8-bit/float16int8/memory-model/subgroup/variable-pointer structs, `CooperativeMatrixFeaturesKHR`, `ShaderFloat8FeaturesEXT`, `ComputeShaderDerivativesFeaturesKHR`) in place while recording modified `VkBool32` fields, prepends newly allocated missing feature structs onto a local `VkDeviceCreateInfo::pNext` (avoiding `Vulkan11/12/13Features` conflicts and `pEnabledFeatures` + `VkPhysicalDeviceFeatures2` mutual exclusion), and restores every flipped caller `VkBool32` field in its RAII destructor immediately after `nextCreateDevice(...)` returns.

## Command Buffer State & Synchronization

At `fsr3Rcas.cs.hlsl` dispatch:
1. Input images (`color`, `depth` with `DEPTH|STENCIL` aspect, `motion`) are transitioned from their tracked BeamNG descriptor layouts to `VK_IMAGE_LAYOUT_GENERAL` with an `ALL_COMMANDS -> COMPUTE_SHADER` memory barrier.
2. `ffxDispatch` records the FP8 prepass, 25 FP8 network/border passes, postpass, and optional RCAS pass directly into BeamNG's command buffer (with `FFX_API_RESOURCE_STATE_COMMON` / `UNORDERED_ACCESS` avoiding redundant layout flips).
3. Afterward (even if `ffxDispatch` fails), input layouts are restored to BeamNG's tracked layouts, a `COMPUTE_SHADER -> ALL_COMMANDS` memory barrier makes the output visible, and BeamNG's saved compute pipeline and descriptor set 0 are rebound.

## Live Status & Menu Label

The layer writes `~/.cache/bng-fsr4/status.json` (and mirrors to `<BeamNG user folder>/temp/bng_fsr4/status.json` when present) reporting `"status": "fp8"` or `"status": "passthrough"`. The Lua mod (`bng_fsr4_rdna4.zip`) reads that live status and renames **FSR 3 (custom)** to **FSR 4.1.2 FP8 (Linux)** **only** when `"status": "fp8"` and fresh (`< 30s`).
