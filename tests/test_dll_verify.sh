#!/usr/bin/env bash
# Verifies SHA-256 DLL validation in tools/setup.py and ./build.sh rejects tampered/wrong DLLs.
set -euo pipefail
cd "$(dirname "$0")/.."

tmp_dir=$(mktemp -d)
trap 'rm -rf "$tmp_dir"' EXIT

bad_dll="$tmp_dir/bad_amd_fidelityfx_upscaler_vk.dll"
printf "NOT_A_VALID_AMD_DLL" > "$bad_dll"

if python3 -I third_party/fsr4up-vk/tools/setup.py --dll "$bad_dll" --out "$tmp_dir/out" 2>"$tmp_dir/setup.err"; then
    echo "error: setup.py unexpectedly accepted invalid DLL" >&2
    exit 1
fi
grep -q "not the DLL this was made for" "$tmp_dir/setup.err"

if ./build.sh --dll "$bad_dll" 2>"$tmp_dir/build.err"; then
    echo "error: build.sh unexpectedly accepted invalid DLL" >&2
    exit 1
fi
grep -q "SHA-256 verification failed" "$tmp_dir/build.err"

echo "test_dll_verify: PASS (tampered DLL cleanly rejected)"
