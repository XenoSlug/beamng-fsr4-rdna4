// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>
#include <string>

namespace bng_fsr4 {

struct RuntimeConfig {
    bool enabled = false;        // BNG_FSR4=1 and not disabled
    bool inert = true;           // true when disabled or non-BeamNG process
    bool skip_fsr3 = true;       // false when BNG_FSR4_KEEP_FSR3=1
    std::string cache_dir;       // ~/.cache/bng-fsr4 (or $XDG_CACHE_HOME/bng-fsr4)
    std::string user_folder;     // BeamNG user folder (for optional Lua mirror status)
    std::string backend_so_path; // path to amd_fidelityfx_upscaler_vk.so
};

enum class SharpMode { Follow, Fixed, Off };

struct SharpConfig {
    SharpMode mode = SharpMode::Follow;
    float initial_value = -1.0f; // < 0 means disabled or waiting for cbRCAS
};

inline constexpr uint32_t kMaxOutputWidth = 7680;
inline constexpr uint32_t kMaxOutputHeight = 4320;

/// Returns true when `(w, h)` is non-zero and within AMD's 8K output ceiling.
bool IsSupportedOutputSize(uint32_t w, uint32_t h);

/// Tracks the last `(renderW, renderH, outputW, outputH)` tuple that failed
/// context creation so the layer stays in fail-open without retrying every frame
/// until dimensions actually change.
struct FailedContextDims {
    bool failed = false;
    uint32_t rw = 0;
    uint32_t rh = 0;
    uint32_t ow = 0;
    uint32_t oh = 0;

    bool Matches(uint32_t render_w, uint32_t render_h, uint32_t output_w, uint32_t output_h) const;
    void Record(uint32_t render_w, uint32_t render_h, uint32_t output_w, uint32_t output_h);
    void Clear();
};

/// Resolves runtime configuration from environment, executable name, and
/// shared object location.
RuntimeConfig LoadRuntimeConfig(const char* exe_path, void* symbol_in_layer);

/// Reads BNG_FSR4_NO_SHARPEN / BNG_FSR4_SHARPNESS.
SharpConfig LoadSharpConfig();

/// Ensures `dir` (and parents) exist (best effort).
void EnsureDirRecursive(const std::string& dir);

/// Writes the live status JSON atomically to `<cache_dir>/status.json` and,
/// when `user_folder` exists, mirrors it to `<user_folder>/temp/bng_fsr4/status.json`.
void WriteLiveStatusFiles(
    const RuntimeConfig& cfg,
    bool fp8_active,
    uint64_t replaced,
    uint64_t failopen,
    uint64_t hard,
    const std::string& reason);

} // namespace bng_fsr4
