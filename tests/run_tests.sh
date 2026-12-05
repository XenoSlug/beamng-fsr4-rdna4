#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

./build/tests/test_device_patch
./build/tests/test_layer_config
./build/tests/test_ffx_integration build/amd_fidelityfx_upscaler_vk.so
./tests/test_manifest_and_exports.sh
./tests/test_dll_verify.sh
./tests/test_menu_mod.sh

# Smoke-test repo install.sh & uninstall.sh in an isolated XDG sandbox
sandbox=$(mktemp -d)
trap 'rm -rf "$sandbox"' EXIT
mkdir -p "$sandbox/data/BeamNG/BeamNG.drive/current/mods"
XDG_DATA_HOME="$sandbox/data" XDG_CACHE_HOME="$sandbox/cache" ./install.sh >/dev/null
[ -f "$sandbox/data/bng-fsr4/libVkLayer_bng_fsr4.so" ]
[ -f "$sandbox/data/bng-fsr4/amd_fidelityfx_upscaler_vk.so" ]
[ -f "$sandbox/data/bng-fsr4/uninstall.sh" ]
[ -f "$sandbox/data/vulkan/implicit_layer.d/VkLayer_bng_fsr4.json" ]
[ -f "$sandbox/data/BeamNG/BeamNG.drive/current/mods/bng_fsr4_rdna4.zip" ]
./tests/test_menu_mod.sh "$sandbox/data/BeamNG/BeamNG.drive/current/mods/bng_fsr4_rdna4.zip"
python3 - "$sandbox/data/vulkan/implicit_layer.d/VkLayer_bng_fsr4.json" "$sandbox/data/bng-fsr4/libVkLayer_bng_fsr4.so" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
assert d["layer"]["library_path"] == sys.argv[2]
PY
XDG_DATA_HOME="$sandbox/data" XDG_CACHE_HOME="$sandbox/cache" "$sandbox/data/bng-fsr4/uninstall.sh" >/dev/null
[ ! -e "$sandbox/data/vulkan/implicit_layer.d/VkLayer_bng_fsr4.json" ]
[ ! -e "$sandbox/data/bng-fsr4" ]
[ ! -e "$sandbox/data/BeamNG/BeamNG.drive/current/mods/bng_fsr4_rdna4.zip" ]

# Regression test: clean up conflicting Mob1K7105/beamng-fsr4-linux artifacts during install
col="$sandbox/collision"
mkdir -p "$col/data/BeamNG/BeamNG.drive/current/mods" "$col/data/vulkan/implicit_layer.d"
printf 'stale-upstream-mod\n' > "$col/data/BeamNG/BeamNG.drive/current/mods/bng_fsr4_linux.zip"
printf '{"file_format_version":"1.2.0","layer":{"name":"VK_LAYER_BNG_fsr4_upstream"}}\n' > "$col/data/vulkan/implicit_layer.d/bng_fsr4_linux.json"
printf '{"unrelated":true}\n' > "$col/data/vulkan/implicit_layer.d/VkLayer_unrelated_other.json"
install_log=$(XDG_DATA_HOME="$col/data" XDG_CACHE_HOME="$col/cache" ./install.sh 2>&1)
grep -q "removing conflicting upstream" <<<"$install_log"
[ ! -e "$col/data/BeamNG/BeamNG.drive/current/mods/bng_fsr4_linux.zip" ]
[ ! -e "$col/data/vulkan/implicit_layer.d/bng_fsr4_linux.json" ]
[ -f "$col/data/vulkan/implicit_layer.d/VkLayer_unrelated_other.json" ]
[ -f "$col/data/vulkan/implicit_layer.d/VkLayer_bng_fsr4.json" ]
[ -f "$col/data/BeamNG/BeamNG.drive/current/mods/bng_fsr4_rdna4.zip" ]
[ -f "$col/data/bng-fsr4/libVkLayer_bng_fsr4.so" ]
[ -f "$col/data/bng-fsr4/amd_fidelityfx_upscaler_vk.so" ]

echo "ALL SUITE CHECKS PASSED"
