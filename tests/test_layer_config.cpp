// SPDX-License-Identifier: GPL-2.0-or-later
#include "../layer/layer_config.hpp"

#include <cassert>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {

std::string ReadFileStr(const std::string& path) {
    std::ifstream ifs(path);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

} // namespace

int main() {
    char tmp_tmpl[] = "/tmp/bng_fsr4_cfg_XXXXXX";
    char* tmp_root = mkdtemp(tmp_tmpl);
    assert(tmp_root != nullptr);
    const std::string root(tmp_root);
    const std::string xdg_cache = root + "/cache";
    const std::string user_dir = root + "/beamng_user";
    mkdir(user_dir.c_str(), 0755);

    setenv("XDG_CACHE_HOME", xdg_cache.c_str(), 1);
    setenv("BNG_FSR4_USERFOLDER", user_dir.c_str(), 1);
    unsetenv("BNG_FSR4");
    unsetenv("BNG_FSR4_DISABLE");
    unsetenv("BNG_FSR4_ALLOW_ANY_EXE");

    // 1. Disabled without BNG_FSR4=1
    {
        const auto cfg = bng_fsr4::LoadRuntimeConfig("/games/BeamNG/BinLinux/BeamNG.drive.x64", nullptr);
        assert(!cfg.enabled && cfg.inert);
    }

    // 2. Inert in non-BeamNG process even when BNG_FSR4=1
    setenv("BNG_FSR4", "1", 1);
    {
        const auto cfg = bng_fsr4::LoadRuntimeConfig("/usr/bin/vulkaninfo", nullptr);
        assert(cfg.enabled && cfg.inert);
    }

    // 3. Active in BeamNG.drive and writes status files cleanly
    {
        const auto cfg = bng_fsr4::LoadRuntimeConfig("/games/BeamNG/BinLinux/BeamNG.drive.x64",
                                                    reinterpret_cast<void*>(&main));
        assert(cfg.enabled && !cfg.inert);
        assert(cfg.cache_dir == xdg_cache + "/bng-fsr4");

        bng_fsr4::WriteLiveStatusFiles(cfg, true, 42, 3, 0, "FP8 active");
        const std::string cache_json = ReadFileStr(cfg.cache_dir + "/status.json");
        const std::string vfs_json = ReadFileStr(user_dir + "/temp/bng_fsr4/status.json");
        assert(cache_json.find("\"status\":\"fp8\"") != std::string::npos);
        assert(cache_json.find("\"ok\":true") != std::string::npos);
        assert(cache_json.find("\"replaced\":42") != std::string::npos);
        assert(cache_json == vfs_json);

        bng_fsr4::WriteLiveStatusFiles(cfg, false, 42, 4, 0, "missing shaderFloat8");
        const std::string pass_json = ReadFileStr(cfg.cache_dir + "/status.json");
        assert(pass_json.find("\"status\":\"passthrough\"") != std::string::npos);
        assert(pass_json.find("\"ok\":false") != std::string::npos);
    }

    // 4. BNG_FSR4_DISABLE=1 disables layer
    setenv("BNG_FSR4_DISABLE", "1", 1);
    {
        const auto cfg = bng_fsr4::LoadRuntimeConfig("/games/BeamNG/BinLinux/BeamNG.drive.x64", nullptr);
        assert(!cfg.enabled && cfg.inert);
    }
    unsetenv("BNG_FSR4_DISABLE");

    // 5. Sharpness config
    unsetenv("BNG_FSR4_NO_SHARPEN");
    unsetenv("BNG_FSR4_SHARPNESS");
    assert(bng_fsr4::LoadSharpConfig().mode == bng_fsr4::SharpMode::Follow);
    setenv("BNG_FSR4_SHARPNESS", "0.65", 1);
    {
        const auto sc = bng_fsr4::LoadSharpConfig();
        assert(sc.mode == bng_fsr4::SharpMode::Fixed);
        assert(sc.initial_value > 0.64f && sc.initial_value < 0.66f);
    }
    setenv("BNG_FSR4_NO_SHARPEN", "1", 1);
    assert(bng_fsr4::LoadSharpConfig().mode == bng_fsr4::SharpMode::Off);

    std::cout << "test_layer_config: ALL TESTS PASSED\n";
    return 0;
}
