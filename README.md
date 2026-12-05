<p align="center">
  <img src="assets/banner.svg" alt="beamng-fsr4-rdna4 — Native Linux AMD FSR 4.1.2 FP8 for Mesa RADV and BeamNG.drive" width="100%" />
</p>

<p align="center">
  <a href="https://github.com/XenoSlug/beamng-fsr4-rdna4/releases/latest">
    <img src="https://img.shields.io/github/v/release/XenoSlug/beamng-fsr4-rdna4?style=for-the-badge&color=e11d48&labelColor=0b0d11&label=Release" alt="Latest Release" />
  </a>
  <a href="https://github.com/XenoSlug/beamng-fsr4-rdna4/actions/workflows/ci.yml">
    <img src="https://img.shields.io/github/actions/workflow/status/XenoSlug/beamng-fsr4-rdna4/ci.yml?branch=main&style=for-the-badge&color=e11d48&labelColor=0b0d11&label=CI" alt="CI Status" />
  </a>
  <a href="docs/LICENSING.md">
    <img src="https://img.shields.io/badge/License-GPL--2.0%2B-e11d48?style=for-the-badge&labelColor=0b0d11" alt="License: GPL-2.0+" />
  </a>
  <img src="https://img.shields.io/badge/Target-RDNA%204%20FP8-ef4444?style=for-the-badge&labelColor=0b0d11" alt="Target: RDNA 4 FP8" />
  <img src="https://img.shields.io/badge/Mesa-RADV%20VK%201.3%2B-1e2430?style=for-the-badge&labelColor=0b0d11" alt="Mesa RADV" />
</p>

> [!IMPORTANT]
> **RDNA 4 FP8-Only:** This repository targets **AMD RDNA 4 GPUs (`GFX12`) with native FP8 cooperative matrix support on Mesa RADV only**—supporting resolutions through ultrawide/5K/8K up to `7680x4320`. It intentionally excludes INT8 (`generic`, `navi2`) and `lite` models.
>
> **Using RDNA 2 or RDNA 3 (RX 6000 / RX 7000)?** Use the upstream repository instead: [`Mob1K7105/beamng-fsr4-linux`](https://github.com/Mob1K7105/beamng-fsr4-linux).

---

## Quick Install

Install the prebuilt Linux release (built on `ubuntu-24.04`) using a self-cleaning temporary directory:

```sh
(tmp=$(mktemp -d) && trap 'rm -rf "$tmp"' EXIT && curl -fsSL https://github.com/XenoSlug/beamng-fsr4-rdna4/releases/latest/download/beamng-fsr4-rdna4.tar.gz | tar xz -C "$tmp" && "$tmp"/beamng-fsr4-rdna4-*/install.sh)
```

> [!NOTE]
> Upgrading from `Mob1K7105/beamng-fsr4-linux`? `install.sh` automatically warns about and removes leftover conflicting `bng_fsr4_linux.zip` menu mods and duplicate `bng_fsr4*.json` implicit layer manifests before installing. Pass `--no-menu-mod` if you want to skip `bng_fsr4_rdna4.zip`.

---

## Usage

1. Set BeamNG.drive launch options in Steam (**Properties → Launch Options**):
   ```sh
   BNG_FSR4=1 %command%
   ```
   *(The layer stays inert in non-`BeamNG.drive` processes even if launchers inherit `BNG_FSR4=1`.)*
2. Launch BeamNG.drive with the **Vulkan** renderer and select **Options → Graphics → Anti-aliasing → FSR 3 (custom)**.
3. When FP8 is active, the optional Lua menu mod relabels it to **`FSR 4.1.2 FP8 (Linux)`**. If FP8 requirements are unmet or output dimensions exceed `7680x4320`, the layer fails open cleanly to native **FSR 3 (custom)** without permanently disabling FP8 for subsequent resolution changes.

---

## Verify

Check live runtime status and logs after launching BeamNG:

- **`~/.cache/bng-fsr4/status.json`**
  ```json
  {"layer":"bng-fsr4-rdna4","status":"fp8","ok":true,"hard":0,"reason":"FP8 active"}
  ```
- **`~/.cache/bng-fsr4/events.log`** — expected lines:
  ```text
  FP8 capability check: PASS
  FSR4: status -> FP8 active
  FSR4: frames replaced ... hard 0
  ```

<details>
<summary>Check Mesa RADV FP8 prerequisites before installing</summary>

```sh
vulkaninfo | grep -E "driverInfo|VK_KHR_cooperative_matrix|VK_EXT_shader_float8|VK_KHR_vulkan_memory_model|VK_EXT_subgroup_size_control"
```

Required device extensions: `VK_KHR_cooperative_matrix`, `VK_EXT_shader_float8`, `VK_KHR_vulkan_memory_model`, `VK_EXT_subgroup_size_control`, along with RADV FP8 cooperative matrix features (`shaderFloat8`, `shaderFloat8CooperativeMatrix`, 32-wide compute subgroups).

</details>

---

## Verified Hardware

Live-tested end-to-end on native Linux **BeamNG.drive**:

| Component | Verified Configuration & Observed Result |
|---|---|
| **GPU / Driver** | AMD Radeon **RX 9060 XT (`RADV GFX1200`)** on **Mesa `26.3.1-arch1.3`** |
| **Game / Mode** | **BeamNG.drive Alpha v0.40.6** (Vulkan, `1715x965 -> 2560x1440`) |
| **Runtime Checks** | `FP8 capability check: PASS`, `status -> FP8 active`, **`9,467+` frames replaced**, **`hard: 0`**, **`124,772` FSR 3 dispatches skipped** |
| **Integration** | RCAS sharpness slider tracked, literal `FSR 4.1.2 FP8 (Linux)` UI label verified, West Coast USA (`BNG_FSR4=1` vs `BNG_FSR4=0`) showed cleaner fine geometry/fence stability and power-line clarity over stock FSR 3, active MangoHud confirmed |

---

## Uninstall

```sh
~/.local/share/bng-fsr4/uninstall.sh
```

Then remove `BNG_FSR4=1` from BeamNG.drive's Steam Launch Options.

---

<details>
<summary><strong>Build from Source</strong></summary>

No AMD binary blobs or extracted shaders are committed to git. `./build.sh` downloads (or accepts via `--dll`) AMD FidelityFX SDK v2.4.0's `amd_fidelityfx_upscaler_vk.dll`, verifies SHA-256 `4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7`, extracts **only** the FP8 SPIR-V shaders and weights, and builds both `.so` libraries with `-std=c++20 -O2 -Wall -Wextra -Werror`.

```sh
git clone https://github.com/XenoSlug/beamng-fsr4-rdna4.git
cd beamng-fsr4-rdna4
./build.sh      # or: ./build.sh --dll /path/to/amd_fidelityfx_upscaler_vk.dll
./install.sh
```

Package a redistributable tarball (including source tree for GPL-2.0 compliance):

```sh
./package.sh    # writes dist/beamng-fsr4-rdna4-<version>.tar.gz
```

See [docs/INSTALL.md](docs/INSTALL.md) for per-distro build dependencies and environment variables (`BNG_FSR4_SHARPNESS`, `BNG_FSR4_NO_SHARPEN`, `BNG_FSR4_KEEP_FSR3`, `BNG_FSR4_USERFOLDER`).

</details>

<details>
<summary><strong>How It Works</strong></summary>

1. **Implicit Layer (`VK_LAYER_BNG_fsr4`)**: Hooks only `BeamNG.drive.x64` / `BeamNG.drive.x86_64` when `BNG_FSR4=1` is set and `BNG_FSR4_DISABLE=1` is absent.
2. **Strict FP8 Gate**: Queries RADV extensions/features on physical device selection and patches `VkDeviceCreateInfo` `pNext` for cooperative matrix, float8, memory model, subgroup control, and storage format features. Unsupported GPUs receive unmodified device creation and fall back to native FSR 3.
3. **Render Graph Replacement**: Intercepts BeamNG's `fsr3PrepareInputs`, `fsr3Accumulate`, and `fsr3Rcas` passes, reads back Halton jitter & sharpness parameters, skips redundant intermediate FSR 3 dispatches once active, and invokes `ffxDispatch` in `amd_fidelityfx_upscaler_vk.so` (`fsr4up-vk`).
4. **Resolution & Fallback Safety**: Supports standard, ultrawide (`5120x1440`, `5120x2160`), 5K (`5120x2880`), and 8K (`7680x4320`) outputs. Out-of-range dimensions fail open only while active, and `ffxCreateContext` failures remember the failing `(renderW, renderH, outputW, outputH)` tuple to avoid per-frame stalls while automatically retrying if resolution changes.

Deep dive: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) and [docs/VERIFICATION.md](docs/VERIFICATION.md).

