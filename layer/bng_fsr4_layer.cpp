// SPDX-License-Identifier: GPL-2.0-or-later
// Vulkan implicit layer for native Linux BeamNG.drive (RDNA 4 FP8-only).
// Intercepts BeamNG's "FSR 3 (custom)" (fsrCustom) upscale chain, delegates the
// upscale to fsr4up-vk's FP8-only amd_fidelityfx_upscaler_vk.so via AMD's ffx*
// API using next-layer Vulkan dispatch pointers, and falls back directly to
// native FSR 3 on any unsupported GPU/driver or initialization error.

#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#ifndef __declspec
#define __declspec(x)
#endif
#include "ffx/api/include/ffx_api.h"
#include "ffx/api/include/ffx_api_types.h"
#include "ffx/api/include/vk/ffx_api_vk.h"
#include "ffx/upscalers/include/ffx_upscale.h"
#include "ffx_api_vk_next.h"

#include "device_patch.hpp"
#include "layer_config.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <type_traits>
#include <unistd.h>
#include <vector>

namespace {

template <typename T>
inline T VkStruct(VkStructureType st, void* next = nullptr) {
    T v{};
    v.sType = st;
    v.pNext = next;
    return v;
}

constexpr uint64_t kFsr4VersionId = 0xf5a5ca1e01001002ull;
constexpr int kRbSlots = 16;
constexpr int kRbBytes = 256;
constexpr int kRcasBytes = 16;
constexpr int kHandbackFrames = 32;

// ---- runtime configuration & logging -------------------------------------------------------------
bng_fsr4::RuntimeConfig g_cfg;
std::mutex g_mutex;
FILE* g_events = nullptr;
std::atomic<uint64_t> g_frame{0};

void Ev(const char* fmt, ...) {
    std::lock_guard<std::mutex> l(g_mutex);
    if (!g_events) return;
    va_list a;
    va_start(a, fmt);
    std::vfprintf(g_events, fmt, a);
    va_end(a);
    std::fputc('\n', g_events);
    std::fflush(g_events);
}

void FfxMessageCallback(uint32_t type, const wchar_t* message) {
    if (!message) return;
    char buf[512];
    size_t i = 0;
    for (; message[i] && i + 1 < sizeof(buf); ++i) {
        buf[i] = static_cast<char>(message[i] & 0x7f);
    }
    buf[i] = '\0';
    Ev("FSR4 backend [%s]: %s", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warn", buf);
}

// ---- fsr4up-vk dynamic backend loader ------------------------------------------------------------
struct FfxBackend {
    void* lib = nullptr;
    PfnFfxCreateContext create = nullptr;
    PfnFfxDestroyContext destroy = nullptr;
    PfnFfxConfigure configure = nullptr;
    PfnFfxQuery query = nullptr;
    PfnFfxDispatch dispatch = nullptr;

    bool Load(const std::string& path, std::string& err) {
        if (lib) return true;
        void* h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!h) {
            const char* e = dlerror();
            err = std::string("dlopen(") + path + ") failed: " + (e ? e : "unknown error");
            return false;
        }
        auto load_sym = [&](auto& dst, const char* sym) -> bool {
            dst = reinterpret_cast<std::decay_t<decltype(dst)>>(dlsym(h, sym));
            if (!dst) {
                err = std::string("missing symbol ") + sym + " in " + path;
                return false;
            }
            return true;
        };
        if (!load_sym(create, "ffxCreateContext") ||
            !load_sym(destroy, "ffxDestroyContext") ||
            !load_sym(configure, "ffxConfigure") ||
            !load_sym(query, "ffxQuery") ||
            !load_sym(dispatch, "ffxDispatch")) {
            dlclose(h);
            return false;
        }
        lib = h;
        return true;
    }

    bool VerifyFp8Provider(
        VkInstance inst,
        PFN_vkGetInstanceProcAddr next_gipa,
        VkPhysicalDevice pd,
        VkDevice dev,
        PFN_vkGetDeviceProcAddr next_gdpa,
        std::string& err) const {
        if (!query) {
            err = "backend not loaded";
            return false;
        }
        VkDeviceContext dc{dev, pd, next_gdpa};
        ffxBackendVKInstanceProcDesc proc_ext{};
        proc_ext.header.type = FFX_API_DESC_TYPE_BACKEND_VK_INSTANCE_PROC;
        proc_ext.header.pNext = nullptr;
        proc_ext.instance = inst;
        proc_ext.vkInstanceProcAddr = next_gipa;

        uint64_t count = 1;
        uint64_t ids[1] = {};
        const char* names[1] = {};
        ffxQueryDescGetVersions qv{};
        qv.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        qv.header.pNext = &proc_ext.header;
        qv.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        qv.device = &dc;
        qv.outputCount = &count;
        qv.versionIds = ids;
        qv.versionNames = names;

        const ffxReturnCode_t rc = query(nullptr, &qv.header);
        if (rc != FFX_API_RETURN_OK || count == 0 || ids[0] != kFsr4VersionId) {
            err = "ffxQuery(GET_VERSIONS) returned rc=" + std::to_string(rc) +
                  " count=" + std::to_string(count);
            return false;
        }
        return true;
    }

    void Unload() {
        if (lib) {
            dlclose(lib);
            lib = nullptr;
        }
        create = nullptr;
        destroy = nullptr;
        configure = nullptr;
        query = nullptr;
        dispatch = nullptr;
    }
} g_ffx;

// ---- tracked BeamNG Vulkan objects ---------------------------------------------------------------
struct ImageInfo {
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    uint32_t w = 0, h = 0, d = 0, layers = 0, mips = 0;
    VkImageUsageFlags usage = 0;
};
struct ViewInfo {
    uint64_t image = 0;
    VkFormat fmt = VK_FORMAT_UNDEFINED;
};
enum : uint32_t { kPfUpscale = 1, kPfPrepare = 2, kPfAccumulate = 4, kPfRcas = 8, kPfSkippable = 16 };
struct PipeInfo {
    bool compute = false;
    uint64_t module = 0;
    uint64_t layout = 0;
    uint64_t module_hash = 0;
    uint32_t flags = 0;
};
struct CbInfo {
    uint64_t compute_pipe = 0;
    uint64_t set0 = 0;
};
struct Desc {
    int type = 0;
    uint64_t view_or_buf = 0;
    uint64_t sampler = 0;
    uint64_t off = 0, range = 0;
    int layout = 0;
};

uint32_t ClassifyModule(const std::string& mn) {
    uint32_t f = 0;
    if (mn.find("/postFx/upscale/") != std::string::npos) f |= kPfUpscale;
    if (mn.find("fsr3PrepareInputs.cs.hlsl") != std::string::npos) f |= kPfPrepare;
    if (mn.find("fsr3Accumulate.cs.hlsl") != std::string::npos) f |= kPfAccumulate;
    if (mn.find("fsr3Rcas.cs.hlsl") != std::string::npos) f |= kPfRcas;
    if (mn.find("/upscale/fsr3/") != std::string::npos && !(f & kPfRcas) &&
        mn.find("fsr3DebugView.cs.hlsl") == std::string::npos) {
        f |= kPfSkippable;
    }
    if (mn.find("/upscale/dynamicDisocclusion.cs.hlsl") != std::string::npos) f |= kPfSkippable;
    return f;
}

uint64_t Fnv(const void* p, size_t n) {
    const auto* b = static_cast<const uint8_t*>(p);
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}

std::map<uint64_t, std::map<uint64_t, Desc>> g_dsets;
std::map<uint64_t, std::string> g_modname;
std::map<uint64_t, ImageInfo> g_images;
std::map<uint64_t, ViewInfo> g_views;
std::map<uint64_t, PipeInfo> g_pipes;
std::map<uint64_t, uint64_t> g_module_hash;
std::map<uint64_t, CbInfo> g_cbs;

// ---- dispatch tables -----------------------------------------------------------------------------
#define DEV_FUNCS(X)                                                                                        \
    X(GetDeviceProcAddr) X(DestroyDevice) X(CreateShaderModule) X(DestroyShaderModule)                      \
    X(CreateComputePipelines) X(DestroyPipeline) X(CreateImage) X(DestroyImage)                             \
    X(CreateImageView) X(DestroyImageView) X(SetDebugUtilsObjectNameEXT) X(BeginCommandBuffer)              \
    X(CmdBindPipeline) X(CmdBindDescriptorSets) X(UpdateDescriptorSets) X(CreateBuffer) X(DestroyBuffer)    \
    X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) X(MapMemory)         \
    X(CmdCopyBuffer) X(CmdPipelineBarrier) X(CmdDispatch) X(QueuePresentKHR) X(DeviceWaitIdle)

