# Licensing and Credits

*Not legal advice. Review the full license texts before redistributing binaries.*

## Repository License

The root project (`layer/`, `packaging/`, `game-mod/`, `tests/`, build/install/package scripts) is licensed under **GPL-2.0-or-later** — see [`LICENSE`](../LICENSE), matching [`Mob1K7105/beamng-fsr4-linux`](https://github.com/Mob1K7105/beamng-fsr4-linux).

## Component Breakdown

| Component | License | Upstream Source / Attribution |
|---|---|---|
| Vulkan layer (`layer/`), packaging (`packaging/`), menu mod (`game-mod/`) | **GPL-2.0-or-later** | Derived from [`Mob1K7105/beamng-fsr4-linux`](https://github.com/Mob1K7105/beamng-fsr4-linux) |
| FP8 Vulkan backend (`third_party/fsr4up-vk/`) | **MIT** | Derived from [`auz466/fsr4up-vk`](https://github.com/auz466/fsr4up-vk), Copyright (c) 2026 Austin; see [`third_party/fsr4up-vk/LICENSE`](../third_party/fsr4up-vk/LICENSE) |
| FidelityFX API headers (`third_party/amd-fidelityfx-api/`) | **MIT** | AMD FidelityFX SDK v2.4.0 (`Kits/FidelityFX/api/include`, `Kits/FidelityFX/upscalers/include`); see [`third_party/amd-fidelityfx-api/LICENSE.md`](../third_party/amd-fidelityfx-api/LICENSE.md) |
| Build-time extracted FP8 SPIR-V & weights | **MIT** (AMD SDK exception) | Extracted at build time from AMD FidelityFX SDK v2.4.0 `Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_vk.dll` (SHA-256 `4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7`) |

## AMD FidelityFX SDK v2.4.0 MIT Exception

AMD's FidelityFX SDK v2.4.0 license ([`third_party/amd-fidelityfx-api/AMD-SDK-LICENSE.md`](../third_party/amd-fidelityfx-api/AMD-SDK-LICENSE.md)) uses a proprietary binary license by default, **with an explicit MIT License exception list** that covers:
- `Kits\FidelityFX\api\include\*`
- `Kits\FidelityFX\upscalers\include\*`
- `Kits\FidelityFX\signedbin\amd_fidelityfx_upscaler_vk.dll`

Because `amd_fidelityfx_upscaler_vk.dll` (36 MB) and the extracted SPIR-V/weight blobs are **never committed to git**, the repository itself contains only MIT and GPL-2.0-or-later source/metadata files. When `./package.sh` builds a redistributable binary tarball (`dist/beamng-fsr4-rdna4-<version>.tar.gz`), it bundles:
- Complete corresponding source code (`source/`) to satisfy GPL-2.0-or-later Section 3(a),
- Full copyright & MIT notices (`notices/fsr4up-vk/`, `notices/amd-fidelityfx-api/`), and
- Root `LICENSE` (`GPL-2.0-or-later`).

## Trademarks

"AMD", "Radeon", "FidelityFX", and "FSR" are trademarks of Advanced Micro Devices, Inc. "BeamNG.drive" is a trademark of BeamNG GmbH. This project is unofficial and is not affiliated with or endorsed by AMD or BeamNG GmbH.