</details>

<details>
<summary><strong>Troubleshooting <code>events.log</code></strong></summary>

- **`FP8 capability check: FAIL`**: Check the exact missing extension/feature printed in `~/.cache/bng-fsr4/events.log` and confirm Mesa RADV matches RDNA 4 FP8 requirements (`vulkaninfo`).
- **`output size out of range (max 7680x4320)`**: Active render window exceeds `7680x4320`; native FSR 3 runs while out of range and FP8 resumes automatically once resized back within bounds.
- **`ffxCreateContext failed`**: Usually indicates insufficient VRAM for the current target resolution; the layer stays cleanly in native FSR 3 without retrying that failing dimension tuple each frame, and automatically retries when you change resolution.
- **Live debugging toggles**: Touch `~/.cache/bng-fsr4/fsr4.disable` to force live handoff back to native FSR 3, or `~/.cache/bng-fsr4/fsr3skip.disable` to keep FSR 3 passes running alongside FSR 4. Remove either file to restore normal behavior.
- **Conflicting upstream install**: Re-running `install.sh` cleans up leftover `bng_fsr4_linux.zip` or non-matching `bng_fsr4*.json` manifests from `Mob1K7105/beamng-fsr4-linux`.

</details>

---

## Credits & Licensing

- [`Mob1K7105/beamng-fsr4-linux`](https://github.com/Mob1K7105/beamng-fsr4-linux) — Licensed under **GPL-2.0-or-later** (`VK_LAYER_BNG_fsr4` BeamNG integration, jitter readback, RCAS tracking, safe fail-open design).
- [`auz466/fsr4up-vk`](https://github.com/auz466/fsr4up-vk) — Licensed under **MIT** (native Linux Vulkan FSR 4.1.2 FP8 implementation).
- **AMD FidelityFX SDK v2.4.0** — Licensed under **MIT** (fetched & SHA-256 verified at build time; no AMD binary blobs committed).

Further reading: [docs/INSTALL.md](docs/INSTALL.md) • [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) • [docs/VERIFICATION.md](docs/VERIFICATION.md) • [docs/LICENSING.md](docs/LICENSING.md)