struct Dev {
#define X(n) PFN_vk##n n = nullptr;
    DEV_FUNCS(X)
#undef X
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    bool fp8_device = false;
};
struct Inst {
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    PFN_vkDestroyInstance destroy = nullptr;
};

std::map<void*, Dev*> g_devs;
std::map<void*, Inst*> g_insts;
std::atomic<uint32_t> g_devs_gen{0};

VkDevice g_device = VK_NULL_HANDLE;
VkPhysicalDevice g_pd = VK_NULL_HANDLE;
VkInstance g_instance = VK_NULL_HANDLE;
PFN_vkGetInstanceProcAddr g_gipa = nullptr;

void* Key(void* h) { return *reinterpret_cast<void**>(h); }

Dev* D(void* h) {
    thread_local void* cached_key = nullptr;
    thread_local Dev* cached = nullptr;
    thread_local uint32_t cached_gen = ~0u;
    void* key = Key(h);
    const uint32_t gen = g_devs_gen.load(std::memory_order_acquire);
    if (key == cached_key && gen == cached_gen) return cached;
    std::lock_guard<std::mutex> l(g_mutex);
    auto it = g_devs.find(key);
    Dev* dev = (it == g_devs.end()) ? nullptr : it->second;
    if (dev) {
        cached_key = key;
        cached = dev;
        cached_gen = gen;
    }
    return dev;
}

// ---- host readback buffers (cbFSR3Upscaler & cbRCAS) ---------------------------------------------
struct HostReadbackBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* ptr = nullptr;
};

bool MakeHostReadback(Dev* dev, VkDeviceSize size, HostReadbackBuffer& out) {
    if (!dev || !dev->gipa) return false;
    auto gpdmp = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        dev->gipa(g_instance, "vkGetPhysicalDeviceMemoryProperties"));
    if (!gpdmp) return false;

    auto bi = VkStruct<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (dev->CreateBuffer(g_device, &bi, nullptr, &out.buffer) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    dev->GetBufferMemoryRequirements(g_device, out.buffer, &req);
    VkPhysicalDeviceMemoryProperties mp{};
    gpdmp(g_pd, &mp);
    uint32_t ti = UINT32_MAX;
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((req.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) {
            ti = i;
            break;
        }
    }
    if (ti == UINT32_MAX) {
        dev->DestroyBuffer(g_device, out.buffer, nullptr);
        out.buffer = VK_NULL_HANDLE;
        return false;
    }

    auto ai = VkStruct<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = ti;
    if (dev->AllocateMemory(g_device, &ai, nullptr, &out.memory) != VK_SUCCESS ||
        dev->BindBufferMemory(g_device, out.buffer, out.memory, 0) != VK_SUCCESS) {
        if (out.memory) dev->FreeMemory(g_device, out.memory, nullptr);
        dev->DestroyBuffer(g_device, out.buffer, nullptr);
        out = {};
        return false;
    }
    void* p = nullptr;
    if (dev->MapMemory(g_device, out.memory, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) {
        dev->FreeMemory(g_device, out.memory, nullptr);
        dev->DestroyBuffer(g_device, out.buffer, nullptr);
        out = {};
        return false;
    }
    std::memset(p, 0xEE, static_cast<size_t>(size));
    out.ptr = static_cast<uint8_t*>(p);
    return true;
}

void DestroyHostReadback(Dev* dev, HostReadbackBuffer& rb) {
    if (!dev || !g_device) return;
    if (rb.buffer) dev->DestroyBuffer(g_device, rb.buffer, nullptr);
    if (rb.memory) dev->FreeMemory(g_device, rb.memory, nullptr);
    rb = {};
}

// ---- FSR 4 FP8 runtime state ---------------------------------------------------------------------
struct Fsr4In {
    VkImage ci = VK_NULL_HANDLE, di = VK_NULL_HANDLE, mi = VK_NULL_HANDLE;
    ImageInfo cinf{}, dinf{}, minf{};
    int cl = 0, dl = 0, ml = 0;
    bool ok = false;
};

struct Fsr4State {
    ffxContext ctx = nullptr;
    bool fp8_device_ready = false;
    bool enable_auto_exposure = false;
    bool failed = false;
    bool out_of_range = false;
    bng_fsr4::FailedContextDims failed_dims;
    std::string status_reason = "initializing";

    uint32_t ctx_max_rw = 0, ctx_max_rh = 0;
    uint32_t ctx_ow = 0, ctx_oh = 0;

    uint64_t counter = 0;
    int64_t offset = 0;
    bool have_offset = false;
    bool need_reset = true;
    uint64_t last_used = 0;
    uint32_t seq_len = 0, rw = 0, rh = 0, ow = 0, oh = 0;
    std::vector<std::array<float, 2>> table;
    std::vector<char> have;

    uint64_t used = 0, failopen = 0;
    std::string why;
    uint64_t rb_counter[kRbSlots] = {};
    struct Prediction {
        uint64_t counter = 0;
        float x = 0, y = 0;
        bool valid = false;
    } predictions[kRbSlots];
    uint64_t jitter_checked = 0, jitter_mismatch = 0;
} g_f4;

Fsr4In g_in;
HostReadbackBuffer g_rb;
HostReadbackBuffer g_rcas_rb;
uint64_t g_rcas_counter[kRbSlots] = {};

bng_fsr4::SharpConfig g_sharp_cfg;
float g_f4_sharp = -1.0f;

struct SkipState {
    bool chain_open = false, skip = false, last_soft = false;
    uint64_t chain_frame = 0, chains = 0, dispatches = 0, soft = 0, hard = 0;
    int handback = 0;
} g_skip;

enum OutFile { kFsr4Disable, kSkipDisable, kOutFileCount };
const char* const kOutFileNames[kOutFileCount] = {"fsr4.disable", "fsr3skip.disable"};
std::atomic<uint32_t> g_out_files{0};

bool StatOut(const char* name) {
    struct stat st{};
    return !g_cfg.cache_dir.empty() && stat((g_cfg.cache_dir + "/" + name).c_str(), &st) == 0;
}

bool OutFileExists(OutFile f) {
    return (g_out_files.load(std::memory_order_relaxed) >> f) & 1u;
}

void PollOutFiles() {
    uint32_t bits = 0;
    for (int f = 0; f < kOutFileCount; ++f) {
        if (StatOut(kOutFileNames[f])) bits |= 1u << f;
    }
    g_out_files.store(bits, std::memory_order_relaxed);
}

void UpdateStatusNow(bool force = false) {
    static double last_time = -1e9;
    static bool last_active = false;
    static bool have_last = false;
    const bool active = g_f4.fp8_device_ready && !g_f4.failed && !g_f4.failed_dims.failed &&
                        !g_f4.out_of_range && !OutFileExists(kFsr4Disable);
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    const double t = static_cast<double>(now.tv_sec) + static_cast<double>(now.tv_nsec) * 1e-9;
    if (!force && have_last && active == last_active && (t - last_time) < 5.0) return;
    last_time = t;
    last_active = active;
    have_last = true;
    const std::string reason = active ? "FP8 active"
                                      : (OutFileExists(kFsr4Disable) ? "disabled via fsr4.disable" : g_f4.status_reason);
    bng_fsr4::WriteLiveStatusFiles(g_cfg, active, g_f4.used, g_f4.failopen, g_skip.hard, reason);
}

void InitSharpness() {
    static bool done = false;
    if (done) return;
    done = true;
    g_sharp_cfg = bng_fsr4::LoadSharpConfig();
    g_f4_sharp = g_sharp_cfg.initial_value;
    if (g_sharp_cfg.mode == bng_fsr4::SharpMode::Off) {
        Ev("FSR4: sharpening off");
    } else if (g_sharp_cfg.mode == bng_fsr4::SharpMode::Fixed) {
        Ev("FSR4: sharpening fixed at %.3f", g_f4_sharp);
    } else {
        Ev("FSR4: sharpening follows BeamNG's RCAS slider");
    }
}

bool EnsureCbReadback(Dev* dev) {
    if (g_rb.buffer) return true;
    if (!MakeHostReadback(dev, static_cast<VkDeviceSize>(kRbSlots) * kRbBytes, g_rb)) return false;
    Ev("FSR4: CB readback buffer ready");
    return true;
}

void F4InjectCbReadback(VkCommandBuffer c) {
    uint64_t set = 0;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        set = g_cbs[reinterpret_cast<uint64_t>(c)].set0;
    }
    Desc d{};
    {
        std::lock_guard<std::mutex> l(g_mutex);
        auto it = g_dsets.find(set);
        if (it == g_dsets.end()) return;
        auto e = it->second.find(uint64_t(16) << 32);
        if (e == it->second.end()) return;
        d = e->second;
    }
    Dev* dev = D(c);
    if (!d.view_or_buf || !EnsureCbReadback(dev)) return;
    const int slot = static_cast<int>(g_f4.counter % kRbSlots);
    auto mb = VkStruct<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    dev->CmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            0, 1, &mb, 0, nullptr, 0, nullptr);
    const VkDeviceSize copy_sz = d.range < kRbBytes ? d.range : kRbBytes;
    const VkBufferCopy r{d.off, static_cast<VkDeviceSize>(slot) * kRbBytes, copy_sz};
    dev->CmdCopyBuffer(c, reinterpret_cast<VkBuffer>(d.view_or_buf), g_rb.buffer, 1, &r);
    g_f4.rb_counter[slot] = g_f4.counter;
}

