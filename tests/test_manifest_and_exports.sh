#!/usr/bin/env bash
# Validates:
# 1. packaging/VkLayer_bng_fsr4.json.in schema & enable/disable env vars
# 2. libVkLayer_bng_fsr4.so exported Vulkan layer entry points
# 3. amd_fidelityfx_upscaler_vk.so exported ffx* entry points and absence of INT8/Lite models
# 4. Lua menu mod JSON and status gating logic
set -euo pipefail
cd "$(dirname "$0")/.."

layer_so="build/libVkLayer_bng_fsr4.so"
backend_so="build/amd_fidelityfx_upscaler_vk.so"
manifest="packaging/VkLayer_bng_fsr4.json.in"

[ -f "$layer_so" ] || { echo "missing $layer_so" >&2; exit 1; }
[ -f "$backend_so" ] || { echo "missing $backend_so" >&2; exit 1; }

python3 - "$manifest" <<'PY'
import json, sys
data = json.load(open(sys.argv[1]))
assert data["file_format_version"] == "1.2.0", data
layer = data["layer"]
assert layer["name"] == "VK_LAYER_BNG_fsr4", layer
assert layer["type"] == "GLOBAL", layer
assert layer["library_path"] == "@LIBRARY@", layer
assert layer["enable_environment"] == {"BNG_FSR4": "1"}, layer
assert layer["disable_environment"] == {"BNG_FSR4_DISABLE": "1"}, layer
funcs = layer["functions"]
for sym in ("vkNegotiateLoaderLayerInterfaceVersion", "vkGetInstanceProcAddr", "vkGetDeviceProcAddr"):
    assert funcs.get(sym) == sym, f"missing manifest function {sym}"
print("Manifest JSON validation: PASS")
PY

if command -v nm >/dev/null; then
    layer_syms=$(nm -D --defined-only "$layer_so")
    for sym in vkNegotiateLoaderLayerInterfaceVersion vkGetInstanceProcAddr vkGetDeviceProcAddr vkCreateInstance vkCreateDevice; do
        grep -qw "$sym" <<<"$layer_syms" || { echo "error: $layer_so missing exported symbol $sym" >&2; exit 1; }
    done
    echo "Layer exported symbols validation: PASS"

    backend_syms=$(nm -D --defined-only "$backend_so")
    for sym in ffxCreateContext ffxDestroyContext ffxConfigure ffxQuery ffxDispatch; do
        grep -qw "$sym" <<<"$backend_syms" || { echo "error: $backend_so missing exported symbol $sym" >&2; exit 1; }
    done
    echo "Backend exported symbols validation: PASS"
fi

# Verify no INT8 / Lite providers or BNG_FSR4_VARIANT leaked into binaries or model.json
python3 - "$backend_so" "$layer_so" <<'PY'
import json, sys

model = json.load(open("third_party/fsr4up-vk/data/model.json"))
assert "int8" not in model, "int8 section must not exist in model.json"

for path in sys.argv[1:]:
    blob = open(path, "rb").read()
    for forbidden in (b"FSR4-i8", b"FSR4L-i8", b"BNG_FSR4_VARIANT", b"FSR4UP_INT8"):
        assert forbidden not in blob, f"forbidden INT8 artifact {forbidden!r} found in {path}"

trans = json.load(open("game-mod/bng_fsr4_rdna4/locales/translations/en-US/bngFsr4Rdna4.translation.json"))
assert trans["ui.options.graphics.antialiasMode.bngFsr4Rdna4"] == "FSR 4.1.2 FP8 (Linux)"
lua_src = open("game-mod/bng_fsr4_rdna4/lua/ge/extensions/bngFsr4Rdna4/menuLabel.lua").read()
assert "status.status ~= 'fp8'" in lua_src
assert "bngFsr4Rdna4" in lua_src
print("FP8-only / Lua mod invariants validation: PASS")
PY
