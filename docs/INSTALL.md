# Installation and Usage

## 1. Check RDNA 4 & Mesa RADV Support

Ensure your system has an RDNA 4 GPU running Mesa RADV with Vulkan 1.3+ and FP8 cooperative matrix support:

```sh
vulkaninfo --summary | grep -E "deviceName|driverInfo"
vulkaninfo | grep -E "VK_KHR_cooperative_matrix|VK_EXT_shader_float8|VK_KHR_vulkan_memory_model|VK_EXT_subgroup_size_control"
vulkaninfo | grep -E "cooperativeMatrix\b|shaderFloat8\b|shaderFloat8CooperativeMatrix|vulkanMemoryModelDeviceScope|computeFullSubgroups"
```

If any of those extensions or features are missing, the layer will automatically leave `VkDeviceCreateInfo` untouched and pass through to BeamNG's native **FSR 3 (custom)**.

## 2. Quick Install (Prebuilt Release)

Install the portable `ubuntu-24.04` prebuilt release in one command:

```sh
(tmp=$(mktemp -d) && trap 'rm -rf "$tmp"' EXIT && curl -fsSL https://github.com/XenoSlug/beamng-fsr4-rdna4/releases/latest/download/beamng-fsr4-rdna4.tar.gz | tar xz -C "$tmp" && "$tmp"/beamng-fsr4-rdna4-*/install.sh)
```

*(Pass `--no-menu-mod` after `./install.sh` if you prefer to omit `bng_fsr4_rdna4.zip`.)*

## 3. Build Prerequisites (Building from Source)

- **Arch Linux:** `sudo pacman -S cmake ninja gcc python vulkan-headers curl`
- **Ubuntu / Debian:** `sudo apt install cmake ninja-build g++ python3 libvulkan-dev curl binutils`
- **Fedora:** `sudo dnf install cmake ninja-build gcc-c++ python3 vulkan-headers curl`

> Note: `./build.sh` checks whether your system `<vulkan/vulkan_core.h>` defines `VK_EXT_SHADER_FLOAT8_EXTENSION_NAME`. On older distros (e.g. Ubuntu 24.04) where system headers predate FP8, `./build.sh` automatically fetches and SHA-256 verifies Khronos `Vulkan-Headers` (`vulkan-sdk-1.4.363.0`) into `build/deps/`.

## 4. Build and Install

### Online build (auto-downloads & verifies AMD DLL)

```sh
./build.sh
./install.sh
```

### Offline build (using a local AMD FidelityFX SDK v2.4.0 DLL)

```sh
./build.sh --dll /path/to/amd_fidelityfx_upscaler_vk.dll
./install.sh
```

`./build.sh` verifies the DLL against SHA-256 `4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7` and refuses any mismatched binary.

### Installed Locations

`./install.sh` (pass `--no-menu-mod` to skip the Lua UI label mod) installs:

| Component | Path |
|---|---|
| Layer & FP8 backend | `~/.local/share/bng-fsr4/libVkLayer_bng_fsr4.so`, `amd_fidelityfx_upscaler_vk.so` |
| Uninstaller | `~/.local/share/bng-fsr4/uninstall.sh` |
| Implicit Vulkan layer manifest | `~/.local/share/vulkan/implicit_layer.d/VkLayer_bng_fsr4.json` |
| Optional Lua menu label mod | `~/.local/share/BeamNG/BeamNG.drive/current/mods/bng_fsr4_rdna4.zip` |

## 5. Enable in BeamNG.drive

1. In Steam: **BeamNG.drive → Properties → Launch Options**:
   ```
   BNG_FSR4=1 %command%
   ```
   *(The layer stays inert in all non-`BeamNG.drive` processes even when `BNG_FSR4=1` is inherited by Steam/wrappers.)*
2. Launch BeamNG.drive (Vulkan renderer) and set **Options → Graphics → Anti-aliasing** to **FSR 3 (custom)** (displayed as **FSR 4.1.2 FP8 (Linux)** when FP8 is active and the menu mod is enabled).

## 6. Runtime Environment Variables & Toggles

| Variable / File | Effect |
|---|---|
| `BNG_FSR4=1` | Activates the implicit Vulkan layer for `BeamNG.drive` |
| `BNG_FSR4_DISABLE=1` | Forces the layer off |
| `BNG_FSR4_SHARPNESS=<0..1>` | Overrides the game's RCAS sharpness slider with a fixed value |
| `BNG_FSR4_NO_SHARPEN=1` | Disables FSR 4 RCAS sharpening |
| `BNG_FSR4_KEEP_FSR3=1` | Keeps BeamNG's FSR 3 intermediate passes running alongside FSR 4 |
| `BNG_FSR4_USERFOLDER=<path>` | Overrides BeamNG user folder for the Lua mod's VFS status mirror |
| `~/.cache/bng-fsr4/fsr4.disable` | Create while running to hand back to native FSR 3 (after 32 handover frames); delete to re-enable |
| `~/.cache/bng-fsr4/fsr3skip.disable` | Create while running to stop skipping FSR 3 intermediate passes |

## 7. Inspecting Logs & Live Status

- `~/.cache/bng-fsr4/events.log`: shows GPU name, Mesa driver version, FP8 capability gate result (`PASS` or exact missing extension/feature), active status (`FP8 active` vs `passthrough to native FSR 3`), and periodic `FSR4: frames replaced ... hard ...` lines.
- `~/.cache/bng-fsr4/status.json`: live JSON status (`"status": "fp8"` vs `"status": "passthrough"`).