void F4ProcessReadback() {
    if (!g_rb.ptr) return;
    struct Snapshot {
        int slot;
        uint64_t counter;
        std::array<uint32_t, kRbBytes / sizeof(uint32_t)> words;
    };
    std::vector<Snapshot> pending;
    for (int s = 0; s < kRbSlots; ++s) {
        Snapshot snap{s, g_f4.rb_counter[s], {}};
        std::memcpy(snap.words.data(), g_rb.ptr + s * kRbBytes, kRbBytes);
        const uint32_t* w = snap.words.data();
        if (w[0] == 0xEEEEEEEEu && w[1] == 0xEEEEEEEEu) continue;
        std::memset(g_rb.ptr + s * kRbBytes, 0xEE, kRbBytes);
        pending.push_back(snap);
    }
    std::sort(pending.begin(), pending.end(), [](const Snapshot& a, const Snapshot& b) {
        return a.counter < b.counter;
    });
    for (const auto& snap : pending) {
        const int s = snap.slot;
        const uint32_t* w = snap.words.data();
        auto f = [&](int i) {
            float v = 0.0f;
            std::memcpy(&v, &w[i], 4);
            return v;
        };
        if (!std::isfinite(f(27)) || f(27) < 1.0f || f(27) > 64.0f ||
            !std::isfinite(f(31)) || f(31) < 0.0f || f(31) > 16777216.0f) {
            continue;
        }
        const uint32_t rw = w[0], rh = w[1], ow = w[4], oh = w[5];
        const uint32_t seq = static_cast<uint32_t>(f(27) + 0.5f);
        const int64_t idx = static_cast<int64_t>(f(31) + 0.5f);
        const uint64_t cnt = snap.counter;
        if (!seq || seq > 64 || !rw || !rh) continue;
        if (seq != g_f4.seq_len || rw != g_f4.rw || rh != g_f4.rh || ow != g_f4.ow || oh != g_f4.oh) {
            g_f4.seq_len = seq;
            g_f4.rw = rw;
            g_f4.rh = rh;
            g_f4.ow = ow;
            g_f4.oh = oh;
            g_f4.table.assign(seq, {0.0f, 0.0f});
            g_f4.have.assign(seq, 0);
            g_f4.need_reset = true;
            g_f4.have_offset = false;
            Ev("FSR4: parameters changed -> render %ux%u output %ux%u seqLen %u; relearning jitter",
               rw, rh, ow, oh, seq);
        }
        const int64_t off = idx - static_cast<int64_t>(cnt);
        if (!g_f4.have_offset || off != g_f4.offset) {
            g_f4.offset = off;
            g_f4.have_offset = true;
            g_f4.need_reset = true;
            std::fill(g_f4.have.begin(), g_f4.have.end(), 0);
            Ev("FSR4: frameIdx offset now %lld (counter %llu, frameIdx %lld)",
               static_cast<long long>(off), static_cast<unsigned long long>(cnt), static_cast<long long>(idx));
        }
        const float jx = f(16), jy = f(17);
        if (idx < 0 || !std::isfinite(jx) || !std::isfinite(jy) || std::abs(jx) > 1.0f || std::abs(jy) > 1.0f) {
            Ev("FSR4: rejected invalid jitter readback counter=%llu jitter=[%g %g]",
               static_cast<unsigned long long>(cnt), jx, jy);
            continue;
        }
        auto& pred = g_f4.predictions[s];
        if (pred.valid && pred.counter == cnt) {
            const bool mismatch = (pred.x != jx || pred.y != jy);
            ++g_f4.jitter_checked;
            g_f4.jitter_mismatch += mismatch ? 1 : 0;
            if (mismatch) {
                Ev("FSR4: jitter mismatch counter=%llu predicted=[%.9g %.9g] actual=[%.9g %.9g]",
                   static_cast<unsigned long long>(cnt), pred.x, pred.y, jx, jy);
            }
            pred.valid = false;
        }
        const uint32_t ph = static_cast<uint32_t>(idx % static_cast<int64_t>(seq));
        g_f4.table[ph] = {jx, jy};
        g_f4.have[ph] = 1;
    }
}

void F4InjectRcasReadback(VkCommandBuffer c) {
    if (g_sharp_cfg.mode != bng_fsr4::SharpMode::Follow) return;
    uint64_t set = 0;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        set = g_cbs[reinterpret_cast<uint64_t>(c)].set0;
    }
    Desc d{};
    {
        std::lock_guard<std::mutex> l(g_mutex);
        auto it = g_dsets.find(set);
        if (it == g_dsets.end()) return;
        auto e = it->second.find(uint64_t(17) << 32);
        if (e == it->second.end()) return;
        d = e->second;
    }
    Dev* dev = D(c);
    if (!d.view_or_buf) return;
    if (!g_rcas_rb.buffer && !MakeHostReadback(dev, static_cast<VkDeviceSize>(kRbSlots) * kRcasBytes, g_rcas_rb)) {
        return;
    }
    const int slot = static_cast<int>(g_f4.counter % kRbSlots);
    auto mb = VkStruct<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    dev->CmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    const VkBufferCopy r{d.off, static_cast<VkDeviceSize>(slot) * kRcasBytes, kRcasBytes};
    dev->CmdCopyBuffer(c, reinterpret_cast<VkBuffer>(d.view_or_buf), g_rcas_rb.buffer, 1, &r);
    auto back = VkStruct<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    back.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    back.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    dev->CmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                            0, 1, &back, 0, nullptr, 0, nullptr);
    g_rcas_counter[slot] = g_f4.counter;
}

void F4ProcessRcasReadback() {
    if (g_sharp_cfg.mode != bng_fsr4::SharpMode::Follow || !g_rcas_rb.ptr) return;
    uint64_t best = 0;
    float best_v = 0.0f;
    bool found = false;
    for (int s = 0; s < kRbSlots; ++s) {
        uint32_t w[kRcasBytes / 4]{};
        std::memcpy(w, g_rcas_rb.ptr + s * kRcasBytes, kRcasBytes);
        if (w[0] == 0xEEEEEEEEu && w[1] == 0xEEEEEEEEu) continue;
        std::memset(g_rcas_rb.ptr + s * kRcasBytes, 0xEE, kRcasBytes);
        float v = 0.0f;
        std::memcpy(&v, &w[0], 4);
        if (!found || g_rcas_counter[s] > best) {
            best = g_rcas_counter[s];
            best_v = v;
            found = true;
        }
    }
    if (!found) return;
    if (!std::isfinite(best_v) || best_v <= 0.0f || best_v > 1.0001f) return;
    const float s = std::clamp((std::log2(best_v) + 2.0f) * 0.5f, 0.0f, 1.0f);
    if (g_f4_sharp < 0.0f || std::abs(s - g_f4_sharp) > 1e-4f) {
        Ev("FSR4: sharpness now %.3f from cbRCAS", s);
    }
    g_f4_sharp = s;
}

