#!/usr/bin/env bash
# Creates a versioned release tarball in dist/ containing the compiled layer,
# FP8 backend, implicit layer manifest, installer/uninstaller, Lua menu mod,
# docs, licenses/notices, complete source (GPL compliance), and SHA256SUMS.
set -euo pipefail
cd "$(dirname "$0")"

version=${1:-$(cat VERSION)}
name="beamng-fsr4-rdna4-${version}"
out="dist/${name}"

if [[ ! -f build/libVkLayer_bng_fsr4.so || ! -f build/amd_fidelityfx_upscaler_vk.so ]]; then
    ./build.sh >/dev/null
fi

rm -rf "$out" "dist/${name}.tar.gz"
mkdir -p "$out/assets" "$out/docs" "$out/notices/fsr4up-vk" "$out/notices/amd-fidelityfx-api" \
         "$out/source/layer" "$out/source/packaging" "$out/source/third_party"

install -m 0755 build/libVkLayer_bng_fsr4.so "$out/libVkLayer_bng_fsr4.so"
install -m 0755 build/amd_fidelityfx_upscaler_vk.so "$out/amd_fidelityfx_upscaler_vk.so"
install -m 0644 packaging/VkLayer_bng_fsr4.json.in "$out/VkLayer_bng_fsr4.json.in"
install -m 0755 packaging/install.sh "$out/install.sh"
install -m 0755 packaging/uninstall.sh "$out/uninstall.sh"

python3 - "$out/bng_fsr4_rdna4.zip" <<'PY'
import os, sys, zipfile
src_root = os.path.abspath("game-mod/bng_fsr4_rdna4")
with zipfile.ZipFile(sys.argv[1], "w", compression=zipfile.ZIP_DEFLATED) as zf:
    for root, _, files in sorted(os.walk(src_root)):
        for fn in sorted(files):
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, src_root)
            zi = zipfile.ZipInfo(rel, (2026, 1, 1, 0, 0, 0))
            zi.external_attr = 0o644 << 16
            with open(full, "rb") as f:
                zf.writestr(zi, f.read(), compress_type=zipfile.ZIP_DEFLATED)
PY

cp README.md LICENSE VERSION "$out/"
cp assets/banner.svg assets/architecture.svg "$out/assets/"
cp docs/*.md "$out/docs/"
cp third_party/fsr4up-vk/LICENSE third_party/fsr4up-vk/THIRD_PARTY_NOTICES.md "$out/notices/fsr4up-vk/"
cp third_party/amd-fidelityfx-api/LICENSE.md "$out/notices/amd-fidelityfx-api/"
if [[ -f third_party/amd-fidelityfx-api/AMD-SDK-LICENSE.md ]]; then
    cp third_party/amd-fidelityfx-api/AMD-SDK-LICENSE.md "$out/notices/amd-fidelityfx-api/"
fi

# Complete corresponding source code for GPL-2.0-or-later compliance (no DLL or build outputs).
cp layer/*.cpp layer/*.hpp "$out/source/layer/"
cp packaging/* "$out/source/packaging/"
cp -R game-mod "$out/source/game-mod"
cp -R third_party/amd-fidelityfx-api "$out/source/third_party/amd-fidelityfx-api"
cp -R third_party/fsr4up-vk "$out/source/third_party/fsr4up-vk"
rm -rf "$out/source/third_party/fsr4up-vk/tools/__pycache__"
install -m 0755 build.sh "$out/source/build.sh"
install -m 0755 install.sh "$out/source/install.sh"

python3 - "$out" "dist/${name}.tar.gz" <<'PY'
import hashlib, os, sys, tarfile

out_dir = sys.argv[1]
tar_path = sys.argv[2]
root_name = os.path.basename(out_dir)

files = []
for base, _, names in os.walk(out_dir):
    for fn in names:
        if fn == "SHA256SUMS":
            continue
        full = os.path.join(base, fn)
        rel = os.path.relpath(full, out_dir).replace(os.sep, "/")
        files.append((rel, full))
files.sort()

sums_path = os.path.join(out_dir, "SHA256SUMS")
with open(sums_path, "w", newline="\n") as sf:
    for rel, full in files:
        h = hashlib.sha256()
        with open(full, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        sf.write(f"{h.hexdigest()}  {rel}\n")

all_entries = []
for base, _, names in os.walk(out_dir):
    for fn in names:
        full = os.path.join(base, fn)
        rel = os.path.relpath(full, out_dir).replace(os.sep, "/")
        all_entries.append((f"{root_name}/{rel}", full))
all_entries.sort()

with tarfile.open(tar_path, "w:gz") as tf:
    for arcname, full in all_entries:
        ti = tf.gettarinfo(full, arcname=arcname)
        ti.uid = 0
        ti.gid = 0
        ti.uname = "root"
        ti.gname = "root"
        ti.mtime = 1767225600
        with open(full, "rb") as f:
            tf.addfile(ti, f)
PY

cp "dist/${name}.tar.gz" dist/beamng-fsr4-rdna4.tar.gz
echo "dist/${name}.tar.gz"
