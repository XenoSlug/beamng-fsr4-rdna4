#!/usr/bin/env bash
# Builds the FP8-only BeamNG Vulkan layer (build/libVkLayer_bng_fsr4.so) and
# the FP8-only fsr4up-vk backend (build/amd_fidelityfx_upscaler_vk.so).
#
# Usage:
#   ./build.sh [--dll /path/to/amd_fidelityfx_upscaler_vk.dll] [--download]
#              [--build-tests] [--help]
set -euo pipefail
cd "$(dirname "$0")"

DLL_SHA256="4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7"
DLL_URL="https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/v2.4.0/Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_vk.dll"
CACHED_DLL="build/dll/amd_fidelityfx_upscaler_vk.dll"

VK_HEADERS_TAG="vulkan-sdk-1.4.363.0"
VK_HEADERS_SHA256="4a078be12bef21cfebc09d878b77a63cff9d68f899254a0b00d0e37ef73e7f7e"
VK_HEADERS_URL="https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/${VK_HEADERS_TAG}.tar.gz"
CACHED_VK_DIR="build/deps/Vulkan-Headers-${VK_HEADERS_TAG}"

usage() {
    cat <<'USAGE'
usage: ./build.sh [--dll PATH] [--download] [--build-tests] [--help]
  --dll PATH     Path to AMD FidelityFX SDK v2.4.0 amd_fidelityfx_upscaler_vk.dll
  --download     Force re-download of amd_fidelityfx_upscaler_vk.dll
  --build-tests  Also compile native unit/integration test binaries into build/tests/
USAGE
}

dll="${FSR4UP_AMD_DLL:-}"
force_download=0
build_tests=0

while [ $# -gt 0 ]; do
    case "$1" in
        --dll)
            dll="${2:?--dll requires a file path}"
            shift
            ;;
        --download)
            force_download=1
            ;;
        --build-tests)
            build_tests=1
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        -*)
            echo "error: unknown option $1" >&2
            usage >&2
            exit 2
            ;;
        *)
            dll="$1"
            ;;
    esac
    shift
done

die() {
    echo "error: $*" >&2
    exit 1
}

sha256_file() {
    python3 - "$1" <<'PY'
import hashlib, sys
h = hashlib.sha256()
with open(sys.argv[1], 'rb') as f:
    for chunk in iter(lambda: f.read(1 << 20), b''):
        h.update(chunk)
print(h.hexdigest())
PY
}

# ---- toolchain checks
command -v python3 >/dev/null || die "python3 is required"

# If --dll was explicitly supplied, verify its existence and SHA-256 immediately.
if [ -n "$dll" ]; then
    [ -f "$dll" ] || die "DLL not found: $dll"
    got_dll=$(sha256_file "$dll")
    [ "$got_dll" = "$DLL_SHA256" ] || die "DLL SHA-256 verification failed for $dll
  expected: $DLL_SHA256 (FidelityFX SDK v2.4.0 Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_vk.dll)
  got:      $got_dll"
    dll=$(python3 -c "import os,sys; print(os.path.abspath(sys.argv[1]))" "$dll")
    echo "Verified AMD DLL SHA-256: $got_dll"
fi

command -v cmake >/dev/null || die "cmake is required"
if ! command -v g++ >/dev/null && ! command -v clang++ >/dev/null; then
    die "a C++20 compiler (g++ or clang++) is required"
fi
CXX_BIN="${CXX:-$(command -v g++ || command -v clang++)}"

# ---- resolve Vulkan headers new enough for VK_EXT_shader_float8
vk_has_float8() {
    local inc="$1"
    [ -f "$inc/vulkan/vulkan_core.h" ] &&
        grep -q "VK_EXT_SHADER_FLOAT8_EXTENSION_NAME" "$inc/vulkan/vulkan_core.h" &&
        grep -q "VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME" "$inc/vulkan/vulkan_core.h"
}

vk_inc="${VULKAN_HEADERS:-}"
if [ -n "$vk_inc" ]; then
    vk_has_float8 "$vk_inc" || die "VULKAN_HEADERS=$vk_inc lacks VK_EXT_shader_float8 / VK_KHR_cooperative_matrix"
else
    for cand in \
        "third_party/Vulkan-Headers/include" \
        "/usr/include" \
        "/usr/local/include" \
        "$CACHED_VK_DIR/include"; do
        if vk_has_float8 "$cand"; then
            vk_inc="$cand"
            break
        fi
    done
fi

if [ -z "$vk_inc" ]; then
    command -v curl >/dev/null || die "curl is required to fetch Vulkan-Headers ${VK_HEADERS_TAG}"
    echo "Fetching Khronos Vulkan-Headers (${VK_HEADERS_TAG}) for VK_EXT_shader_float8 ..."
    mkdir -p build/deps
    tarball="build/deps/${VK_HEADERS_TAG}.tar.gz"
    curl -fL --retry 3 -o "${tarball}.part" "$VK_HEADERS_URL"
    got_vk=$(sha256_file "${tarball}.part")
    [ "$got_vk" = "$VK_HEADERS_SHA256" ] || {
        rm -f "${tarball}.part"
        die "Vulkan-Headers SHA-256 mismatch: expected $VK_HEADERS_SHA256, got $got_vk"
    }
    mv "${tarball}.part" "$tarball"
    tar -xzf "$tarball" -C build/deps
    vk_inc="$CACHED_VK_DIR/include"
    vk_has_float8 "$vk_inc" || die "extracted Vulkan-Headers invalid"