uint32_t CurPipeFlags(VkCommandBuffer c) {
    std::lock_guard<std::mutex> l(g_mutex);
    auto it = g_pipes.find(g_cbs[reinterpret_cast<uint64_t>(c)].compute_pipe);
    return it == g_pipes.end() ? 0 : it->second.flags;
}

bool KnownFsrShader(VkCommandBuffer c, std::initializer_list<uint64_t> hashes) {
    std::lock_guard<std::mutex> l(g_mutex);
    auto p = g_pipes.find(g_cbs[reinterpret_cast<uint64_t>(c)].compute_pipe);
    if (p == g_pipes.end()) return false;
    for (uint64_t expected : hashes) {
        if (p->second.module_hash == expected) return true;
    }
    return false;
}

bool BoundImage(VkCommandBuffer c, uint32_t binding, VkImage* img, ImageInfo* info, int* layout) {
    std::lock_guard<std::mutex> l(g_mutex);
    auto ds = g_dsets.find(g_cbs[reinterpret_cast<uint64_t>(c)].set0);
    if (ds == g_dsets.end()) return false;
    auto e = ds->second.find(static_cast<uint64_t>(binding) << 32);
    if (e == ds->second.end()) return false;
    auto v = g_views.find(e->second.view_or_buf);
    if (v == g_views.end()) return false;
    auto im = g_images.find(v->second.image);
    if (im == g_images.end()) return false;
    *img = reinterpret_cast<VkImage>(v->second.image);
    *info = im->second;
    *layout = e->second.layout;
    return true;
}

void F4CaptureInputs(VkCommandBuffer c) {
    Fsr4In in;
    in.ok = BoundImage(c, 49, &in.ci, &in.cinf, &in.cl) &&
            BoundImage(c, 48, &in.di, &in.dinf, &in.dl) &&
            BoundImage(c, 47, &in.mi, &in.minf, &in.ml);
    g_in = in;
}

bool F4ShouldSkipChain() {
    if (!g_cfg.skip_fsr3 || g_f4.failed || g_f4.failed_dims.failed || g_f4.out_of_range ||
        !g_f4.fp8_device_ready || !g_f4.ctx || g_skip.last_soft) {
        return false;
    }
    if (!g_f4.used || g_f4.last_used != g_f4.counter) return false;
    if (OutFileExists(kFsr4Disable) || OutFileExists(kSkipDisable)) return false;
    return true;
}

