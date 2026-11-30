#!/usr/bin/env bash
# Removes BeamNG FSR 4.1.2 FP8 for Linux for the current user.
set -euo pipefail

data=${XDG_DATA_HOME:-$HOME/.local/share}
cache=${XDG_CACHE_HOME:-$HOME/.cache}
userfolder=${BNG_FSR4_USERFOLDER:-$data/BeamNG/BeamNG.drive/current}

rm -f "$data/vulkan/implicit_layer.d/VkLayer_bng_fsr4.json"
rm -f "$userfolder/mods/bng_fsr4_rdna4.zip"
rm -rf "$userfolder/temp/bng_fsr4"
rm -rf "$data/bng-fsr4"
rm -f "$cache/bng-fsr4/status.json"

echo "Removed BeamNG FSR 4.1.2 FP8. Remember to remove BNG_FSR4=1 from BeamNG launch options."
