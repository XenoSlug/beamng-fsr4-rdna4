# Verification

## Automated Checks (Run in CI on `ubuntu-latest`)

Every push and pull request to `main` executes [`.github/workflows/ci.yml`](../.github/workflows/ci.yml):

1. **Clean C++20 Build (`./build.sh --build-tests`):**
   - Compiles `amd_fidelityfx_upscaler_vk.so` (FP8-only `fsr4up-vk` backend) and `libVkLayer_bng_fsr4.so` with `-std=c++20 -Wall -Wextra -Werror`.
   - Fetches and SHA-256 verifies AMD FidelityFX SDK v2.4.0 `amd_fidelityfx_upscaler_vk.dll` (`4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7`).
2. **Unit Tests (`tests/test_device_patch.cpp`, `tests/test_layer_config.cpp`):**
   - RAII `pNext` in-place save/restore and non-conflicting prepending across unknown extension structs (including BeamNG's `sType=1000203000` ahead of `Vulkan12/13Features`), `VkLayerDeviceCreateInfo`, standalone 16-bit/8-bit/float16int8/memory-model/subgroup/variable-pointer structs, raw `pEnabledFeatures` mutual exclusion, and zero duplicate `sType`s.
   - Capability gate checks: full RDNA 4 FP8 capability set passes; dropping any single required extension, feature, subgroup size requirement, or Vulkan 1.3 version rejects cleanly and leaves `VkDeviceCreateInfo` untouched.
   - Runtime config & live status writer (`~/.cache/bng-fsr4/status.json` `fp8` vs `passthrough`, `BNG_FSR4=1` process gating).
3. **Backend Integration Tests (`tests/test_ffx_integration.cpp`):**
   - Loads `amd_fidelityfx_upscaler_vk.so`, validates `0xf5a5ca1e01001002` version reporting, verifies `ffxBackendVKInstanceProcDesc` next-layer proc-addr dispatch, and confirms a mock RDNA 3 INT8-capable device receives `0` providers and `FFX_API_RETURN_NO_PROVIDER` (never silently falling back to INT8).
4. **Manifest, Exports, Menu Mod & Tampered DLL Checks (`tests/test_manifest_and_exports.sh`, `tests/test_menu_mod.sh`, `tests/test_dll_verify.sh`):**
   - Validates `VkLayer_bng_fsr4.json.in` JSON schema and exported ELF symbols (`vkNegotiateLoaderLayerInterfaceVersion`, `vkGetInstanceProcAddr`, `vkGetDeviceProcAddr`, `vkCreateInstance`, `vkCreateDevice`).
   - Confirms absence of INT8/Lite identifiers or `BNG_FSR4_VARIANT` in built binaries and `model.json`.
   - Validates `bng_fsr4_rdna4.zip` layout and ensures `menuLabel.lua` uses literal `FSR 4.1.2 FP8 (Linux)` with no unresolved `ui.*` key leaks.
   - Verifies tampered/invalid DLLs are rejected by SHA-256 verification.
5. **Packaging & Sandbox Install (`./package.sh`, `tests/run_tests.sh`):**
   - Packages tarball in `dist/`, verifies `SHA256SUMS`, and tests `install.sh` / `uninstall.sh` inside a sandboxed `XDG_DATA_HOME`.

## Hardware Status

Fully verified end-to-end on live RDNA 4 hardware (commits `cc6eb85` and `3b15e51`):

- **GPU / Driver:** AMD Radeon RX 9060 XT (`RADV GFX1200`), Mesa `26.3.1-arch1.3`
- **Game / Resolution:** BeamNG.drive Alpha v0.40.6 (Vulkan), `1715x965 -> 2560x1440`
- **Observed Results:**
  - `FP8 capability check: PASS` and `status -> FP8 active`
  - `9,467+` frames replaced with `hard: 0`
  - `124,772` FSR 3 dispatches skipped cleanly
  - Game RCAS sharpness slider tracked dynamically
  - Anti-Aliasing / Upscaling dropdown cleanly displays literal **FSR 4.1.2 FP8 (Linux)** (no raw `ui.*` key leak)
  - Visual A/B comparison on West Coast USA (`BNG_FSR4=1` vs `BNG_FSR4=0`) confirmed cleaner fine-geometry/fence stability and power-line clarity over native FSR 3
  - Ran alongside active MangoHud with zero layer/overlay conflicts

## Live RDNA 4 Verification Checklist

On an RDNA 4 Linux system with Mesa RADV:

1. Confirm Vulkan FP8 support:
   ```sh
   vulkaninfo | grep -E "deviceName|driverInfo|VK_KHR_cooperative_matrix|VK_EXT_shader_float8"
   ```
2. Build and install:
   ```sh
   ./build.sh && ./install.sh
   ```
3. Launch BeamNG.drive from Steam with `BNG_FSR4=1 %command%` and select **Options → Graphics → Anti-aliasing → FSR 3 (custom)**.
4. Confirm in-game menu shows **FSR 4.1.2 FP8 (Linux)** (when the menu mod is enabled), and inspect `~/.cache/bng-fsr4/events.log`:
   - Expected capability line: `FSR4: GPU="..." ... -> FP8 capability check: PASS`
   - Expected active status: `FSR4: status -> FP8 active`
   - Expected context creation: `FSR4: FP8 context created (render=... output=... autoExposure=1)`
   - Expected steady-state counter: `FSR4: frames replaced ... hard 0`
5. Inspect `~/.cache/bng-fsr4/status.json`:
   - Expected `"status":"fp8","ok":true`.