FfxApiResource MakeFfxResource(VkImage image, const ImageInfo& info, bool is_output) {
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = info.fmt;
    ici.extent = {info.w, info.h, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.usage = info.usage;
    const FfxApiResourceDescription desc = ffxApiGetImageResourceDescriptionVK(
        image, ici, is_output ? uint32_t(FFX_API_RESOURCE_USAGE_UAV) : 0u);
    return ffxApiGetResourceVK(
        reinterpret_cast<void*>(image), desc,
        is_output ? FFX_API_RESOURCE_STATE_UNORDERED_ACCESS : FFX_API_RESOURCE_STATE_COMMON);
}

bool EnsureFfxContext(Dev* dev, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh) {
    if (g_f4.ctx && g_f4.ctx_ow == ow && g_f4.ctx_oh == oh &&
        rw <= g_f4.ctx_max_rw && rh <= g_f4.ctx_max_rh) {
        return true;
    }
    if (g_f4.ctx) {
        dev->DeviceWaitIdle(g_device);
        g_ffx.destroy(&g_f4.ctx, nullptr);
        g_f4.ctx = nullptr;
        Ev("FSR4: destroyed previous FP8 context before resize (%ux%u -> %ux%u)",
           g_f4.ctx_ow, g_f4.ctx_oh, ow, oh);
    }

    ffxBackendVKInstanceProcDesc proc_ext{};
    proc_ext.header.type = FFX_API_DESC_TYPE_BACKEND_VK_INSTANCE_PROC;
    proc_ext.header.pNext = nullptr;
    proc_ext.instance = g_instance;
    proc_ext.vkInstanceProcAddr = dev->gipa;

    ffxCreateBackendVKDesc be{};
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    be.header.pNext = &proc_ext.header;
    be.deviceContext = {g_device, g_pd, dev->gdpa};

    ffxOverrideVersion ov{};
    ov.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    ov.header.pNext = &be.header;
    ov.versionId = kFsr4VersionId;

    ffxCreateContextDescUpscaleVersion ver{};
    ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
    ver.header.pNext = &ov.header;
    ver.version = FFX_UPSCALER_VERSION;

    ffxCreateContextDescUpscale cc{};
    cc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    cc.header.pNext = &ver.header;
    cc.flags = uint32_t(FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE) |
               uint32_t(FFX_UPSCALE_ENABLE_DEPTH_INVERTED) |
               (g_f4.enable_auto_exposure ? uint32_t(FFX_UPSCALE_ENABLE_AUTO_EXPOSURE) : 0u);
    cc.maxRenderSize = {std::max(rw, ow), std::max(rh, oh)};
    cc.maxUpscaleSize = {ow, oh};
    cc.fpMessage = FfxMessageCallback;

    const ffxReturnCode_t rc = g_ffx.create(&g_f4.ctx, &cc.header, nullptr);
    if (rc != FFX_API_RETURN_OK || !g_f4.ctx) {
        g_f4.ctx = nullptr;
        Ev("FSR4: ffxCreateContext FP8 failed (rc=%u, %ux%u -> %ux%u) -> passthrough to native FSR 3 "
           "(will retry if dimensions change)", rc, rw, rh, ow, oh);
        return false;
    }
    g_f4.ctx_max_rw = cc.maxRenderSize.width;
    g_f4.ctx_max_rh = cc.maxRenderSize.height;
    g_f4.ctx_ow = ow;
    g_f4.ctx_oh = oh;
    Ev("FSR4: FP8 context created (render=%ux%u output=%ux%u autoExposure=%d)",
       rw, rh, ow, oh, int(g_f4.enable_auto_exposure));
    return true;
}

bool F4TryReplaceRcas(VkCommandBuffer c) {
    const bool skipped = g_skip.skip;
    auto fail = [&](const char* why) {
        ++g_f4.failopen;
        if (g_f4.why != why) {
            g_f4.why = why;
            Ev("FSR4: fail-open (%s)", why);
        }
        if (skipped) {
            ++g_skip.hard;
            Ev("FSR4: FSR 3 chain was skipped; stale output this frame (%s)", why);
        }
        return false;
    };
    const char* soft = nullptr;
    auto soft_fail = [&](const char* why) {
        if (!skipped) return fail(why);
        if (!soft) soft = why;
        return true;
    };

    if (g_f4.failed || !g_f4.fp8_device_ready) return false;
    if (!KnownFsrShader(c, {0xdfe007620205b3b2ull})) return fail("RCAS shader fingerprint");

    F4ProcessReadback();
    F4ProcessRcasReadback();

    if (OutFileExists(kFsr4Disable)) {
        if (!g_cfg.skip_fsr3 || g_skip.handback >= kHandbackFrames) {
            UpdateStatusNow(true);
            return fail("disabled via fsr4.disable");
        }
        ++g_skip.handback;
    } else {
        g_skip.handback = 0;
    }

    if (!g_in.ok) return fail("inputs not captured");
    VkImage oi = VK_NULL_HANDLE;
    ImageInfo oinf{};
    int ol = 0;
    if (!BoundImage(c, 31, &oi, &oinf, &ol) || ol != VK_IMAGE_LAYOUT_GENERAL) return fail("output binding unexpected");
    if (!bng_fsr4::IsSupportedOutputSize(oinf.w, oinf.h)) {
        if (!g_f4.out_of_range) {
            g_f4.out_of_range = true;
            g_f4.status_reason = "output size out of range (max 7680x4320)";
            UpdateStatusNow(true);
        }
        return fail("output size out of range (max 7680x4320)");
    }
    g_f4.out_of_range = false;
    if (!g_f4.have_offset || !g_f4.seq_len) {
        if (!soft_fail("no CB readback yet")) return false;
    } else if (g_in.cinf.w != g_f4.rw || g_in.cinf.h != g_f4.rh || oinf.w != g_f4.ow || oinf.h != g_f4.oh) {
        if (!soft_fail("size mismatch with CB")) return false;
    }

    if (g_in.cinf.fmt != VK_FORMAT_R16G16B16A16_SFLOAT) return fail("color format");
    if (oinf.fmt != VK_FORMAT_R16G16B16A16_SFLOAT || !(oinf.usage & VK_IMAGE_USAGE_STORAGE_BIT)) {
        return fail("output format/usage");
    }
    if (g_in.dinf.fmt != VK_FORMAT_D32_SFLOAT_S8_UINT || g_in.minf.fmt != VK_FORMAT_R16G16_SFLOAT) {
        return fail("depth/motion format");
    }
    if (g_in.dinf.w != g_in.cinf.w || g_in.dinf.h != g_in.cinf.h ||
        g_in.minf.w != g_in.cinf.w || g_in.minf.h != g_in.cinf.h) {
        return fail("depth/motion size");
    }
    if (!(g_in.cinf.usage & VK_IMAGE_USAGE_SAMPLED_BIT) ||
        !(g_in.dinf.usage & VK_IMAGE_USAGE_SAMPLED_BIT) ||
        !(g_in.minf.usage & VK_IMAGE_USAGE_SAMPLED_BIT)) {
        return fail("input usage");
    }

    const int64_t idx = static_cast<int64_t>(g_f4.counter) + g_f4.offset;
    uint32_t ph = 0;
    if (!soft) {
        const int64_t sl = static_cast<int64_t>(g_f4.seq_len);
        ph = static_cast<uint32_t>(((idx % sl) + sl) % sl);
        if (!g_f4.have[ph] && !soft_fail("jitter phase not learned yet")) return false;
    }

    if (g_f4.failed_dims.Matches(g_in.cinf.w, g_in.cinf.h, oinf.w, oinf.h)) {
        return fail("ffxCreateContext failed");
    }
    Dev* dev = D(c);
    if (!EnsureFfxContext(dev, g_in.cinf.w, g_in.cinf.h, oinf.w, oinf.h)) {
        g_f4.failed_dims.Record(g_in.cinf.w, g_in.cinf.h, oinf.w, oinf.h);
        g_f4.status_reason = "ffxCreateContext failed";
        UpdateStatusNow(true);
        return fail("ffxCreateContext failed");
    }
    g_f4.failed_dims.Clear();

    CbInfo game_state{};
    PipeInfo game_pipe{};
    {
        std::lock_guard<std::mutex> l(g_mutex);
        game_state = g_cbs[reinterpret_cast<uint64_t>(c)];
        game_pipe = g_pipes[game_state.compute_pipe];
    }

    auto barrier = [&](VkImage im, VkImageAspectFlags asp, int from, int to,
                       VkPipelineStageFlags ss, VkPipelineStageFlags ds,
                       VkAccessFlags sa, VkAccessFlags da) {
        if (from == to) return;
        auto b = VkStruct<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
        b.srcAccessMask = sa;
        b.dstAccessMask = da;
        b.oldLayout = static_cast<VkImageLayout>(from);
        b.newLayout = static_cast<VkImageLayout>(to);
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = im;
        b.subresourceRange = {asp, 0, 1, 0, 1};
        dev->CmdPipelineBarrier(c, ss, ds, 0, 0, nullptr, 0, nullptr, 1, &b);
    };

    const VkAccessFlags rd = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    const VkImageAspectFlags depth_all = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;

    auto mb = VkStruct<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    mb.dstAccessMask = rd;
    dev->CmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            0, 1, &mb, 0, nullptr, 0, nullptr);
    barrier(g_in.ci, VK_IMAGE_ASPECT_COLOR_BIT, g_in.cl, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_MEMORY_WRITE_BIT, rd);
    barrier(g_in.di, depth_all, g_in.dl, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_MEMORY_WRITE_BIT, rd);
    barrier(g_in.mi, VK_IMAGE_ASPECT_COLOR_BIT, g_in.ml, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_MEMORY_WRITE_BIT, rd);

    ffxDispatchDescUpscale dd{};
    dd.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    dd.commandList = reinterpret_cast<void*>(c);
    dd.color = MakeFfxResource(g_in.ci, g_in.cinf, false);
    dd.depth = MakeFfxResource(g_in.di, g_in.dinf, false);
    dd.motionVectors = MakeFfxResource(g_in.mi, g_in.minf, false);
    dd.output = MakeFfxResource(oi, oinf, true);
    if (!soft) {
        dd.jitterOffset = {g_f4.table[ph][0], g_f4.table[ph][1]};
    }
    dd.motionVectorScale = {static_cast<float>(g_in.cinf.w), static_cast<float>(g_in.cinf.h)};
    dd.renderSize = {g_in.cinf.w, g_in.cinf.h};
    dd.upscaleSize = {oinf.w, oinf.h};
    dd.enableSharpening = (g_f4_sharp >= 0.0f);
    dd.sharpness = (g_f4_sharp > 0.0f) ? g_f4_sharp : 0.0f;
    dd.frameTimeDelta = 16.6667f;
    dd.preExposure = 1.0f;
    dd.reset = soft || g_f4.need_reset || (g_f4.last_used + 1 != g_f4.counter);
    dd.cameraNear = 0.1f;
    dd.cameraFar = 1000.0f;
    dd.cameraFovAngleVertical = 1.0f;
    dd.viewSpaceToMetersFactor = 1.0f;
    dd.flags = 0;

    const ffxReturnCode_t rc = g_ffx.dispatch(&g_f4.ctx, &dd.header);

    // Restore BeamNG's expected image layouts, memory visibility, and compute state even on error.
    barrier(g_in.ci, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, g_in.cl,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            rd, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
    barrier(g_in.di, depth_all, VK_IMAGE_LAYOUT_GENERAL, g_in.dl,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            rd, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
    barrier(g_in.mi, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, g_in.ml,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            rd, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
    auto ob = VkStruct<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    ob.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    ob.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
    dev->CmdPipelineBarrier(c, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                            0, 1, &ob, 0, nullptr, 0, nullptr);

    if (game_state.compute_pipe) {
        dev->CmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, reinterpret_cast<VkPipeline>(game_state.compute_pipe));
    }
    if (game_state.set0 && game_pipe.layout) {
        auto game_set = reinterpret_cast<VkDescriptorSet>(game_state.set0);
        dev->CmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_COMPUTE,
                                   reinterpret_cast<VkPipelineLayout>(game_pipe.layout), 0, 1, &game_set, 0, nullptr);
    }
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_cbs[reinterpret_cast<uint64_t>(c)].compute_pipe = game_state.compute_pipe;
    }

    g_f4.need_reset = false;
    g_f4.last_used = g_f4.counter;

    if (rc != FFX_API_RETURN_OK) {
        g_f4.failed = true;
        g_f4.status_reason = "ffxDispatch failed";
        UpdateStatusNow(true);
        Ev("FSR4: ffxDispatch FP8 failed (rc=%u) -> permanently passthrough to native FSR 3", rc);
        return fail("ffxDispatch failed");
    }

    if (!g_f4.why.empty() || g_f4.status_reason != "FP8 active") {
        if (!g_f4.why.empty()) {
            Ev("FSR4: FP8 resumed at counter=%llu after %s",
               static_cast<unsigned long long>(g_f4.counter), g_f4.why.c_str());
            g_f4.why.clear();
        }
        g_f4.status_reason = "FP8 active";
        UpdateStatusNow(true);
    }
    if (soft) {
        ++g_skip.soft;
        g_skip.last_soft = true;
    } else {
        g_skip.last_soft = false;
        g_f4.predictions[g_f4.counter % kRbSlots] = {g_f4.counter, dd.jitterOffset.x, dd.jitterOffset.y, true};
    }
    if (++g_f4.used % 600 == 1) {
        Ev("FSR4: frames replaced %llu, fail-open %llu (counter %llu) skippedChains %llu skippedDispatches %llu soft %llu hard %llu",
           static_cast<unsigned long long>(g_f4.used),
           static_cast<unsigned long long>(g_f4.failopen),
           static_cast<unsigned long long>(g_f4.counter),
           static_cast<unsigned long long>(g_skip.chains),
           static_cast<unsigned long long>(g_skip.dispatches),
           static_cast<unsigned long long>(g_skip.soft),
           static_cast<unsigned long long>(g_skip.hard));
    }
    return true;
}

