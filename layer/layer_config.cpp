// SPDX-License-Identifier: GPL-2.0-or-later
#include "layer_config.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>

namespace bng_fsr4 {

namespace {

bool EnvTruthy(const char* name) {
    const char* v = std::getenv(name);
    return v && *v && std::strcmp(v, "0") != 0;
}

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char ch : s) {
        if (ch == '"' || ch == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(ch));
        } else if (ch == '\n' || ch == '\r') {
            out.push_back(' ');
        } else if (ch >= 0x20) {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

bool WriteAtomicFile(const std::string& path, const std::string& content) {
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) return false;
    const size_t written = std::fwrite(content.data(), 1, content.size(), f);
    const int rc = std::fclose(f);
    if (written != content.size() || rc != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

} // namespace

void EnsureDirRecursive(const std::string& dir) {
    if (dir.empty()) return;
    std::string cur;
    if (dir.front() == '/') cur.push_back('/');
    size_t i = dir.front() == '/' ? 1 : 0;
    while (i <= dir.size()) {
        const size_t slash = dir.find('/', i);
        const std::string part = (slash == std::string::npos) ? dir.substr(i) : dir.substr(i, slash - i);
        if (!part.empty()) {
            if (!cur.empty() && cur.back() != '/') cur.push_back('/');
            cur += part;
            mkdir(cur.c_str(), 0755);
        }
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
}

RuntimeConfig LoadRuntimeConfig(const char* exe_path, void* symbol_in_layer) {
    RuntimeConfig cfg;
    const bool want = EnvTruthy("BNG_FSR4") && !EnvTruthy("BNG_FSR4_DISABLE");
    if (!want) return cfg;
    cfg.enabled = true;

    const bool allow_any = EnvTruthy("BNG_FSR4_ALLOW_ANY_EXE");
    if (!allow_any && (!exe_path || std::strstr(exe_path, "BeamNG.drive") == nullptr)) {
        cfg.inert = true;
        return cfg;
    }
    cfg.inert = false;
    cfg.skip_fsr3 = !EnvTruthy("BNG_FSR4_KEEP_FSR3");

    const char* xdg_cache = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    const std::string cache_root = (xdg_cache && *xdg_cache)
                                       ? std::string(xdg_cache)
                                       : std::string(home && *home ? home : "/tmp") + "/.cache";
    cfg.cache_dir = cache_root + "/bng-fsr4";

    if (const char* uf = std::getenv("BNG_FSR4_USERFOLDER"); uf && *uf) {
        cfg.user_folder = uf;
    } else {
        const char* xdg_data = std::getenv("XDG_DATA_HOME");
        const std::string data_root = (xdg_data && *xdg_data)
                                          ? std::string(xdg_data)
                                          : std::string(home && *home ? home : "") + "/.local/share";
        if (!data_root.empty()) {
            cfg.user_folder = data_root + "/BeamNG/BeamNG.drive/current";
        }
    }

    if (const char* override_so = std::getenv("BNG_FSR4_BACKEND_PATH"); override_so && *override_so) {
        cfg.backend_so_path = override_so;
    } else {
        Dl_info info{};
        if (symbol_in_layer && dladdr(symbol_in_layer, &info) && info.dli_fname) {
            std::string path = info.dli_fname;
            const size_t slash = path.find_last_of('/');
            const std::string dir = (slash == std::string::npos) ? "." : path.substr(0, slash);
            cfg.backend_so_path = dir + "/amd_fidelityfx_upscaler_vk.so";
        } else {
            cfg.backend_so_path = "amd_fidelityfx_upscaler_vk.so";
        }
    }
    return cfg;
}

SharpConfig LoadSharpConfig() {
    SharpConfig sc;
    if (EnvTruthy("BNG_FSR4_NO_SHARPEN")) {
        sc.mode = SharpMode::Off;
        sc.initial_value = -1.0f;
    } else if (const char* sv = std::getenv("BNG_FSR4_SHARPNESS"); sv && *sv) {
        sc.mode = SharpMode::Fixed;
        sc.initial_value = std::clamp(static_cast<float>(std::atof(sv)), 0.0f, 1.0f);
    }
    return sc;
}

bool IsSupportedOutputSize(uint32_t w, uint32_t h) {
    return w > 0 && h > 0 && w <= kMaxOutputWidth && h <= kMaxOutputHeight;
}

bool FailedContextDims::Matches(uint32_t render_w, uint32_t render_h, uint32_t output_w, uint32_t output_h) const {
    return failed && rw == render_w && rh == render_h && ow == output_w && oh == output_h;
}

void FailedContextDims::Record(uint32_t render_w, uint32_t render_h, uint32_t output_w, uint32_t output_h) {
    failed = true;
    rw = render_w;
    rh = render_h;
    ow = output_w;
    oh = output_h;
}

void FailedContextDims::Clear() {
    failed = false;
    rw = 0;
    rh = 0;
    ow = 0;
    oh = 0;
}

void WriteLiveStatusFiles(
    const RuntimeConfig& cfg,
    bool fp8_active,
    uint64_t replaced,
    uint64_t failopen,
    uint64_t hard,
    const std::string& reason) {
    if (cfg.inert) return;
    char buf[1024];
    const std::string esc = JsonEscape(reason);
    std::snprintf(
        buf, sizeof(buf),
        "{\"layer\":\"bng-fsr4-rdna4\",\"time\":%lld,\"status\":\"%s\",\"ok\":%s,"
        "\"replaced\":%llu,\"failopen\":%llu,\"hard\":%llu,\"reason\":\"%s\"}\n",
        static_cast<long long>(std::time(nullptr)),
        fp8_active ? "fp8" : "passthrough",
        fp8_active ? "true" : "false",
        static_cast<unsigned long long>(replaced),
        static_cast<unsigned long long>(failopen),
        static_cast<unsigned long long>(hard),
        esc.c_str());
    const std::string payload(buf);

    if (!cfg.cache_dir.empty()) {
        EnsureDirRecursive(cfg.cache_dir);
        WriteAtomicFile(cfg.cache_dir + "/status.json", payload);
    }
    if (!cfg.user_folder.empty()) {
        struct stat st{};
        if (stat(cfg.user_folder.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            const std::string mod_temp = cfg.user_folder + "/temp/bng_fsr4";
            EnsureDirRecursive(mod_temp);
            WriteAtomicFile(mod_temp + "/status.json", payload);
        }
    }
}

} // namespace bng_fsr4