fi
vk_inc=$(python3 -c "import os,sys; print(os.path.abspath(sys.argv[1]))" "$vk_inc")
echo "Using Vulkan headers: $vk_inc"

# ---- resolve and SHA-256 verify AMD FidelityFX SDK v2.4.0 DLL
if [ -z "$dll" ]; then
    if [ "$force_download" = 0 ] && [ -f "$CACHED_DLL" ] && [ "$(sha256_file "$CACHED_DLL")" = "$DLL_SHA256" ]; then
        dll="$CACHED_DLL"
    else
        command -v curl >/dev/null || die "curl is needed to download amd_fidelityfx_upscaler_vk.dll (or pass --dll PATH)"
        echo "Downloading amd_fidelityfx_upscaler_vk.dll (36 MB) from AMD FidelityFX SDK v2.4.0 ..."
        mkdir -p build/dll
        curl -fL --retry 3 -o "${CACHED_DLL}.part" "$DLL_URL"
        mv "${CACHED_DLL}.part" "$CACHED_DLL"
        dll="$CACHED_DLL"
    fi
    [ -f "$dll" ] || die "DLL not found: $dll"
    got_dll=$(sha256_file "$dll")
    [ "$got_dll" = "$DLL_SHA256" ] || die "DLL SHA-256 verification failed for $dll
  expected: $DLL_SHA256 (FidelityFX SDK v2.4.0 Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_vk.dll)
  got:      $got_dll"
    dll=$(python3 -c "import os,sys; print(os.path.abspath(sys.argv[1]))" "$dll")
    echo "Verified AMD DLL SHA-256: $got_dll"
fi

# ---- build FP8-only fsr4up-vk backend (.so)
gen_flag=()
if [ ! -f build/fsr4up/CMakeCache.txt ]; then
    if command -v ninja >/dev/null; then
        gen_flag=(-G Ninja)
    else
        gen_flag=(-G "Unix Makefiles")
    fi
fi

cmake -S third_party/fsr4up-vk -B build/fsr4up "${gen_flag[@]}" \
    -DCMAKE_CXX_COMPILER="$CXX_BIN" \
    -DFSR4UP_AMD_DLL="$dll" \
    -DVULKAN_HEADERS_DIR="$vk_inc"
cmake --build build/fsr4up -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
cp build/fsr4up/amd_fidelityfx_upscaler_vk.so build/amd_fidelityfx_upscaler_vk.so

# ---- build BeamNG Vulkan layer (.so) with C++20 -Wall -Wextra -Werror
mkdir -p build/layer
COMMON_FLAGS=(
    -std=c++20 -O2 -fPIC -fvisibility=hidden
    -Wall -Wextra -Werror
    -I"$vk_inc"
    -Ilayer
    -Ithird_party/amd-fidelityfx-api
    -Ithird_party/fsr4up-vk/include
)
"$CXX_BIN" "${COMMON_FLAGS[@]}" -c layer/layer_config.cpp -o build/layer/layer_config.o
"$CXX_BIN" "${COMMON_FLAGS[@]}" -c layer/device_patch.cpp -o build/layer/device_patch.o
"$CXX_BIN" "${COMMON_FLAGS[@]}" -c layer/bng_fsr4_layer.cpp -o build/layer/bng_fsr4_layer.o
"$CXX_BIN" -shared -Wl,--no-undefined -Wl,-z,defs \
    build/layer/bng_fsr4_layer.o \
    build/layer/device_patch.o \
    build/layer/layer_config.o \
    -o build/libVkLayer_bng_fsr4.so -ldl

echo "Built: $(pwd)/build/amd_fidelityfx_upscaler_vk.so"
echo "Built: $(pwd)/build/libVkLayer_bng_fsr4.so"

if [ "$build_tests" = 1 ]; then
    mkdir -p build/tests
    "$CXX_BIN" "${COMMON_FLAGS[@]}" -fvisibility=default \
        tests/test_device_patch.cpp layer/device_patch.cpp \
        -o build/tests/test_device_patch
    "$CXX_BIN" "${COMMON_FLAGS[@]}" -fvisibility=default \
        tests/test_layer_config.cpp layer/layer_config.cpp \
        -o build/tests/test_layer_config -ldl
    "$CXX_BIN" "${COMMON_FLAGS[@]}" -fvisibility=default \
        tests/test_ffx_integration.cpp \
        -o build/tests/test_ffx_integration -ldl
    echo "Built tests in $(pwd)/build/tests/"
fi