// ---- intercepted Vulkan functions ----------------------------------------------------------------
VKAPI_ATTR VkResult VKAPI_CALL L_CreateShaderModule(
    VkDevice d, const VkShaderModuleCreateInfo* ci, const VkAllocationCallbacks* a, VkShaderModule* m) {
    const VkResult r = D(d)->CreateShaderModule(d, ci, a, m);
    if (r == VK_SUCCESS) {
        const uint64_t h = Fnv(ci->pCode, ci->codeSize);
        std::lock_guard<std::mutex> l(g_mutex);
        g_module_hash[reinterpret_cast<uint64_t>(*m)] = h;
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL L_DestroyShaderModule(VkDevice d, VkShaderModule m, const VkAllocationCallbacks* a) {
    {
        std::lock_guard<std::mutex> l(g_mutex);
        const uint64_t h = reinterpret_cast<uint64_t>(m);
        g_module_hash.erase(h);
        g_modname.erase(h);
    }
    D(d)->DestroyShaderModule(d, m, a);
}

VKAPI_ATTR VkResult VKAPI_CALL L_CreateComputePipelines(
    VkDevice d, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo* ci,
    const VkAllocationCallbacks* a, VkPipeline* p) {
    const VkResult r = D(d)->CreateComputePipelines(d, c, n, ci, a, p);
    if (r == VK_SUCCESS) {
        std::lock_guard<std::mutex> l(g_mutex);
        for (uint32_t i = 0; i < n; ++i) {
            const uint64_t mod = reinterpret_cast<uint64_t>(ci[i].stage.module);
            const std::string& mn = g_modname[mod];
            g_pipes[reinterpret_cast<uint64_t>(p[i])] = {
                true, mod, reinterpret_cast<uint64_t>(ci[i].layout), g_module_hash[mod], ClassifyModule(mn)};
        }
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL L_DestroyPipeline(VkDevice d, VkPipeline p, const VkAllocationCallbacks* a) {
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_pipes.erase(reinterpret_cast<uint64_t>(p));
    }
    D(d)->DestroyPipeline(d, p, a);
}

VKAPI_ATTR VkResult VKAPI_CALL L_CreateImage(
    VkDevice d, const VkImageCreateInfo* ci, const VkAllocationCallbacks* a, VkImage* im) {
    const VkResult r = D(d)->CreateImage(d, ci, a, im);
    if (r == VK_SUCCESS) {
        std::lock_guard<std::mutex> l(g_mutex);
        g_images[reinterpret_cast<uint64_t>(*im)] = {
            ci->format, ci->extent.width, ci->extent.height, ci->extent.depth,
            ci->arrayLayers, ci->mipLevels, ci->usage};
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL L_DestroyImage(VkDevice d, VkImage im, const VkAllocationCallbacks* a) {
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_images.erase(reinterpret_cast<uint64_t>(im));
    }
    D(d)->DestroyImage(d, im, a);
}

VKAPI_ATTR VkResult VKAPI_CALL L_CreateImageView(
    VkDevice d, const VkImageViewCreateInfo* ci, const VkAllocationCallbacks* a, VkImageView* v) {
    const VkResult r = D(d)->CreateImageView(d, ci, a, v);
    if (r == VK_SUCCESS) {
        std::lock_guard<std::mutex> l(g_mutex);
        g_views[reinterpret_cast<uint64_t>(*v)] = {reinterpret_cast<uint64_t>(ci->image), ci->format};
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL L_DestroyImageView(VkDevice d, VkImageView v, const VkAllocationCallbacks* a) {
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_views.erase(reinterpret_cast<uint64_t>(v));
    }
    D(d)->DestroyImageView(d, v, a);
}

VKAPI_ATTR VkResult VKAPI_CALL L_CreateBuffer(
    VkDevice d, const VkBufferCreateInfo* ci, const VkAllocationCallbacks* a, VkBuffer* b) {
    VkBufferCreateInfo copy = *ci;
    if (copy.usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) {
        copy.usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    }
    return D(d)->CreateBuffer(d, &copy, a, b);
}

VKAPI_ATTR VkResult VKAPI_CALL L_SetDebugUtilsObjectNameEXT(VkDevice d, const VkDebugUtilsObjectNameInfoEXT* ni) {
    if (ni && ni->pObjectName && ni->objectType == VK_OBJECT_TYPE_SHADER_MODULE) {
        std::lock_guard<std::mutex> l(g_mutex);
        g_modname[ni->objectHandle] = ni->pObjectName;
    }
    return D(d)->SetDebugUtilsObjectNameEXT(d, ni);
}

VKAPI_ATTR VkResult VKAPI_CALL L_BeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo* b) {
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_cbs[reinterpret_cast<uint64_t>(c)] = CbInfo{};
    }
    return D(c)->BeginCommandBuffer(c, b);
}

VKAPI_ATTR void VKAPI_CALL L_CmdBindPipeline(VkCommandBuffer c, VkPipelineBindPoint bp, VkPipeline p) {
    if (bp == VK_PIPELINE_BIND_POINT_COMPUTE) {
        std::lock_guard<std::mutex> l(g_mutex);
        g_cbs[reinterpret_cast<uint64_t>(c)].compute_pipe = reinterpret_cast<uint64_t>(p);
    }
    D(c)->CmdBindPipeline(c, bp, p);
}

VKAPI_ATTR void VKAPI_CALL L_CmdBindDescriptorSets(
    VkCommandBuffer c, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t first, uint32_t n,
    const VkDescriptorSet* s, uint32_t dn, const uint32_t* dyn) {
    if (bp == VK_PIPELINE_BIND_POINT_COMPUTE && first == 0 && n > 0 && s) {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_cbs[reinterpret_cast<uint64_t>(c)].set0 = reinterpret_cast<uint64_t>(s[0]);
    }
    D(c)->CmdBindDescriptorSets(c, bp, l, first, n, s, dn, dyn);
}

bool LeanBinding(uint32_t b) { return b == 16 || b == 17 || b == 31 || b == 47 || b == 48 || b == 49; }

void ShadowWrite(const VkWriteDescriptorSet& w) {
    if (!LeanBinding(w.dstBinding)) return;
    std::lock_guard<std::mutex> l(g_mutex);
    auto& set = g_dsets[reinterpret_cast<uint64_t>(w.dstSet)];
    for (uint32_t k = 0; k < w.descriptorCount; ++k) {
        Desc d{static_cast<int>(w.descriptorType), 0, 0, 0, 0, 0};
        switch (w.descriptorType) {
        case VK_DESCRIPTOR_TYPE_SAMPLER:
            d.sampler = reinterpret_cast<uint64_t>(w.pImageInfo[k].sampler);
            break;
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
            d.sampler = reinterpret_cast<uint64_t>(w.pImageInfo[k].sampler);
            [[fallthrough]];
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
        case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
            d.view_or_buf = reinterpret_cast<uint64_t>(w.pImageInfo[k].imageView);
            d.layout = static_cast<int>(w.pImageInfo[k].imageLayout);
            break;
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
            d.view_or_buf = reinterpret_cast<uint64_t>(w.pBufferInfo[k].buffer);
            d.off = w.pBufferInfo[k].offset;
            d.range = w.pBufferInfo[k].range;
            break;
        default:
            break;
        }
        set[(static_cast<uint64_t>(w.dstBinding) << 32) | (w.dstArrayElement + k)] = d;
    }
}

VKAPI_ATTR void VKAPI_CALL L_UpdateDescriptorSets(
    VkDevice d, uint32_t nw, const VkWriteDescriptorSet* w, uint32_t nc, const VkCopyDescriptorSet* cp) {
    for (uint32_t i = 0; i < nw; ++i) ShadowWrite(w[i]);
    if (nc) {
        std::lock_guard<std::mutex> l(g_mutex);
        for (uint32_t i = 0; i < nc; ++i) {
            if (!LeanBinding(cp[i].dstBinding)) continue;
            auto& src = g_dsets[reinterpret_cast<uint64_t>(cp[i].srcSet)];
            for (uint32_t k = 0; k < cp[i].descriptorCount; ++k) {
                auto it = src.find((static_cast<uint64_t>(cp[i].srcBinding) << 32) | (cp[i].srcArrayElement + k));
                if (it != src.end()) {
                    g_dsets[reinterpret_cast<uint64_t>(cp[i].dstSet)]
                           [(static_cast<uint64_t>(cp[i].dstBinding) << 32) | (cp[i].dstArrayElement + k)] = it->second;
                }
            }
        }
    }
    D(d)->UpdateDescriptorSets(d, nw, w, nc, cp);
}

VKAPI_ATTR void VKAPI_CALL L_CmdDispatch(VkCommandBuffer c, uint32_t x, uint32_t y, uint32_t z) {
    if (g_f4.fp8_device_ready && !g_f4.failed) {
        const uint32_t pf = CurPipeFlags(c);
        if (pf) {
            InitSharpness();
            if (pf & kPfPrepare) {
                g_in.ok = false;
                if (KnownFsrShader(c, {0x731ab603aeae09afull})) F4CaptureInputs(c);
            } else if (pf & kPfAccumulate) {
                ++g_f4.counter;
                if (KnownFsrShader(c, {0x3f70673d45a7efcbull, 0xcd2a8432c2c24191ull})) {
                    F4InjectCbReadback(c);
                } else {
                    g_in.ok = false;
                }
            } else if (pf & kPfRcas) {
                F4InjectRcasReadback(c);
                const bool replaced = F4TryReplaceRcas(c);
                g_skip.chain_open = false;
                g_skip.skip = false;
                if (replaced) return;
            }
            if (pf & kPfSkippable) {
                const uint64_t cur_frame = g_frame.load(std::memory_order_relaxed);
                if (!g_skip.chain_open || g_skip.chain_frame != cur_frame) {
                    g_skip.chain_open = true;
                    g_skip.chain_frame = cur_frame;
                    g_skip.skip = F4ShouldSkipChain();
                    if (g_skip.skip) ++g_skip.chains;
                }
                if (g_skip.skip) {
                    ++g_skip.dispatches;
                    return;
                }
            }
        }
    }
    D(c)->CmdDispatch(c, x, y, z);
}

VKAPI_ATTR VkResult VKAPI_CALL L_QueuePresentKHR(VkQueue q, const VkPresentInfoKHR* p) {
    const uint64_t f = ++g_frame;
    if (f % 8 == 1) PollOutFiles();
    UpdateStatusNow(false);
    return D(q)->QueuePresentKHR(q, p);
}

VKAPI_ATTR void VKAPI_CALL L_DestroyDevice(VkDevice d, const VkAllocationCallbacks* a) {
    Dev* dev = D(d);
    if (!dev) return;
    if (d == g_device && dev->fp8_device) {
        if (dev->DeviceWaitIdle) dev->DeviceWaitIdle(d);
        if (g_f4.ctx && g_ffx.destroy) {
            g_ffx.destroy(&g_f4.ctx, nullptr);
            g_f4.ctx = nullptr;
        }
        DestroyHostReadback(dev, g_rb);
        DestroyHostReadback(dev, g_rcas_rb);
        if (g_f4.used > 0 || g_f4.failopen > 0) {
            Ev("FSR4: shutdown summary: frames replaced %llu, fail-open %llu (counter %llu) "
               "skippedChains %llu skippedDispatches %llu soft %llu hard %llu",
               static_cast<unsigned long long>(g_f4.used),
               static_cast<unsigned long long>(g_f4.failopen),
               static_cast<unsigned long long>(g_f4.counter),
               static_cast<unsigned long long>(g_skip.chains),
               static_cast<unsigned long long>(g_skip.dispatches),
               static_cast<unsigned long long>(g_skip.soft),
               static_cast<unsigned long long>(g_skip.hard));
        }
        g_f4.fp8_device_ready = false;
        g_f4.status_reason = "device destroyed";
        UpdateStatusNow(true);
        g_device = VK_NULL_HANDLE;
        g_pd = VK_NULL_HANDLE;
    }
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_devs.erase(Key(d));
    }
    g_devs_gen.fetch_add(1, std::memory_order_release);
    if (dev->DestroyDevice) dev->DestroyDevice(d, a);
    delete dev;
}

// ---- proc-addr plumbing --------------------------------------------------------------------------
struct Hook {
    const char* name;
    PFN_vkVoidFunction fn;
};
#define H(n) {"vk" #n, reinterpret_cast<PFN_vkVoidFunction>(L_##n)}
const Hook kFp8Hooks[] = {
    H(DestroyDevice),
    H(CreateShaderModule),
    H(DestroyShaderModule),
    H(CreateComputePipelines),
    H(DestroyPipeline),
    H(CreateImage),
    H(DestroyImage),
    H(CreateImageView),
    H(DestroyImageView),
    H(SetDebugUtilsObjectNameEXT),
    H(BeginCommandBuffer),
    H(CmdBindPipeline),
    H(CmdBindDescriptorSets),
    H(UpdateDescriptorSets),
    H(CreateBuffer),
    H(CmdDispatch),
    H(QueuePresentKHR),
};
#undef H

PFN_vkVoidFunction FindHook(const char* name, bool fp8_active) {
    if (g_cfg.inert) return nullptr;
    if (std::strcmp(name, "vkDestroyDevice") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(L_DestroyDevice);
    }
    if (!fp8_active) return nullptr;
    for (const auto& h : kFp8Hooks) {
        if (std::strcmp(h.name, name) == 0) return h.fn;
    }
    return nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL L_GetDeviceProcAddr(VkDevice d, const char* name) {
    Dev* dev = D(d);
    if (!dev || !name) return nullptr;
    PFN_vkVoidFunction real = dev->gdpa(d, name);
    if (!real) return nullptr;
    PFN_vkVoidFunction h = FindHook(name, dev->fp8_device);
    return h ? h : real;
}

VKAPI_ATTR VkResult VKAPI_CALL L_CreateDevice(
    VkPhysicalDevice pd, const VkDeviceCreateInfo* ci, const VkAllocationCallbacks* a, VkDevice* out) {
    auto* chain = const_cast<VkLayerDeviceCreateInfo*>(
        reinterpret_cast<const VkLayerDeviceCreateInfo*>(ci->pNext));
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO &&
                      chain->function == VK_LAYER_LINK_INFO)) {
        chain = const_cast<VkLayerDeviceCreateInfo*>(
            reinterpret_cast<const VkLayerDeviceCreateInfo*>(chain->pNext));
    }
    if (!chain) return VK_ERROR_INITIALIZATION_FAILED;

    PFN_vkGetInstanceProcAddr gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr gdpa = chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    VkLayerDeviceLink* saved_link = chain->u.pLayerInfo;
    auto create = reinterpret_cast<PFN_vkCreateDevice>(gipa(VK_NULL_HANDLE, "vkCreateDevice"));
    if (!create) return VK_ERROR_INITIALIZATION_FAILED;

    VkResult r = VK_ERROR_INITIALIZATION_FAILED;
    bool fp8_ready = false;
    bool enable_auto_exp = false;

    if (!g_cfg.inert && g_device == VK_NULL_HANDLE) {
        auto enum_ext = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
            gipa(g_instance, "vkEnumerateDeviceExtensionProperties"));
        auto feat2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
            gipa(g_instance, "vkGetPhysicalDeviceFeatures2"));
        auto props2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
            gipa(g_instance, "vkGetPhysicalDeviceProperties2"));

        const bng_fsr4::Fp8SupportInfo support = bng_fsr4::CheckFp8Support(pd, enum_ext, feat2, props2);
        Ev("FSR4: %s", support.FormatCapabilityReport().c_str());

        if (!support.supported) {
            g_f4.status_reason = "missing required FP8 capabilities";
            Ev("FSR4: status -> passthrough to native FSR 3");
            chain->u.pLayerInfo = saved_link->pNext;
            r = create(pd, ci, a, out);
        } else {
            std::string err;
            if (!g_ffx.Load(g_cfg.backend_so_path, err)) {
                g_f4.status_reason = err;
                Ev("FSR4: backend load failed (%s) -> passthrough to native FSR 3", err.c_str());
                chain->u.pLayerInfo = saved_link->pNext;
                r = create(pd, ci, a, out);
            } else {
                bool patch_ok = false;
                std::string patch_err;
                {
                    bng_fsr4::PatchedDeviceCreateInfo patched =
                        bng_fsr4::PatchDeviceCreateInfo(ci, support);
                    if (!patched.patched) {
                        patch_err = patched.error;
                    } else {
                        patch_ok = true;
                        chain->u.pLayerInfo = saved_link->pNext;
                        r = create(pd, patched.get(), a, out);
                    }
                    // ~PatchedDeviceCreateInfo() restores all modified caller VkBool32
                    // fields immediately after nextCreateDevice() returns.
                }
                if (!patch_ok) {
                    g_f4.status_reason = patch_err;
                    Ev("FSR4: VkDeviceCreateInfo patch skipped (%s) -> passthrough to native FSR 3",
                       patch_err.c_str());
                    chain->u.pLayerInfo = saved_link->pNext;
                    r = create(pd, ci, a, out);
                } else if (r != VK_SUCCESS) {
                    Ev("FSR4: vkCreateDevice with FP8 extensions/features failed (%d); "
                       "retrying unmodified -> passthrough to native FSR 3",
                       static_cast<int>(r));
                    g_f4.status_reason = "vkCreateDevice with FP8 features failed";
                    chain->u.pLayerInfo = saved_link->pNext;
                    r = create(pd, ci, a, out);
                } else if (!g_ffx.VerifyFp8Provider(g_instance, gipa, pd, *out, gdpa, err)) {
                    g_f4.status_reason = err;
                    Ev("FSR4: FP8 provider verification failed (%s) -> passthrough to native FSR 3",
                       err.c_str());
                } else {
                    fp8_ready = true;
                    enable_auto_exp = support.enable_compute_derivatives;
                    g_f4.status_reason = "FP8 active";
                    Ev("FSR4: status -> FP8 active (FSR 4.1.2 FP8 via %s)",
                       g_cfg.backend_so_path.c_str());
                }
            }
        }
    } else {
        chain->u.pLayerInfo = saved_link->pNext;
        r = create(pd, ci, a, out);
    }

    if (r != VK_SUCCESS) return r;

    auto* dev = new Dev();
    dev->gipa = gipa;
    dev->gdpa = gdpa;
    dev->fp8_device = fp8_ready;
