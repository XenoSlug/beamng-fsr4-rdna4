# beamng-fsr4-rdna4

Native Linux **AMD FSR 4.1.2 (RDNA 4 FP8-only)** Vulkan layer for **BeamNG.drive**, combining:
- [`Mob1K7105/beamng-fsr4-linux`](https://github.com/Mob1K7105/beamng-fsr4-linux) (`GPL-2.0-or-later`) — BeamNG.drive `fsrCustom` Vulkan interception, Halton jitter readback, RCAS sharpness tracking, and safe FSR 3 fallback.
- [`auz466/fsr4up-vk`](https://github.com/auz466/fsr4up-vk) (`MIT`) — Native Linux Vulkan implementation of AMD FSR 4.1.2 FP8 backed at build time by AMD FidelityFX SDK v2.4.0.

> [!IMPORTANT]
> **RDNA 4 FP8-Only Repository:** This repository targets **AMD RDNA 4 GPUs with native FP8 cooperative matrix support on Mesa RADV only**. It intentionally excludes all INT8 (`generic`, `navi2`) and `lite` models, INT8 shader overrides, and `BNG_FSR4_VARIANT`.
>
> **Using RDNA 2 or RDNA 3 (RX 6000 / RX 7000)?** Use the upstream INT8 repository instead: [`Mob1K7105/beamng-fsr4-linux`](https://github.com/Mob1K7105/beamng-fsr4-linux).
>
> If launched on an unsupported GPU or driver (or if FP8 initialization fails), this layer leaves `VkDeviceCreateInfo` untouched, logs the exact missing extension/feature, and falls back directly to BeamNG's built-in **FSR 3 (custom)**.

> [!NOTE]
> **Verification Status:** Verified live end-to-end on **AMD Radeon RX 9060 XT (`RADV GFX1200`)** with **Mesa `26.3.1-arch1.3`** and **BeamNG.drive Alpha v0.40.6** (`1715x965 -> 2560x1440`): `FP8 capability check: PASS`, `status -> FP8 active`, `9,467+` frames replaced with `hard: 0`, `124,772` FSR 3 dispatches skipped, RCAS slider tracked, literal **FSR 4.1.2 FP8 (Linux)** menu label verified in-game, visual A/B testing on West Coast USA (`BNG_FSR4=1` vs `BNG_FSR4=0`) confirmed cleaner fine-geometry/fence stability and power-line clarity over stock FSR 3, and active MangoHud worked alongside the layer with zero conflicts. CI validates all builds, C++20 unit/integration checks, menu-mod ZIP packaging, and tarball install on every push.

## Requirements

- **GPU:** AMD RDNA 4 (e.g. Radeon RX 9070 / RX 9070 XT / RX 9060 XT)
- **Driver:** Mesa RADV with Vulkan 1.3+ and FP8 cooperative matrix support:
  - Extensions: `VK_KHR_cooperative_matrix`, `VK_EXT_shader_float8`, `VK_KHR_vulkan_memory_model`, `VK_EXT_subgroup_size_control`
  - Features: `cooperativeMatrix`, `shaderFloat8`, `shaderFloat8CooperativeMatrix`, `shaderInt8`, `shaderInt16`, `shaderFloat16`, `storageBuffer16BitAccess`, `vulkanMemoryModel`, `vulkanMemoryModelDeviceScope`, `subgroupSizeControl`, `computeFullSubgroups`, `variablePointers`, `variablePointersStorageBuffer`, `shaderStorageImageWriteWithoutFormat`, `shaderStorageImageExtendedFormats`, and 32-wide compute subgroup support
- **Game:** Native Linux BeamNG.drive (`BinLinux/BeamNG.drive.x64`, Vulkan renderer)

Verify your Mesa RADV driver exposes the required FP8 extensions before installing:

```sh
vulkaninfo | grep -E "driverInfo|VK_KHR_cooperative_matrix|VK_EXT_shader_float8|VK_KHR_vulkan_memory_model|VK_EXT_subgroup_size_control"
```

## Quick Install (Prebuilt Release)

Install the portable prebuilt Linux release tarball (built on `ubuntu-24.04` for wide glibc compatibility) in one command:

```sh
curl -fsSL https://github.com/XenoSlug/beamng-fsr4-rdna4/releases/latest/download/beamng-fsr4-rdna4.tar.gz | tar xz && ./beamng-fsr4-rdna4-*/install.sh
```

## Build from Source

No AMD binary blobs or extracted shaders are committed to git. `./build.sh` downloads (or accepts via `--dll`) AMD's official FidelityFX SDK v2.4.0 `amd_fidelityfx_upscaler_vk.dll`, verifies its SHA-256 (`4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7`), extracts **only** the FP8 SPIR-V shaders and weights, and compiles both `.so` libraries.

```sh
git clone https://github.com/XenoSlug/beamng-fsr4-rdna4.git
cd beamng-fsr4-rdna4
./build.sh      # or: ./build.sh --dll /path/to/amd_fidelityfx_upscaler_vk.dll
./install.sh    # installs layer, FP8 backend, manifest, uninstaller, and menu mod
```

To build a redistributable tarball (including source code for GPL compliance):

```sh
./package.sh    # writes dist/beamng-fsr4-rdna4-<version>.tar.gz
```

## Usage in BeamNG.drive

1. Set Steam Launch Options for BeamNG.drive:
   ```
   BNG_FSR4=1 %command%
   ```
2. In-game, open **Options → Graphics → Anti-aliasing** and select **FSR 3 (custom)**.
   - When the layer's live status (`~/.cache/bng-fsr4/status.json`) reports `"status": "fp8"`, the optional Lua menu mod displays **FSR 4.1.2 FP8 (Linux)**.
   - If the GPU/driver is unsupported or FP8 fails to initialize, the status reports `"passthrough"` and the menu leaves **FSR 3 (custom)** untouched.
3. Verify `~/.cache/bng-fsr4/events.log` contains:
   - `FP8 capability check: PASS`
   - `FSR4: status -> FP8 active`
   - `FSR4: frames replaced ... hard 0`

## Uninstall

```sh
~/.local/share/bng-fsr4/uninstall.sh
```

Then remove `BNG_FSR4=1` from BeamNG.drive's Steam Launch Options.

## Documentation

- [docs/INSTALL.md](docs/INSTALL.md) — Dependencies, offline builds, Steam setup, runtime options, troubleshooting
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — Integration design, reentrancy isolation, `pNext` patching, depth/layout sync
- [docs/VERIFICATION.md](docs/VERIFICATION.md) — Automated checks and live RDNA 4 verification checklist
- [docs/LICENSING.md](docs/LICENSING.md) — GPL-2.0-or-later, `fsr4up-vk` MIT, and AMD FidelityFX SDK 2.4.0 MIT notices
