#!/usr/bin/env bash
# Installs directly from a built repository checkout (./build.sh must have run).
set -euo pipefail
cd "$(dirname "$0")"

if [[ ! -f build/libVkLayer_bng_fsr4.so || ! -f build/amd_fidelityfx_upscaler_vk.so ]]; then
    echo "error: build artifacts missing in build/. Run ./build.sh first." >&2
    exit 1
fi

stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT

install -m 0755 build/libVkLayer_bng_fsr4.so "$stage/libVkLayer_bng_fsr4.so"
install -m 0755 build/amd_fidelityfx_upscaler_vk.so "$stage/amd_fidelityfx_upscaler_vk.so"
install -m 0644 packaging/VkLayer_bng_fsr4.json.in "$stage/VkLayer_bng_fsr4.json.in"
install -m 0755 packaging/install.sh "$stage/install.sh"
install -m 0755 packaging/uninstall.sh "$stage/uninstall.sh"

python3 - "$stage/bng_fsr4_rdna4.zip" <<'PY'
import os, sys, zipfile
src_root = os.path.abspath("game-mod/bng_fsr4_rdna4")
with zipfile.ZipFile(sys.argv[1], "w", compression=zipfile.ZIP_DEFLATED) as zf:
    for root, _, files in sorted(os.walk(src_root)):
        for fn in sorted(files):
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, src_root)
            zf.write(full, rel)
PY

exec "$stage/install.sh" "$@"