#define X(n) dev->n = reinterpret_cast<PFN_vk##n>(gdpa(*out, "vk" #n));
    DEV_FUNCS(X)
#undef X
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_devs[Key(*out)] = dev;
    }
    g_devs_gen.fetch_add(1, std::memory_order_release);

    if (!g_cfg.inert && g_device == VK_NULL_HANDLE) {
        g_device = *out;
        g_pd = pd;
        g_f4.fp8_device_ready = fp8_ready;
        g_f4.enable_auto_exposure = enable_auto_exp;
        UpdateStatusNow(true);
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL L_CreateInstance(
    const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* a, VkInstance* out) {
    auto* chain = const_cast<VkLayerInstanceCreateInfo*>(
        reinterpret_cast<const VkLayerInstanceCreateInfo*>(ci->pNext));
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO &&
                      chain->function == VK_LAYER_LINK_INFO)) {
        chain = const_cast<VkLayerInstanceCreateInfo*>(
            reinterpret_cast<const VkLayerInstanceCreateInfo*>(chain->pNext));
    }
    if (!chain) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    auto create = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!create) return VK_ERROR_INITIALIZATION_FAILED;

    const VkResult r = create(ci, a, out);
    if (r != VK_SUCCESS) return r;

    char exe[512] = {};
    const ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n >= 0) exe[n] = '\0';

    {
        std::lock_guard<std::mutex> l(g_mutex);
        if (!g_cfg.enabled) {
            g_cfg = bng_fsr4::LoadRuntimeConfig(exe, reinterpret_cast<void*>(&L_CreateInstance));
        }
        auto* in = new Inst{gipa, reinterpret_cast<PFN_vkDestroyInstance>(gipa(*out, "vkDestroyInstance"))};
        g_insts[Key(*out)] = in;
        if (!g_instance) {
            g_instance = *out;
            g_gipa = gipa;
        }
        if (!g_cfg.inert && !g_events) {
            bng_fsr4::EnsureDirRecursive(g_cfg.cache_dir);
            g_events = std::fopen((g_cfg.cache_dir + "/events.log").c_str(), "w");
        }
    }

    if (!g_cfg.inert) {
        const uint32_t api = ci->pApplicationInfo ? ci->pApplicationInfo->apiVersion : 0;
        Ev("INSTANCE created in %s pid=%d apiVersion=%u.%u.%u",
           exe[0] ? exe : "(unknown)", static_cast<int>(getpid()),
           VK_API_VERSION_MAJOR(api), VK_API_VERSION_MINOR(api), VK_API_VERSION_PATCH(api));
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL L_DestroyInstance(VkInstance i, const VkAllocationCallbacks* a) {
    Inst* in = nullptr;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        auto it = g_insts.find(Key(i));
        if (it != g_insts.end()) {
            in = it->second;
            g_insts.erase(it);
        }
        if (i == g_instance) {
            g_instance = VK_NULL_HANDLE;
            g_gipa = nullptr;
        }
        if (g_insts.empty() && g_events) {
            std::fclose(g_events);
            g_events = nullptr;
        }
    }
    if (in && in->destroy) in->destroy(i, a);
    delete in;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL L_GetInstanceProcAddr(VkInstance i, const char* name) {
    if (!name) return nullptr;
    if (std::strcmp(name, "vkCreateInstance") == 0) return reinterpret_cast<PFN_vkVoidFunction>(L_CreateInstance);
    if (!i) return nullptr;
    if (std::strcmp(name, "vkDestroyInstance") == 0) return reinterpret_cast<PFN_vkVoidFunction>(L_DestroyInstance);
    if (std::strcmp(name, "vkCreateDevice") == 0) return reinterpret_cast<PFN_vkVoidFunction>(L_CreateDevice);
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(L_GetDeviceProcAddr);
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(L_GetInstanceProcAddr);

    Inst* in = nullptr;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        auto it = g_insts.find(Key(i));
        if (it != g_insts.end()) in = it->second;
    }
    if (!in) return nullptr;
    PFN_vkVoidFunction real = in->gipa(i, name);
    if (real) {
        if (PFN_vkVoidFunction h = FindHook(name, g_f4.fp8_device_ready)) return h;
    }
    return real;
}

} // namespace

