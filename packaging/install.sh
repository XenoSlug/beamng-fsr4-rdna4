#!/usr/bin/env bash
# Installs BeamNG FSR 4.1.2 FP8 (RDNA 4) for the current user.
# Nothing changes for any program until BeamNG is launched with BNG_FSR4=1.
set -euo pipefail
cd "$(dirname "$0")"

usage() {
    echo "usage: ./install.sh [--no-menu-mod]"
    echo "  --no-menu-mod  do not copy bng_fsr4_rdna4.zip into BeamNG's mods folder"
}

menu=1
for arg in "$@"; do
    case "$arg" in
        --no-menu-mod) menu=0 ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; exit 2 ;;
    esac
done

data=${XDG_DATA_HOME:-$HOME/.local/share}
dest=$data/bng-fsr4
manifests=$data/vulkan/implicit_layer.d
userfolder=${BNG_FSR4_USERFOLDER:-$data/BeamNG/BeamNG.drive/current}

if [[ -f SHA256SUMS ]]; then
    if ! sha256sum --quiet -c SHA256SUMS; then
        echo "error: SHA256SUMS verification failed; package may be damaged." >&2
        exit 1
    fi
fi

mkdir -p "$dest" "$manifests"

shopt -s nullglob
for stale_manifest in "$manifests"/bng_fsr4*.json "$manifests"/VkLayer_bng_fsr4*.json; do
    [[ "$(basename "$stale_manifest")" == "VkLayer_bng_fsr4.json" ]] && continue
    echo "Warning: removing conflicting upstream implicit layer manifest: $stale_manifest" >&2
    rm -f "$stale_manifest"
done
shopt -u nullglob

if [[ -f "$userfolder/mods/bng_fsr4_linux.zip" ]]; then
    echo "Warning: removing conflicting upstream menu mod: $userfolder/mods/bng_fsr4_linux.zip" >&2
    rm -f "$userfolder/mods/bng_fsr4_linux.zip"
fi

# Replace installed libraries atomically via new inodes so active processes stay uncorrupted during upgrades.
atomic_install() {
    local mode="$1" src="$2" dst="$3"
    local tmp
    tmp=$(mktemp "${dst}.XXXXXX")
    install -m "$mode" "$src" "$tmp"
    mv -f "$tmp" "$dst"
}

atomic_install 0755 libVkLayer_bng_fsr4.so "$dest/libVkLayer_bng_fsr4.so"
atomic_install 0755 amd_fidelityfx_upscaler_vk.so "$dest/amd_fidelityfx_upscaler_vk.so"
atomic_install 0755 uninstall.sh "$dest/uninstall.sh"
sed "s|@LIBRARY@|$dest/libVkLayer_bng_fsr4.so|" VkLayer_bng_fsr4.json.in > "$manifests/VkLayer_bng_fsr4.json.tmp"
mv -f "$manifests/VkLayer_bng_fsr4.json.tmp" "$manifests/VkLayer_bng_fsr4.json"

echo "Installed Vulkan layer & FP8 backend: $dest"
echo "Installed implicit layer manifest:    $manifests/VkLayer_bng_fsr4.json"

if [[ $menu == 1 ]]; then
    if [[ -d "$userfolder/mods" ]]; then
        install -m 0644 bng_fsr4_rdna4.zip "$userfolder/mods/bng_fsr4_rdna4.zip"
        echo "Installed menu label mod:             $userfolder/mods/bng_fsr4_rdna4.zip"
    else
        echo "BeamNG user folder not found ($userfolder); skipped menu label mod."
        echo "Copy bng_fsr4_rdna4.zip into your BeamNG mods folder manually or set BNG_FSR4_USERFOLDER."
    fi
fi

cat <<'MSG'

Next steps:
  1. Steam -> BeamNG.drive -> Properties -> Launch Options:  BNG_FSR4=1 %command%
  2. In-game: Options -> Graphics -> Anti-aliasing: "FSR 3 (custom)"
     (displays as "FSR 4.1.2 FP8 (Linux)" only when FP8 is active).
  3. Inspect ~/.cache/bng-fsr4/events.log for "FP8 active" and "frames replaced ... hard 0".

To uninstall: ~/.local/share/bng-fsr4/uninstall.sh
MSG
