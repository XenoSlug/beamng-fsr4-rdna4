#!/usr/bin/env bash
# Validates game-mod/bng_fsr4_rdna4 source and built bng_fsr4_rdna4.zip packaging:
# - Ensures literal 'FSR 4.1.2 FP8 (Linux)' label (no ui.* key prefix)
# - Ensures no unresolved ui.options.graphics.antialiasMode.bngFsr4Rdna4 strings or locales/
# - Verifies zip structure matches BeamNG mod mount layout (lua/ and scripts/ at root)
set -euo pipefail
cd "$(dirname "$0")/.."

zip_path="${1:-}"
tmp_dir=""
if [ -z "$zip_path" ]; then
    tmp_dir=$(mktemp -d)
    trap 'rm -rf "$tmp_dir"' EXIT
    zip_path="$tmp_dir/bng_fsr4_rdna4.zip"
    python3 - "$zip_path" <<'PY'
import os, sys, zipfile
src_root = os.path.abspath("game-mod/bng_fsr4_rdna4")
with zipfile.ZipFile(sys.argv[1], "w", compression=zipfile.ZIP_DEFLATED) as zf:
    for root, _, files in sorted(os.walk(src_root)):
        for fn in sorted(files):
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, src_root).replace(os.sep, "/")
            zf.write(full, rel)
PY
fi

[ -f "$zip_path" ] || { echo "missing mod zip: $zip_path" >&2; exit 1; }

python3 - "$zip_path" <<'PY'
import pathlib, sys, zipfile

# 1. Verify source directory has no lingering translation key files or ui.bngFsr4Rdna4 references.
mod_root = pathlib.Path("game-mod/bng_fsr4_rdna4")
assert not (mod_root / "locales").exists(), "locales/ must be absent to avoid untranslated ui.* key leaks"
for src in mod_root.rglob("*"):
    if src.is_file():
        txt = src.read_text()
        assert "ui.options.graphics.antialiasMode.bngFsr4Rdna4" not in txt, f"found stale ui key in {src}"

# 2. Verify built zip contents and literal display label logic.
with zipfile.ZipFile(sys.argv[1], "r") as zf:
    bad = zf.testzip()
    assert bad is None, f"corrupt zip member: {bad}"
    names = zf.namelist()
    required_lua = "lua/ge/extensions/bngFsr4Rdna4/menuLabel.lua"
    required_mod = "scripts/bng_fsr4_rdna4/modScript.lua"
    assert required_lua in names, f"missing {required_lua} in {names}"
    assert required_mod in names, f"missing {required_mod} in {names}"
    for name in names:
        assert "\\" not in name and not name.startswith("/"), f"bad zip path: {name}"
        assert not name.startswith("locales/"), f"unexpected locale file in zip: {name}"
        assert zf.getinfo(name).file_size > 0, f"empty zip member: {name}"

    lua_src = zf.read(required_lua).decode("utf-8")
    mod_src = zf.read(required_mod).decode("utf-8")

assert "ui.options.graphics.antialiasMode.bngFsr4Rdna4" not in lua_src
assert "local fp8Label = 'FSR 4.1.2 FP8 (Linux)'" in lua_src
assert "if value == customKey then modes.values[i] = fp8Label end" in lua_src
assert "status.ok ~= true or status.status ~= 'fp8'" in lua_src
assert "bngFsr4Rdna4_menuLabel" in mod_src
print(f"Menu mod ZIP validation ({sys.argv[1]}): PASS")
PY