extern "C" {

__attribute__((visibility("default")))
VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* v) {
    if (!v) return VK_ERROR_INITIALIZATION_FAILED;
    if (v->loaderLayerInterfaceVersion >= 2) {
        v->sType = LAYER_NEGOTIATE_INTERFACE_STRUCT;
        v->pNext = nullptr;
        v->pfnGetInstanceProcAddr = L_GetInstanceProcAddr;
        v->pfnGetDeviceProcAddr = L_GetDeviceProcAddr;
        v->pfnGetPhysicalDeviceProcAddr = nullptr;
    }
    if (v->loaderLayerInterfaceVersion > 2) v->loaderLayerInterfaceVersion = 2;
    return VK_SUCCESS;
}

__attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance i, const char* name) {
    return L_GetInstanceProcAddr(i, name);
}

__attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char* name) {
    return L_GetDeviceProcAddr(d, name);
}

__attribute__((visibility("default")))
VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(
    const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* a, VkInstance* i) {
    return L_CreateInstance(ci, a, i);
}

__attribute__((visibility("default")))
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(
    VkPhysicalDevice pd, const VkDeviceCreateInfo* ci, const VkAllocationCallbacks* a, VkDevice* d) {
    return L_CreateDevice(pd, ci, a, d);
}

} // extern "C"
