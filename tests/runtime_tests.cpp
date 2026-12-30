// Self-contained tests for the loader and HLE runtime (no game files needed).
// Portable tests run everywhere; ABI tests (x18 handling, thunks, setjmp) run only on arm64.
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "arch/arch.h"
#include "hle/nvn/reflection_clip.h"
#include "hle/nvn/reflection_r4.h"
#include "hle/movie_source.h"
#include "hle/nvn/async_draw_guard.h"
#include "hle/nvn.h"
#include "hle/nvn/backend.h"
#include "hle/nvn/draw_bindings.h"
#include "hle/nvn/mailbox_feedback.h"
#include "hle/nvn/geometry_spill.h"
#include "common/frame_hint.h"
#include "hle/nvn/adaptive_submit.h"
#include "hle/nvn/recorder_sleep.h"
#include "hle/nvn/gpu_speed.h"
#include "hle/nvn/depth_pass.h"
#include "platform/android/pause_state.h"
#include "hle/nvn/state.h"
#include "hle/nvn/layout.h"
#include "hle/nvn/shader/translator.h"
#include "hle/nvn/shader/shader_disk_cache.h"
#include "hle/registry.h"
#include "hle/os/os.h"
#include "loader/dynamic_thunks.h"
#include "loader/nso.h"
#include "loader/sha256.h"
#include "runtime/area.h"
#include "runtime/archive_overlay.h"
#include "runtime/mods.h"
#include "runtime/runtime.h"

static int g_failures = 0;
#include "hle/nvn/astc_encode.h"
#include "hle/nvn/flat_map.h"
#include "hle/nvn/etc_encode.h"
#include "hle/nvn/parallel.h"
#include "hle/nvn/bc_decode.h"
#include "hle/nvn/tex_disk_cache.h"
#include "runtime/cheat_vm.h"
#include "runtime/hud_markers.h"
#include "runtime/render_size.h"
#include "runtime/text_size.h"
#include "common/chip_temps.h"
#include <sys/stat.h>
#include "runtime/docked_msaa.h"
#include "runtime/docked_images.h"

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                        \
        }                                                                        \
    } while (0)

template <typename F>
F Hle(const char* mangled) {
    void* p = dsr::hle::FindFunction(mangled);
    if (!p) {
        fprintf(stderr, "  missing HLE function %s\n", mangled);
        exit(1);
    }
    return reinterpret_cast<F>(p);
}

// ---- loader ------------------------------------------------------------------------------------
static void TestLz4() {
    const uint8_t lit[] = {0x50, 'h', 'e', 'l', 'l', 'o'};
    uint8_t out[16] = {};
    CHECK(dsr::loader::Lz4DecompressBlock(lit, sizeof(lit), out, 5));
    CHECK(memcmp(out, "hello", 5) == 0);
    // "abc" + match(offset 3, length 6) -> "abcabcabc" (overlapping copy)
    const uint8_t match[] = {0x32, 'a', 'b', 'c', 0x03, 0x00};
    CHECK(dsr::loader::Lz4DecompressBlock(match, sizeof(match), out, 9));
    CHECK(memcmp(out, "abcabcabc", 9) == 0);
    // wrong output size must be rejected
    CHECK(!dsr::loader::Lz4DecompressBlock(match, sizeof(match), out, 8));
}

static void TestSha256() {
    uint8_t d[32];
    dsr::loader::Sha256(reinterpret_cast<const uint8_t*>("abc"), 3, d);
    const uint8_t expect[4] = {0xba, 0x78, 0x16, 0xbf};
    CHECK(memcmp(d, expect, 4) == 0);
    std::vector<uint8_t> big(1000, 'a');
    dsr::loader::Sha256(big.data(), big.size(), d);  // exercises the two-block tail path
    const uint8_t expect2[4] = {0x41, 0xed, 0xec, 0xe4};
    CHECK(memcmp(d, expect2, 4) == 0);
}

// ---- nn::mem::StandardAllocator ----------------------------------------------------------------
static void TestStandardAllocator() {
    using Ctor = void (*)(void*);
    using Init = void (*)(void*, void*, size_t);
    using Alloc = void* (*)(void*, size_t, size_t);
    using Free = void (*)(void*, void*);
    using FreeSize = size_t (*)(void*);
    auto ctor = Hle<Ctor>("_ZN2nn3mem17StandardAllocatorC1Ev");
    auto init = Hle<Init>("_ZN2nn3mem17StandardAllocator10InitializeEPvm");
    auto alloc = Hle<Alloc>("_ZN2nn3mem17StandardAllocator8AllocateEmm");
    auto free_ = Hle<Free>("_ZN2nn3mem17StandardAllocator4FreeEPv");
    auto free_size = Hle<FreeSize>("_ZNK2nn3mem17StandardAllocator16GetTotalFreeSizeEv");

    alignas(16) uint8_t obj[64];
    const size_t region_size = 8 << 20;
    auto* region = static_cast<uint8_t*>(malloc(region_size));
    ctor(obj);
    init(obj, region, region_size);
    const size_t initial_free = free_size(obj);

    std::mt19937 rng(1234);
    struct A { uint8_t* p; size_t n; uint8_t tag; };
    std::vector<A> live;
    for (int i = 0; i < 20000; i++) {
        if (live.empty() || rng() % 3) {
            size_t n = 1 + rng() % 4096;
            size_t align = size_t(1) << (4 + rng() % 9);  // 16..4096
            auto* p = static_cast<uint8_t*>(alloc(obj, n, align));
            if (!p) continue;
            CHECK((reinterpret_cast<uintptr_t>(p) & (align - 1)) == 0);
            CHECK(p >= region && p + n <= region + region_size);
            uint8_t tag = uint8_t(rng());
            memset(p, tag, n);
            live.push_back({p, n, tag});
        } else {
            size_t k = rng() % live.size();
            A a = live[k];
            for (size_t j = 0; j < a.n; j++)
                if (a.p[j] != a.tag) {
                    CHECK(!"allocation was overwritten");
                    break;
                }
            free_(obj, a.p);
            live[k] = live.back();
            live.pop_back();
        }
    }
    for (const A& a : live) free_(obj, a.p);
    CHECK(free_size(obj) == initial_free);  // everything coalesced back
    free(region);
}

// ---- nn::os sync primitives (operate on SDK struct layouts) ---------------------------------------
static void TestOsSync() {
    using MutexInit = void (*)(void*, bool, int);
    using MutexOp = void (*)(void*);
    auto minit = Hle<MutexInit>("_ZN2nn2os15InitializeMutexEPNS0_9MutexTypeEbi");
    auto lock = Hle<MutexOp>("_ZN2nn2os9LockMutexEPNS0_9MutexTypeE");
    auto unlock = Hle<MutexOp>("_ZN2nn2os11UnlockMutexEPNS0_9MutexTypeE");

    alignas(8) uint8_t mutex[0x20];
    minit(mutex, true, 0);
    lock(mutex);
    lock(mutex);  // recursive
    unlock(mutex);
    unlock(mutex);

    long counter = 0;
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; t++)
        ts.emplace_back([&] {
            for (int i = 0; i < 20000; i++) {
                lock(mutex);
                counter++;
                unlock(mutex);
            }
        });
    for (auto& t : ts) t.join();
    CHECK(counter == 80000);

    // Diagnostics: a thread blocked on a held mutex is listed with its wait (DumpGuestThreads must not crash).
    lock(mutex);
    std::atomic<bool> got_lock{false};
    std::thread blocked([&] {
        lock(mutex);
        got_lock = true;
        unlock(mutex);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    dsr::hle::os::DumpGuestThreads("test");
    CHECK(!got_lock);
    unlock(mutex);
    blocked.join();
    CHECK(got_lock);

    // Event: auto-clear wakes exactly one waiter per signal.
    using EventInit = void (*)(void*, bool, int);
    using EventOp = void (*)(void*);
    using EventTimed = bool (*)(void*, int64_t);
    auto einit = Hle<EventInit>("_ZN2nn2os15InitializeEventEPNS0_9EventTypeEbNS0_14EventClearModeE");
    auto signal = Hle<EventOp>("_ZN2nn2os11SignalEventEPNS0_9EventTypeE");
    auto timed = Hle<EventTimed>("_ZN2nn2os14TimedWaitEventEPNS0_9EventTypeENS_8TimeSpanE");
    alignas(8) uint8_t ev[0x28];
    einit(ev, false, 1);
    CHECK(!timed(ev, 1'000'000));
    std::thread waker([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        signal(ev);
    });
    CHECK(timed(ev, 2'000'000'000));
    CHECK(!timed(ev, 1'000'000));  // auto-cleared
    waker.join();

    // Semaphore producer/consumer.
    using SemInit = void (*)(void*, int, int);
    using SemOp = void (*)(void*);
    auto sinit = Hle<SemInit>("_ZN2nn2os19InitializeSemaphoreEPNS0_13SemaphoreTypeEii");
    auto acquire = Hle<SemOp>("_ZN2nn2os16AcquireSemaphoreEPNS0_13SemaphoreTypeE");
    auto release = Hle<SemOp>("_ZN2nn2os16ReleaseSemaphoreEPNS0_13SemaphoreTypeE");
    alignas(8) uint8_t sem[0x28];
    sinit(sem, 0, 1000);
    std::atomic<int> got{0};
    std::thread consumer([&] {
        for (int i = 0; i < 500; i++) {
            acquire(sem);
            got++;
        }
    });
    for (int i = 0; i < 500; i++) release(sem);
    consumer.join();
    CHECK(got == 500);
}

// ---- null NVN driver ---------------------------------------------------------------------------
template <typename F>
F Nvn(const char* name) {
    void* p = dsr::hle::nvn::FindNvnImpl(name);
    if (!p) {
        fprintf(stderr, "  missing NVN proc %s\n", name);
        exit(1);
    }
    return reinterpret_cast<F>(p);
}

static void TestNullNvn() {
    // Version check the game performs before anything else.
    auto get_int = Nvn<void (*)(const void*, int, int*)>("nvnDeviceGetInteger");
    int major = 0, minor = 0, ubo = 0, unknown = 1234;
    get_int(nullptr, 0, &major);
    get_int(nullptr, 1, &minor);
    get_int(nullptr, 4, &ubo);
    get_int(nullptr, 9999, &unknown);
    CHECK(major == 53 && minor > 104 && ubo == 256);
    CHECK(unknown == 1234);  // unknown queries keep the caller's default

    // Memory pool -> buffer: mapped pointer and GPU address must follow pool storage + offset.
    alignas(16) static uint8_t storage[0x4000];
    uint8_t pool_builder[64], pool[256], buf_builder[64], buf[64];
    Nvn<void (*)(void*)>("nvnMemoryPoolBuilderSetDefaults")(pool_builder);
    Nvn<void (*)(void*, void*, size_t)>("nvnMemoryPoolBuilderSetStorage")(pool_builder, storage, sizeof(storage));
    CHECK(Nvn<bool (*)(void*, const void*)>("nvnMemoryPoolInitialize")(pool, pool_builder));
    CHECK(Nvn<void* (*)(const void*)>("nvnMemoryPoolMap")(pool) == storage);
    Nvn<void (*)(void*)>("nvnBufferBuilderSetDefaults")(buf_builder);
    Nvn<void (*)(void*, const void*, int64_t, size_t)>("nvnBufferBuilderSetStorage")(buf_builder, pool, 0x100, 0x200);
    CHECK(Nvn<bool (*)(void*, const void*)>("nvnBufferInitialize")(buf, buf_builder));
    CHECK(Nvn<void* (*)(const void*)>("nvnBufferMap")(buf) == storage + 0x100);
    CHECK(Nvn<uint64_t (*)(const void*)>("nvnBufferGetAddress")(buf) == reinterpret_cast<uint64_t>(storage) + 0x100);

    // Texture builder -> texture: dimensions read back, storage estimate covers the data.
    uint8_t tb[128], tex[192];
    Nvn<void (*)(void*)>("nvnTextureBuilderSetDefaults")(tb);
    Nvn<void (*)(void*, int, int)>("nvnTextureBuilderSetSize2D")(tb, 1280, 720);
    Nvn<void (*)(void*, int)>("nvnTextureBuilderSetFormat")(tb, 37);  // RGBA8
    Nvn<void (*)(void*, int)>("nvnTextureBuilderSetLevels")(tb, 1);
    size_t sz = Nvn<size_t (*)(const void*)>("nvnTextureBuilderGetStorageSize")(tb);
    CHECK(sz >= size_t(1280) * 720 * 4);
    CHECK(Nvn<bool (*)(void*, const void*)>("nvnTextureInitialize")(tex, tb));
    CHECK(Nvn<int (*)(const void*)>("nvnTextureGetWidth")(tex) == 1280);
    CHECK(Nvn<int (*)(const void*)>("nvnTextureGetHeight")(tex) == 720);

    // Prefix fallback covers command-buffer setters; creation calls report success.
    CHECK(dsr::hle::nvn::FindNvnImpl("nvnCommandBufferSetViewport") != nullptr);
    CHECK(Nvn<bool (*)(void*, const void*)>("nvnSamplerPoolInitialize")(pool, nullptr));
}

// Command recording: what the game records must reach the backend in order, with textures resolved.
namespace {
struct RecordingBackend final : dsr::hle::nvn::Backend {
    std::vector<dsr::hle::nvn::CmdList> executed;
    int presents = 0;
    dsr::hle::nvn::TexRef last_present;
    void Execute(const dsr::hle::nvn::CmdList& c) override { executed.push_back(c); }
    void Present(const dsr::hle::nvn::TexRef& t) override {
        presents++;
        last_present = t;
    }
    const char* Name() const override { return "test"; }
};
}  // namespace

static void TestNvnCommands() {
    using namespace dsr::hle::nvn;
    RecordingBackend be;
    SetBackendForTesting(&be);

    alignas(16) static uint8_t storage[0x400000];
    uint8_t pool_builder[64], pool[256], tb[128], color[192], depth[192], cb[256], wb[64], window[128];
    Nvn<void (*)(void*)>("nvnMemoryPoolBuilderSetDefaults")(pool_builder);
    Nvn<void (*)(void*, void*, size_t)>("nvnMemoryPoolBuilderSetStorage")(pool_builder, storage, sizeof(storage));
    CHECK(Nvn<bool (*)(void*, const void*)>("nvnMemoryPoolInitialize")(pool, pool_builder));
    auto make_tex = [&](void* t, int w, int h, int fmt, int64_t off) {
        Nvn<void (*)(void*)>("nvnTextureBuilderSetDefaults")(tb);
        Nvn<void (*)(void*, int, int)>("nvnTextureBuilderSetSize2D")(tb, w, h);
        Nvn<void (*)(void*, int)>("nvnTextureBuilderSetFormat")(tb, fmt);
        Nvn<void (*)(void*, const void*, int64_t)>("nvnTextureBuilderSetStorage")(tb, pool, off);
        CHECK(Nvn<bool (*)(void*, const void*)>("nvnTextureInitialize")(t, tb));
    };
    make_tex(color, 1280, 720, 37, 0);
    make_tex(depth, 1280, 720, 53, 0x200000);

    const void* colors[1] = {color};
    const float red[4] = {1, 0, 0, 1};
    Nvn<void (*)(void*)>("nvnCommandBufferBeginRecording")(cb);
    CHECK(Nvn<bool (*)(const void*)>("nvnCommandBufferIsRecording")(cb));
    Nvn<void (*)(void*, int, const void* const*, const void* const*, const void*, const void*)>(
        "nvnCommandBufferSetRenderTargets")(cb, 1, colors, nullptr, depth, nullptr);
    Nvn<void (*)(void*, int, const float*, int)>("nvnCommandBufferClearColor")(cb, 0, red, 0xF);
    Nvn<void (*)(void*, float, bool, int, int)>("nvnCommandBufferClearDepthStencil")(cb, 1.0f, true, 0, 0xFF);
    Nvn<void (*)(void*)>("nvnCommandBufferDrawArrays")(cb);
    // The game only submits buffers that report command memory use.
    CHECK(Nvn<size_t (*)(const void*)>("nvnCommandBufferGetCommandMemoryUsed")(cb) > 0);
    uint64_t h = Nvn<uint64_t (*)(void*)>("nvnCommandBufferEndRecording")(cb);
    CHECK(h != 0);
    CHECK(!Nvn<bool (*)(const void*)>("nvnCommandBufferIsRecording")(cb));

    // A second buffer that inlines the first one.
    uint8_t cb2[256];
    Nvn<void (*)(void*)>("nvnCommandBufferBeginRecording")(cb2);
    Nvn<void (*)(void*, int, const uint64_t*)>("nvnCommandBufferCallCommands")(cb2, 1, &h);
    uint64_t h2 = Nvn<uint64_t (*)(void*)>("nvnCommandBufferEndRecording")(cb2);

    uint64_t handles[2] = {h, h2};
    Nvn<void (*)(void*, int, const uint64_t*)>("nvnQueueSubmitCommands")(nullptr, 2, handles);
    CHECK(be.executed.size() == 2);
    if (be.executed.size() == 2) {
        const CmdList& l = be.executed[0];
        CHECK(l.size() == 4);
        CHECK(l.size() == 4 && l[0].type == CmdType::SetRenderTargets && l[0].num_rt == 1);
        if (l.size() == 4 && l[0].rts && l[0].rts->size() == 2) {
            CHECK((*l[0].rts)[0].valid && (*l[0].rts)[0].tex.width == 1280 && (*l[0].rts)[0].tex.format == 37);
            CHECK((*l[0].rts)[0].addr == reinterpret_cast<uint64_t>(storage));
            CHECK((*l[0].rts)[1].addr == reinterpret_cast<uint64_t>(storage) + 0x200000 && (*l[0].rts)[1].tex.format == 53);
        } else {
            CHECK(!"render targets not captured");
        }
        float got[4];
        if (l.size() == 4) memcpy(got, l[1].color, sizeof(got));
        CHECK(l.size() == 4 && l[1].type == CmdType::ClearColor && got[0] == 1.0f && got[1] == 0.0f && l[1].mask == 0xF);
        CHECK(l.size() == 4 && l[2].type == CmdType::ClearDepthStencil && l[2].depth == 1.0f && l[2].depth_mask);
        CHECK(l.size() == 4 && l[3].type == CmdType::Draw);
        // The second list calls the first (referenced, not copied): the same four commands.
        size_t called = 0;
        dsr::hle::nvn::ForEachCmd(be.executed[1], [&](const dsr::hle::nvn::Cmd&) { called++; });
        CHECK(be.executed[1].size() == 1 && be.executed[1][0].type == CmdType::CallList && called == 4);
    }

    // Presenting window texture 0 resolves to the color texture.
    const void* wtex[2] = {color, depth};
    Nvn<void (*)(void*)>("nvnWindowBuilderSetDefaults")(wb);
    Nvn<void (*)(void*, int, const void* const*)>("nvnWindowBuilderSetTextures")(wb, 2, wtex);
    CHECK(Nvn<bool (*)(void*, const void*)>("nvnWindowInitialize")(window, wb));
    Nvn<void (*)(void*, void*, int)>("nvnQueuePresentTexture")(nullptr, window, 0);
    CHECK(be.presents == 1 && be.last_present.valid && be.last_present.addr == reinterpret_cast<uint64_t>(storage));

    // Sampler ids are per sampler pool: the same id in two pools names two samplers, and a texture handle
    // resolves its sampler in the pool the command buffer has bound (in later recordings too).
    {
        alignas(16) uint8_t sb[96], spool_a[64], spool_b[64], tpool[64], cb3[256];
        auto reg = [&](void* sp, int wrap) {
            Nvn<void (*)(void*)>("nvnSamplerBuilderSetDefaults")(sb);
            Nvn<void (*)(void*, int, int, int)>("nvnSamplerBuilderSetWrapMode")(sb, wrap, wrap, wrap);
            Nvn<void (*)(void*, int, const void*)>("nvnSamplerPoolRegisterSamplerBuilder")(sp, 5, sb);
        };
        reg(spool_a, 5);
        reg(spool_b, 7);
        Nvn<void (*)(void*, int, const void*, const void*)>("nvnTexturePoolRegisterTexture")(tpool, 300, color, nullptr);
        const uint64_t handle = (uint64_t(5) << 20) | 300;
        auto record = [&](void* sp) {
            Nvn<void (*)(void*)>("nvnCommandBufferBeginRecording")(cb3);
            if (sp) Nvn<void (*)(void*, const void*)>("nvnCommandBufferSetSamplerPool")(cb3, sp);
            Nvn<void (*)(void*, int, int, uint64_t)>("nvnCommandBufferBindTexture")(cb3, 1, 0, handle);
            return Nvn<uint64_t (*)(void*)>("nvnCommandBufferEndRecording")(cb3);
        };
        uint64_t hs[3] = {record(spool_a), record(spool_b), record(nullptr)};
        be.executed.clear();
        Nvn<void (*)(void*, int, const uint64_t*)>("nvnQueueSubmitCommands")(nullptr, 3, hs);
        auto wrap_of = [&](size_t i) {
            int w = -1, pools = 0;
            if (i < be.executed.size())
                ForEachCmd(be.executed[i], [&](const Cmd& c) {
                    if (c.type == CmdType::SetSamplerPool) pools++;
                    if (c.type == CmdType::BindTextures)
                        w = One<BoundTexture>(c).sampler.wrap[0];
                });
            return std::make_pair(w, pools);
        };
        CHECK(wrap_of(0).first == 5);
        CHECK(wrap_of(1).first == 7);
        CHECK(wrap_of(2).first == 7 && wrap_of(2).second == 1);  // pool b still bound, re-bound at the start
        CHECK(SamplerById(5, spool_a).wrap[0] == 5 && SamplerById(5, spool_b).wrap[0] == 7);
    }

    // An upload list (staging buffer -> texture) recorded at load time is still there to be called after
    // many more recordings (the engine's CPU-writable textures: the player's face).
    {
        uint8_t cb4[256], cb5[256];
        CopyRegion region{0, 0, 0, 16, 16, 1};
        Nvn<void (*)(void*)>("nvnCommandBufferBeginRecording")(cb4);
        Nvn<void (*)(void*, uint64_t, const void*, const void*, const CopyRegion*, int)>(
            "nvnCommandBufferCopyBufferToTexture")(cb4, reinterpret_cast<uint64_t>(storage) + 0x300000, color, nullptr,
                                                   &region, 0);
        const uint64_t upload = Nvn<uint64_t (*)(void*)>("nvnCommandBufferEndRecording")(cb4);
        for (int i = 0; i < 3000; i++) {
            Nvn<void (*)(void*)>("nvnCommandBufferBeginRecording")(cb5);
            Nvn<void (*)(void*)>("nvnCommandBufferDrawArrays")(cb5);
            Nvn<uint64_t (*)(void*)>("nvnCommandBufferEndRecording")(cb5);
        }
        Nvn<void (*)(void*)>("nvnCommandBufferBeginRecording")(cb5);
        Nvn<void (*)(void*, int, const uint64_t*)>("nvnCommandBufferCallCommands")(cb5, 1, &upload);
        const uint64_t frame = Nvn<uint64_t (*)(void*)>("nvnCommandBufferEndRecording")(cb5);
        be.executed.clear();
        Nvn<void (*)(void*, int, const uint64_t*)>("nvnQueueSubmitCommands")(nullptr, 1, &frame);
        int copies = 0;
        if (be.executed.size() == 1)
            ForEachCmd(be.executed[0], [&](const Cmd& c) { copies += c.type == CmdType::CopyBufferToTexture; });
        CHECK(copies == 1);
    }

    // Downsample (the multisample resolve of the game's docked mode) reaches the backend as a whole-image copy.
    {
        uint8_t resolved[192], cb6[256];
        make_tex(resolved, 1280, 720, 37, 0);
        for (const char* fn : {"nvnCommandBufferDownsample", "nvnCommandBufferTiledDownsample"}) {
            Nvn<void (*)(void*)>("nvnCommandBufferBeginRecording")(cb6);
            Nvn<void (*)(void*, const void*, const void*)>(fn)(cb6, depth, resolved);
            const uint64_t list = Nvn<uint64_t (*)(void*)>("nvnCommandBufferEndRecording")(cb6);
            be.executed.clear();
            Nvn<void (*)(void*, int, const uint64_t*)>("nvnQueueSubmitCommands")(nullptr, 1, &list);
            int copies = 0;
            if (be.executed.size() == 1)
                ForEachCmd(be.executed[0], [&](const Cmd& c) {
                    if (c.type != CmdType::CopyTexture || !c.copy) return;
                    copies += c.copy->src.addr == reinterpret_cast<uint64_t>(storage) + 0x200000 &&
                              c.copy->dst.addr == reinterpret_cast<uint64_t>(storage) && c.copy->src_region.width == 0;
                });
            CHECK(copies == 1);
        }
    }

    SetBackendForTesting(nullptr);
}

// Shader translator: a hand-assembled pass-through vertex shader and a texture * color pixel shader
// (the shape of the game's menu shaders) must translate and report their interface.
static std::vector<uint8_t> MakeShader(uint32_t sph_type, uint32_t omap, const std::vector<uint64_t>& insts) {
    std::vector<uint8_t> code(0x80, 0);
    uint32_t w0 = (sph_type << 10) | (3u << 5) | 1u;
    memcpy(&code[0x30], &w0, 4);
    memcpy(&code[0x30 + 18 * 4], &omap, 4);
    size_t n = 0;
    for (uint64_t inst : insts) {
        if (n % 4 == 0) {  // scheduling word
            uint64_t sched = 0x001f8000fc0007e0ull;
            code.insert(code.end(), reinterpret_cast<uint8_t*>(&sched), reinterpret_cast<uint8_t*>(&sched) + 8);
            n++;
        }
        code.insert(code.end(), reinterpret_cast<const uint8_t*>(&inst), reinterpret_cast<const uint8_t*>(&inst) + 8);
        n++;
    }
    return code;
}

// Tiny Maxwell encoder for tests: opcode bits + the operand fields the translator reads.
namespace enc {
constexpr uint64_t kPT = 7ull << 16, kRZ = 255;
uint64_t Ald(uint32_t d, uint32_t addr) { return (0xefd8ull << 48) | (uint64_t(addr) << 20) | (kRZ << 8) | kPT | d; }
uint64_t Ast(uint32_t s, uint32_t addr) { return (0xeff0ull << 48) | (uint64_t(addr) << 20) | (kRZ << 8) | kPT | s; }
uint64_t MovCbuf(uint32_t d, uint32_t idx, uint32_t off) {
    return (0x4c98ull << 48) | (uint64_t(idx) << 34) | (uint64_t(off / 4) << 20) | kPT | d;
}
uint64_t Ipa(uint32_t d, uint32_t attr, uint32_t mode, uint32_t mul) {
    return (0xe0ull << 56) | (uint64_t(mode) << 54) | (uint64_t(attr) << 28) | (uint64_t(mul) << 20) | (kRZ << 8) | kPT | d;
}
uint64_t Mufu(uint32_t d, uint32_t a, uint32_t op) { return (0x5080ull << 48) | (uint64_t(op) << 20) | (a << 8) | kPT | d; }
uint64_t Fmul(uint32_t d, uint32_t a, uint32_t b) { return (0x5c68ull << 48) | (uint64_t(b) << 20) | (a << 8) | kPT | d; }
uint64_t TexB(uint32_t d, uint32_t coord, uint32_t meta, uint32_t type, uint32_t mask) {
    return (0xdeb8ull << 48) | (uint64_t(mask) << 31) | (uint64_t(type) << 28) | (uint64_t(meta) << 20) |
           (coord << 8) | kPT | d;
}
constexpr uint64_t kExit = (0xe300ull << 48) | kPT | 0xf;
constexpr uint64_t kBra = (0xe240ull << 48) | kPT | 0xf;
}  // namespace enc

static void TestShaderTranslator() {
    using namespace dsr::hle::nvn::shader;
    using namespace enc;
    // Vertex: position from attribute 0, varying 0 from attribute 1.
    auto vs = MakeShader(1, 0, {Ald(0, 0x80), Ald(1, 0x84), Ald(2, 0x88), Ald(3, 0x8c), Ast(0, 0x70), Ast(1, 0x74),
                                Ast(2, 0x78), Ast(3, 0x7c), Ald(4, 0x90), Ast(4, 0x80), kExit});
    TranslateResult v = Translate(vs.data(), vs.size(), TranslateOptions{});
    if (!v.ok) fprintf(stderr, "  vertex: %s\n", v.error.c_str());
    CHECK(v.ok);
    CHECK(v.ok && v.info.stage == Stage::Vertex && v.info.input_mask == 0x3 && v.info.output_mask == 0x1);
    CHECK(v.ok && v.spirv.size() > 5 && v.spirv[0] == 0x07230203);

    // Fragment, shaped like the game's menu shader: handle from the texture table, perspective divide,
    // 2D rgba sample, multiply by the interpolated color, write render target 0.
    auto fs = MakeShader(5, 0xF, {MovCbuf(11, 13, 0x20), Ipa(10, 0x7c, 0, 255), Ipa(4, 0x80, 0, 255),
                                  Ipa(5, 0x84, 0, 255), Mufu(10, 10, 4), Fmul(4, 10, 4), Fmul(5, 10, 5),
                                  TexB(0, 4, 11, 2, 0xF), Ipa(6, 0x90, 1, 10), Fmul(0, 0, 6), kExit});
    TranslateResult f = Translate(fs.data(), fs.size(), TranslateOptions{});
    if (!f.ok) fprintf(stderr, "  fragment: %s\n", f.error.c_str());
    CHECK(f.ok);
    CHECK(f.ok && f.info.stage == Stage::Fragment && f.info.texture_mask == 0x1 && f.info.output_mask == 0x1);
    CHECK(f.ok && f.info.texture_dim[0] == TexDim::D2 && f.info.cbuf_mask == 0);  // the handle needs no buffer
    CHECK(f.ok && f.info.input_mask == 0x3);

    // The same shader filtering slot 0 itself (a format the GPU cannot filter): four point samples of level 0,
    // blended, with the image size queried.
    TranslateOptions mf;
    mf.manual_filter_mask = 1;
    TranslateResult m = Translate(fs.data(), fs.size(), mf);
    if (!m.ok) fprintf(stderr, "  fragment, filtered in the shader: %s\n", m.error.c_str());
    CHECK(m.ok && m.info.texture_mask == 0x1 && m.spirv.size() > f.spirv.size());
    auto count_op = [](const std::vector<uint32_t>& w, uint32_t op) {
        int n = 0;
        for (size_t i = 5; i < w.size() && (w[i] >> 16); i += w[i] >> 16) n += (w[i] & 0xffff) == op;
        return n;
    };
    CHECK(m.ok && count_op(m.spirv, 88 /* OpImageSampleExplicitLod */) == 4 && count_op(m.spirv, 103 /* QuerySizeLod */) == 1);
    CHECK(f.ok && count_op(f.spirv, 88) == 0);
    TranslateOptions uv;
    uv.reflection_uv = true;
    auto sampled = Translate(fs.data(), fs.size(), uv);
    CHECK(sampled.ok && sampled.info.texture_mask == f.info.texture_mask);
    CHECK(count_op(sampled.spirv, SpvOpAtomicIAdd) == 2);
    CHECK(count_op(sampled.spirv, SpvOpExecutionMode) == 2);
    CHECK(count_op(f.spirv, SpvOpAtomicIAdd) == 0);
    CHECK(Translate(fs.data(), fs.size(), TranslateOptions{}).spirv == f.spirv);
    uv.manual_filter_mask = 1;
    CHECK(!Translate(fs.data(), fs.size(), uv).ok);

    // A texture handle that does not come from the binding table is reported, not guessed.
    auto bad = MakeShader(5, 0xF, {Ipa(4, 0x80, 0, 255), TexB(0, 4, 4, 2, 0xF), kExit});
    CHECK(!Translate(bad.data(), bad.size(), TranslateOptions{}).ok);
    // Loops (backward branches) are reported, not mistranslated.
    auto br = MakeShader(5, 0xF, {Ipa(4, 0x80, 0, 255), kBra | (0xFFFFE8ull << 20), kExit});
    CHECK(!Translate(br.data(), br.size(), TranslateOptions{}).ok);
}

// Block-linear layout: exact sizes and a swizzle/deswizzle round trip over awkward sizes and mips.
static void TestBlockLinear() {
    using namespace dsr::hle::nvn;
    TextureState t;
    t.width = 1280;
    t.height = 720;
    t.format = 37;  // RGBA8: 5120-byte rows = 80 GOBs; 720 rows -> 16-GOB blocks (128 rows) x 6
    TextureLayout l = ComputeLayout(t);
    CHECK(l.levels.size() == 1 && l.levels[0].bh_log2 == 4);
    CHECK(l.total == size_t(80) * 6 * 512 * 16);

    for (auto [w, h, d, fmt, levels, target] : std::vector<std::tuple<int, int, int, int, int, int>>{
             {37, 13, 1, 37, 3, kTarget2D}, {256, 256, 1, 68, 9, kTarget2D}, {64, 64, 6, 37, 1, kTargetCubemap},
             {32, 16, 8, 41, 2, kTarget3D}, {100, 3, 4, 1, 1, kTarget2DArray}}) {
        TextureState s;
        s.width = w;
        s.height = h;
        s.depth = d;
        s.format = fmt;
        s.levels = levels;
        s.target = target;
        TextureLayout tl = ComputeLayout(s);
        std::vector<uint8_t> swz(tl.total, 0);
        for (size_t layer = 0; layer < size_t(tl.layers); layer++)
            for (const LevelLayout& lv : tl.levels) {
                const size_t n = size_t(lv.row_bytes) * lv.rows * lv.depth;
                CHECK(lv.offset + lv.size <= tl.layer_stride);
                std::vector<uint8_t> lin(n), back(n);
                for (size_t k = 0; k < n; k++) lin[k] = uint8_t(k * 131 + layer * 7 + lv.offset);
                uint8_t* base = swz.data() + layer * tl.layer_stride + lv.offset;
                SwizzleLevel(base, lin.data(), lv);
                DeswizzleLevel(back.data(), base, lv);
                CHECK(lin == back);
                // Region writes (nvnTextureWriteTexels) in two halves must give the same bytes.
                std::vector<uint8_t> by_region(lv.size + 64, 0), whole(lv.size + 64, 0);
                SwizzleLevel(whole.data(), lin.data(), lv);
                const uint32_t half = uint32_t(lv.rows / 2);
                WriteLevelRegion(by_region.data(), lv, false, 0, 0, 0, uint32_t(lv.row_bytes), half, uint32_t(lv.depth),
                                 lin.data(), size_t(lv.row_bytes), size_t(lv.row_bytes) * lv.rows);
                WriteLevelRegion(by_region.data(), lv, false, 0, half, 0, uint32_t(lv.row_bytes), uint32_t(lv.rows) - half,
                                 uint32_t(lv.depth), lin.data() + size_t(half) * lv.row_bytes, size_t(lv.row_bytes),
                                 size_t(lv.row_bytes) * lv.rows);
                CHECK(by_region == whole);
            }
    }
}

// ---- arm64 ABI glue ----------------------------------------------------------------------------
#if defined(__aarch64__)
extern "C" {
uint64_t test_guest_call_import(void* thunk, uint64_t arg);
uint64_t test_guest_sum7(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
double test_guest_fp(double, double);
int dsr_setjmp(void*) __attribute__((returns_twice));
}

static uint64_t g_seen_x18 = 0;
extern "C" uint64_t test_host_import(uint64_t a) {
    uint64_t v;
    asm volatile("mov %0, x18" : "=r"(v));
    g_seen_x18 = v;
    return a * 2;
}

static uint64_t ReadX18() {
    uint64_t v;
    asm volatile("mov %0, x18" : "=r"(v));
    return v;
}
// Loads a sentinel into x18 immediately before the call. This file is built with -ffixed-x18, so the
// compiler does not touch x18 between this and dsr_guest_call (which records it as the host value).
static void SetX18(uint64_t v) { asm volatile("mov x18, %0" ::"r"(v)); }

static void TestAbi() {
    using dsr::arch::GuestCall;
    constexpr uint64_t kSentinel = 0x5C5C5C5C12345678ull;

    // guest -> import thunk -> host: host must see its own x18 again, and get x18 back afterwards.
    void* thunk = dsr::loader::MakeDynamicThunk(reinterpret_cast<void*>(&test_host_import), 0);
    SetX18(kSentinel);
    uint64_t r = GuestCall<uint64_t>(reinterpret_cast<void*>(&test_guest_call_import), thunk, uint64_t(20));
    uint64_t after = ReadX18();
    CHECK(r == 41);
    CHECK(g_seen_x18 == kSentinel);
    CHECK(after == kSentinel);

    // Unimplemented stub returns 0 (so the guest computes 0 + 1).
    void* stub = dsr::loader::MakeDynamicThunk(dsr::arch::UnimplementedNamedEntry(),
                                               reinterpret_cast<uint64_t>("test::Unimplemented"));
    SetX18(kSentinel);
    r = GuestCall<uint64_t>(reinterpret_cast<void*>(&test_guest_call_import), stub, uint64_t(5));
    after = ReadX18();
    CHECK(r == 1);
    CHECK(after == kSentinel);

    // Argument shifting for 7 integer args (guest clobbers x18), and FP passthrough.
    SetX18(kSentinel);
    r = GuestCall<uint64_t>(reinterpret_cast<void*>(&test_guest_sum7), uint64_t(1), uint64_t(2), uint64_t(3),
                            uint64_t(4), uint64_t(5), uint64_t(6), uint64_t(7));
    after = ReadX18();
    CHECK(r == 28);
    CHECK(after == kSentinel);
    double d = GuestCall<double>(reinterpret_cast<void*>(&test_guest_fp), 1.5, 4.0);
    CHECK(d == 6.0);

    // musl-layout setjmp/longjmp.
    alignas(16) static uint8_t buf[312];
    volatile int stage = 0;
    int v = dsr_setjmp(buf);
    if (v == 0) {
        stage = 1;
        dsr_longjmp(buf, 7);
    }
    CHECK(stage == 1 && v == 7);
}
#endif

// BC -> ETC2 re-encoding (GPUs without BC): blocks decode back close to the source (spec decoder), cut-out alpha is
// kept exactly in the punch-through format (no individual mode there), and the work pool runs every task once.
// ASTC encoder tests from pull request #47 (fernanfez00).
// BC1 rewritten as ASTC 4x4 (TranscodeBc1ToAstc4x4): four-colour blocks match the BC1 decode within the
// thirds' rounding; three-colour blocks go through the encoder (cut-outs stay transparent with punch-through,
// index 3 stays opaque black without).
// FlatMap (hle/nvn/flat_map.h): growth spread over later inserts must lose nothing; Clear, Retain and replacing
// an entry that still sits in the old storage too.
static void TestFlatMap() {
    using dsr::hle::nvn::FlatMap;
    struct Big {
        uint64_t a, b;
        uint32_t c;
        bool d = false;
    };
    FlatMap<Big> m(16);
    const uint64_t N = 200000;
    for (uint64_t k = 1; k <= N; k++) {
        m.Insert(k * 7919, Big{k, k * 3, uint32_t(k), false});
        if (k % 997 == 0) {  // a replace, often of an entry still in the old storage
            m.Insert((k / 2) * 7919, Big{k / 2, 0, 1, true});
        }
    }
    CHECK(m.size() == N);
    bool ok = true;
    for (uint64_t k = 1; k <= N; k++) {
        const Big* b = m.Find(k * 7919);
        ok = ok && b && b->a == k;
    }
    CHECK(ok);
    CHECK(!m.Find(12345678901ull));
    m.Retain([](const Big& b) { return b.a % 2 == 0; });
    CHECK(m.size() == N / 2);
    CHECK(m.Find(2 * 7919) && !m.Find(3 * 7919));
    m.Clear();
    CHECK(m.size() == 0 && !m.Find(2 * 7919));
    m.Insert(5, Big{5, 0, 0, false});
    CHECK(m.size() == 1 && m.Find(5) && m.Find(5)->a == 5);
    FlatMap<std::pair<uint32_t, uint32_t>> p(8);  // not a plain value: the constructed storage
    for (uint32_t k = 1; k <= 5000; k++) p.Insert(k, {k, k + 1});
    bool ok2 = true;
    for (uint32_t k = 1; k <= 5000; k++) ok2 = ok2 && p.Find(k) && p.Find(k)->second == k + 1;
    CHECK(ok2 && p.size() == 5000);
    FlatMap<Big> copy = m;  // a copy keeps the entries
    CHECK(copy.size() == 1 && copy.Find(5));
    p = decltype(p){};
    CHECK(p.size() == 0);
}

static void TestBc1ToAstc() {
    using namespace dsr::hle::nvn;
    const int W = 37, H = 29, BXN = (W + 3) / 4, BYN = (H + 3) / 4, STRIDE = BXN + 2;  // padded source rows
    uint32_t seed = 5;
    auto rnd = [&] { return (seed = seed * 1103515245u + 12345u) >> 16; };
    std::vector<uint8_t> bc(size_t(STRIDE) * BYN * 8);
    for (int b = 0; b < STRIDE * BYN; b++) {
        uint16_t c0 = uint16_t(rnd()), c1 = uint16_t(rnd());
        if (b % 5 != 0 && c0 <= c1) std::swap(c0, c1), c0 = c0 == c1 ? uint16_t(c0 | 1) : c0, c1 = c0 == c1 ? 0 : c1;
        if (b % 5 == 0 && c0 > c1) std::swap(c0, c1);  // every fifth block: three-colour mode
        const uint32_t idx = rnd() | rnd() << 16;
        uint8_t* p = &bc[size_t(b) * 8];
        p[0] = uint8_t(c0), p[1] = uint8_t(c0 >> 8), p[2] = uint8_t(c1), p[3] = uint8_t(c1 >> 8);
        memcpy(p + 4, &idx, 4);
    }
    for (int punch = 0; punch < 2; punch++) {
        std::vector<uint8_t> out(size_t(BXN) * BYN * 16), ref(size_t(STRIDE) * 4 * size_t(BYN) * 4 * 4);
        const size_t encoded = TranscodeBc1ToAstc4x4(out.data(), bc.data(), STRIDE, BXN, BYN, punch != 0);
        CHECK(encoded > 0 && encoded < size_t(BXN) * BYN / 3);
        BcDecode(BcKind::BC1, bc.data(), STRIDE, BYN, ref.data(), STRIDE * 4, BYN * 4);
        int max4 = 0;
        bool ok = true;
        for (int by = 0; by < BYN; by++)
            for (int bx = 0; bx < BXN; bx++) {
                const uint8_t* s = &bc[(size_t(by) * STRIDE + bx) * 8];
                const bool four = (s[0] | s[1] << 8) > (s[2] | s[3] << 8);
                uint8_t d[16][4];
                ok = ok && DecodeAstc4x4Block(&out[(size_t(by) * BXN + bx) * 16], d);
                for (int t = 0; t < 16; t++) {
                    const uint8_t* r = &ref[((size_t(by) * 4 + t / 4) * STRIDE * 4 + bx * 4 + t % 4) * 4];
                    if (four) {
                        for (int c = 0; c < 3; c++) max4 = std::max(max4, std::abs(int(d[t][c]) - int(r[c])));
                        ok = ok && d[t][3] == 255;
                    } else {
                        const int ri = (s[4 + t / 4] >> (2 * (t % 4))) & 3;
                        if (ri == 3) ok = ok && (punch ? d[t][3] < 64 : d[t][3] == 255);
                    }
                }
            }
        CHECK(ok);
        CHECK(max4 <= 3);
    }
}

static void TestBc3ToAstc() {
    using namespace dsr::hle::nvn;
    const int BXN = 9, BYN = 7, STRIDE = BXN + 1;
    uint32_t seed = 9;
    auto rnd = [&] { return (seed = seed * 1103515245u + 12345u) >> 16; };
    std::vector<uint8_t> bc(size_t(STRIDE) * BYN * 16);
    std::vector<int> kind(size_t(STRIDE) * BYN);  // 0: opaque, 1: one alpha level, 2: alpha varies
    for (int b = 0; b < STRIDE * BYN; b++) {
        uint8_t* p = &bc[size_t(b) * 16];
        const int k = b % 3;
        kind[size_t(b)] = k;
        uint64_t aidx = 0;
        if (k == 0) p[0] = 255, p[1] = 255;                                  // a0 == a1 == 255: opaque
        else if (k == 1) p[0] = uint8_t(rnd()), p[1] = p[0];                 // one level
        else {
            p[0] = uint8_t(rnd() | 0x80), p[1] = uint8_t(rnd() & 0x7f);      // eight levels, all used
            for (int t = 0; t < 16; t++) aidx |= uint64_t(t & 7) << (3 * t);
        }
        if (k == 1 && b % 2) aidx = 0x249249249249ull & 0xFFFFFFFFFFFFull;   // index 1 everywhere: still one level
        for (int i = 0; i < 6; i++) p[2 + i] = uint8_t(aidx >> (8 * i));
        uint16_t c0 = uint16_t(rnd()), c1 = uint16_t(rnd());
        if (b % 4 == 0 && c0 > c1) std::swap(c0, c1);  // c0 <= c1: BC3 still decodes four colours
        const uint32_t idx = rnd() | rnd() << 16;
        p[8] = uint8_t(c0), p[9] = uint8_t(c0 >> 8), p[10] = uint8_t(c1), p[11] = uint8_t(c1 >> 8);
        memcpy(p + 12, &idx, 4);
    }
    std::vector<uint8_t> out(size_t(BXN) * BYN * 16), ref(size_t(STRIDE) * 4 * size_t(BYN) * 4 * 4);
    const size_t encoded = TranscodeBc3ToAstc4x4(out.data(), bc.data(), STRIDE, BXN, BYN);
    size_t varied = 0;
    for (int by = 0; by < BYN; by++)
        for (int bx = 0; bx < BXN; bx++) varied += kind[size_t(by) * STRIDE + bx] == 2;
    CHECK(encoded == varied);
    BcDecode(BcKind::BC3, bc.data(), STRIDE, BYN, ref.data(), STRIDE * 4, BYN * 4);
    int max_rewrite = 0, max_alpha_enc = 0;
    bool ok = true;
    for (int by = 0; by < BYN; by++)
        for (int bx = 0; bx < BXN; bx++) {
            uint8_t d[16][4];
            ok = ok && DecodeAstc4x4Block(&out[(size_t(by) * BXN + bx) * 16], d);
            const int k = kind[size_t(by) * STRIDE + bx];
            for (int t = 0; t < 16; t++) {
                const uint8_t* r = &ref[((size_t(by) * 4 + t / 4) * STRIDE * 4 + bx * 4 + t % 4) * 4];
                if (k == 2) {
                    max_alpha_enc = std::max(max_alpha_enc, std::abs(int(d[t][3]) - int(r[3])));
                    continue;
                }
                for (int c = 0; c < 3; c++) max_rewrite = std::max(max_rewrite, std::abs(int(d[t][c]) - int(r[c])));
                ok = ok && d[t][3] == r[3];  // one alpha level: exact
            }
        }
    CHECK(ok);
    CHECK(max_rewrite <= 3);
    (void)max_alpha_enc;  // blocks whose alpha varies: the encoder's (lossy) result, as with bc_astc
}

static void TestAstcEncode() {
    using namespace dsr::hle::nvn;
    CHECK(IsAstcEncodable(65) && IsAstcEncodable(72) && !IsAstcEncodable(73) && IsAstcEncodable(77) && IsAstcEncodable(78) && !IsAstcEncodable(79));
    CHECK(AstcLevelBytes(37, 29, 1) == size_t(10) * 8 * 16 && AstcLevelBytes(1, 1, 1) == 16);
    const int W = 37, H = 29;  // edges not on block boundaries
    uint32_t seed = 11;
    auto rnd = [&] { return (seed = seed * 1103515245u + 12345u) >> 16; };
    // A BC1-like picture: every block has two colours (565-expanded) and texels at 0, 1/3, 2/3, 1 between them.
    std::vector<uint8_t> pal(size_t(W) * H * 4);
    for (int by = 0; by < (H + 3) / 4; by++)
        for (int bx = 0; bx < (W + 3) / 4; bx++) {
            int c0[3], c1[3];
            for (int c = 0; c < 3; c++) {
                const int a = int(rnd() & 31), b = int(rnd() & 31);
                c0[c] = a << 3 | a >> 2;
                c1[c] = b << 3 | b >> 2;
            }
            for (int y = 0; y < 4; y++)
                for (int x = 0; x < 4; x++) {
                    const int px = bx * 4 + x, py = by * 4 + y, i = int(rnd() & 3);
                    if (px >= W || py >= H) continue;
                    uint8_t* p = &pal[(size_t(py) * W + px) * 4];
                    for (int c = 0; c < 3; c++)
                        p[c] = uint8_t(i == 0 ? c0[c] : i == 3 ? c1[c] : i == 1 ? (2 * c0[c] + c1[c]) / 3 : (c0[c] + 2 * c1[c]) / 3);
                    p[3] = 255;
                }
        }
    // A smooth picture (as most art is) with a cut-out: texels of alpha 0 (black, as BC1 decodes them) in a pattern.
    std::vector<uint8_t> cut(size_t(W) * H * 4);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint8_t* p = &cut[(size_t(y) * W + x) * 4];
            const bool hole = (x / 3 + y / 5) % 3 == 0;
            p[0] = hole ? 0 : uint8_t(x * 6 + rnd() % 9);
            p[1] = hole ? 0 : uint8_t(y * 8 + rnd() % 9);
            p[2] = hole ? 0 : uint8_t(((x ^ y) & 8) ? 220 : 30);
            p[3] = hole ? 0 : 255;
        }
    for (int run = 0; run < 4; run++) {  // runs 2, 3: the quick (preview) encode
        const int mode = run & 1;
        const bool quick = run >= 2;
        const std::vector<uint8_t>& img = mode ? cut : pal;
        const int bxn = (W + 3) / 4, byn = (H + 3) / 4;
        std::vector<uint8_t> out(AstcLevelBytes(W, H, 1));
        EncodeAstc4x4(out.data(), img.data(), W, H, 1, quick);
        double se = 0;
        long n = 0;
        int alpha_wrong = 0;
        bool understood = true;
        for (int by = 0; by < byn; by++)
            for (int bx = 0; bx < bxn; bx++) {
                uint8_t d[16][4];
                understood = understood && DecodeAstc4x4Block(&out[(size_t(by) * bxn + bx) * 16], d);
                for (int y = 0; y < 4; y++)
                    for (int x = 0; x < 4; x++) {
                        const int sx = bx * 4 + x, sy = by * 4 + y;
                        if (sx >= W || sy >= H) continue;
                        const uint8_t* p = &img[(size_t(sy) * W + sx) * 4];
                        const uint8_t* q = d[y * 4 + x];
                        if ((p[3] >= 128) != (q[3] >= 128)) alpha_wrong++;
                        if (p[3] >= 128)
                            for (int c = 0; c < 3; c++) {
                                const double e = double(q[c]) - p[c];
                                se += e * e;
                                n++;
                            }
                    }
            }
        CHECK(understood);
        CHECK(alpha_wrong == 0);
        CHECK(n > 0 && se / n < (mode ? 40.0 * 40.0 / 4 : 4.0 * 4.0) * (quick ? 3 : 1));  // palettes: PSNR ~36 dB; noisy cut-out picture: ~28 dB
    }
}

// ASTC 6x6 / 8x8 and BC5 as luminance + alpha (settings astc_block, bc5_astc): every block is one this file's decoder
// understands, sizes are as many bytes as 16 per block, and the pictures come back close to the source.
static void TestAstcBlockSizes() {
    using namespace dsr::hle::nvn;
    CHECK(AstcBlockDim(6) == 6 && AstcBlockDim(8) == 8 && AstcBlockDim(5) == 4 && AstcBlockDim(0) == 4);
    CHECK(AstcLevelBytes(37, 29, 1, 6) == size_t(7) * 5 * 16 && AstcLevelBytes(37, 29, 1, 8) == size_t(5) * 4 * 16);
    CHECK(IsAstcLaEncodable(75) && !IsAstcLaEncodable(76) && !IsAstcLaEncodable(73));
    const int W = 61, H = 45;
    std::vector<uint8_t> rgba(size_t(W) * H * 4), rg(size_t(W) * H * 2);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint8_t* p = &rgba[(size_t(y) * W + x) * 4];
            p[0] = uint8_t(x * 4);
            p[1] = uint8_t(y * 5);
            p[2] = uint8_t(100 + ((x + y) & 7));
            p[3] = 255;
            rg[(size_t(y) * W + x) * 2] = uint8_t(128 + 100 * std::sin(x * 0.2) * std::cos(y * 0.15));
            rg[(size_t(y) * W + x) * 2 + 1] = uint8_t(128 + 100 * std::cos(x * 0.1 + y * 0.12));
        }
    for (int bw : {4, 6, 8}) {
        const int bxn = (W + bw - 1) / bw, byn = (H + bw - 1) / bw;
        for (int la = 0; la < 2; la++) {
            std::vector<uint8_t> out(AstcLevelBytes(W, H, 1, bw));
            if (la) EncodeAstcLA(out.data(), rg.data(), W, H, 1, bw);
            else EncodeAstc(out.data(), rgba.data(), W, H, 1, bw);
            double se = 0, n = 0;
            bool understood = true;
            for (int by = 0; by < byn; by++)
                for (int bx = 0; bx < bxn; bx++) {
                    uint8_t d[64][4];
                    understood = understood && DecodeAstcBlock(&out[(size_t(by) * bxn + bx) * 16], bw, d);
                    for (int y = 0; y < bw; y++)
                        for (int x = 0; x < bw; x++) {
                            const int sx = bx * bw + x, sy = by * bw + y;
                            if (sx >= W || sy >= H) continue;
                            for (int c = 0; c < (la ? 2 : 3); c++) {
                                const double e = double(d[y * bw + x][la ? (c ? 3 : 0) : c]) - (la ? rg[(size_t(sy) * W + sx) * 2 + c] : rgba[(size_t(sy) * W + sx) * 4 + c]);
                                se += e * e;
                                n++;
                            }
                        }
                }
            CHECK(understood);
            CHECK(n > 0 && se / n < 20.0 * 20.0);  // smooth pictures: well above 22 dB even in 8x8 blocks
        }
    }
}

static void TestEtcEncode() {
    using namespace dsr::hle::nvn;
    const int W = 37, H = 29;  // edges not on block boundaries
    std::vector<uint8_t> img(size_t(W) * H * 4);
    uint32_t seed = 7;
    auto rnd = [&] { return (seed = seed * 1103515245u + 12345u) >> 16; };
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint8_t* p = &img[(size_t(y) * W + x) * 4];
            p[0] = uint8_t(x * 6 + rnd() % 9);
            p[1] = uint8_t(y * 8 + rnd() % 9);
            p[2] = uint8_t(((x ^ y) & 8) ? 220 : 30);
            p[3] = ((x / 3 + y / 5) % 3 == 0) ? 0 : 255;
        }
    for (int mode = 0; mode < 6; mode++) {  // 3..5: the quick (preview) encode
        const bool punch = mode % 3 == 1, rgba = mode % 3 == 2, quick = mode >= 3;
        const int bpb = rgba ? 16 : 8, bxn = (W + 3) / 4, byn = (H + 3) / 4;
        std::vector<uint8_t> out(size_t(bxn) * byn * bpb);
        CHECK(out.size() == (rgba ? EtcRgba8LevelBytes(W, H, 1) : EtcLevelBytes(W, H, 1)));
        if (rgba)
            EncodeEtc2Rgba8(out.data(), img.data(), W, H, 1, quick);
        else
            EncodeEtc2Rgb(out.data(), img.data(), W, H, 1, punch, quick);
        double se = 0;
        long n = 0;
        int alpha_wrong = 0;
        for (int by = 0; by < byn; by++)
            for (int bx = 0; bx < bxn; bx++) {
                const uint8_t* b = &out[(size_t(by) * bxn + bx) * bpb];
                uint8_t d[16][4], a[16];
                DecodeEtc2RgbBlock(rgba ? b + 8 : b, punch, d);
                if (rgba) DecodeEacAlphaBlock(b, a);
                for (int y = 0; y < 4; y++)
                    for (int x = 0; x < 4; x++) {
                        const int sx = bx * 4 + x, sy = by * 4 + y;
                        if (sx >= W || sy >= H) continue;
                        const uint8_t* p = &img[(size_t(sy) * W + sx) * 4];
                        const uint8_t* q = d[y * 4 + x];
                        const int src_a = (punch || rgba) ? p[3] : 255, dec_a = rgba ? a[y * 4 + x] : q[3];
                        if ((src_a >= 128) != (dec_a >= 128)) alpha_wrong++;
                        if (src_a >= 128)
                            for (int c = 0; c < 3; c++) {
                                const double e = double(q[c]) - p[c];
                                se += e * e;
                                n++;
                            }
                    }
            }
        CHECK(alpha_wrong == 0);
        // PSNR above ~28 dB on this noisy, hard-edged picture (quick: ~24 dB)
        CHECK(n > 0 && se / n < (quick ? 64.0 * 64.0 / 4 : 40.0 * 40.0 / 4));
    }
    std::vector<int> hits(1000);
    WorkPool::Get().Run(hits.size(), [&](size_t i) { hits[i]++; });
    bool once = true;
    for (int h : hits) once = once && h == 1;
    CHECK(once);
}

// Cheat codes (Atmosphère format): parsing and the machine, on a fake memory with main at 0x1000 and the heap at
// 0x100000.
namespace {
class FakeMemory final : public dsr::cheats::Memory {
public:
    std::vector<uint8_t> main = std::vector<uint8_t>(0x1000), heap = std::vector<uint8_t>(0x1000);
    uint64_t RegionBase(int r) override { return r == 0 ? 0x1000 : r == 1 ? 0x100000 : 0; }
    uint8_t* At(uint64_t a, size_t n) {
        if (a >= 0x1000 && a + n <= 0x2000) return &main[a - 0x1000];
        if (a >= 0x100000 && a + n <= 0x101000) return &heap[a - 0x100000];
        return nullptr;
    }
    bool Read(uint64_t a, void* out, size_t n) override {
        uint8_t* p = At(a, n);
        if (p) memcpy(out, p, n);
        return p != nullptr;
    }
    bool Write(uint64_t a, const void* in, size_t n) override {
        uint8_t* p = At(a, n);
        if (p) memcpy(p, in, n);
        return p != nullptr;
    }
    void Log(const std::string&) override {}
    uint32_t U32(uint64_t a) {
        uint32_t v = 0;
        Read(a, &v, 4);
        return v;
    }
};
}  // namespace

// BC7 / BC6H software decoding (pull request #94): blocks written bit by bit from the format specification
// (independently of the decoder's tables), decoded, compared with the specification's arithmetic.
struct BitWriter {
    uint8_t b[16] = {};
    int pos = 0;
    void Put(uint32_t v, int n) {
        for (int i = 0; i < n; i++, pos++)
            if ((v >> i) & 1) b[pos >> 3] |= uint8_t(1 << (pos & 7));
    }
};
static int Interp(int a, int c, int w) { return (a * (64 - w) + c * w + 32) >> 6; }
static void TestFlatMapSweep() {
    using Map = dsr::hle::nvn::FlatMap<uint64_t>;
    // At the growth threshold key 1 would migrate after the first 32 slots, undoing its update.
    Map full(128);
    for (uint64_t k = 0; k < 64; ++k) full.Insert(k, k);
    full.Insert(1, 99);
    for (uint64_t k = 64; k < 72; ++k) full.Insert(k, k);
    CHECK(full.size() == 72 && full.Find(1) && *full.Find(1) == 99);
    Map::Sweep sweep;
    const auto live = [](uint64_t v) { return v % 3 != 0; };
    // Put half a table on one chain crossing slot zero. Check every live key after each deletion.
    Map chain(32);
    uint64_t keys[16];
    int n = 0;
    for (uint64_t k = 1; n < 16; ++k) {
        if ((k * 0x9E3779B97F4A7C15ull >> 59) != 29) continue;
        keys[n] = k;
        chain.Insert(k, uint64_t(n++));
    }
    bool done = false;
    for (int step = 0; step < 100 && !done; ++step) {
        done = chain.RetainSome(sweep, 1, live);
        for (int i = 0; i < n; ++i) {
            auto* v = chain.Find(keys[i]);
            CHECK(v ? *v == uint64_t(i) : !live(i));
        }
    }
    CHECK(done && chain.size() == 10);
    // Start during a grow, force further growth between slices and replace stale keys with live values.
    Map m(1024);
    for (uint64_t k = 0; k <= 512; ++k) m.Insert(k, k);
    CHECK(!m.RetainSome(sweep, 4, live));
    for (uint64_t k = 513; k < 8192; ++k) {
        m.Insert(k, k);
        if (k % 37 == 0) m.RetainSome(sweep, 64, live);
        if (k % 3 == 0) m.Insert(k - 513, k + 1);
    }
    // A fresh pass also covers entries inserted behind the first pass.
    sweep = {};
    done = false;
    for (int step = 0; step < 10000 && !done; ++step) done = m.RetainSome(sweep, 31, live);
    CHECK(done);
    size_t count = 0;
    for (uint64_t k = 0; k < 8192; ++k) {
        const uint64_t expected = !live(k) && k + 513 < 8192 ? k + 514 : k;
        const auto* v = m.Find(k);
        if (live(expected)) ++count;
        CHECK(v ? *v == expected && live(expected) : !live(expected));
    }
    CHECK(m.size() == count);
    CHECK(!m.RetainSome(sweep, 1, live));
    m.Clear();
    m.Insert(1, 10);
    sweep = {};
    CHECK(m.RetainSome(sweep, 65536, live));
    CHECK(m.size() == 1 && m.Find(1) && *m.Find(1) == 10);
}

static void TestDockedMsaa() {
    // The setting's lookup as 1.0.0 has it (main+0x6a19c8), at other addresses.
    std::vector<uint8_t> ro(0x100);
    const char16_t name[] = u"Boost.MSAA.Enable";
    memcpy(ro.data() + 0x4c, name, sizeof(name));
    std::vector<uint32_t> text(64, 0xD503201F);
    text[10] = 0x90000001u | 2u << 5;            // adrp x1, +0x8000 (2 * 4 pages)
    text[11] = 0x91000021u | 0x4cu << 10;        // add x1, x1, #0x4c
    text[12] = 0x910023E0;                       // add x0, sp, #8
    text[13] = 0x94000100;                       // bl
    text[14] = 0x910023E1;                       // add x1, sp, #8
    text[15] = 0x52800022;                       // mov w2, #1
    auto find = [&] { return dsr::FindMsaaDefault(text.data(), text.size(), 0x1000, ro.data(), ro.size(), 0x9000); };
    CHECK(find() == 15 * 4);
    text[15] = 0x52800002;  // another default: nothing to change
    CHECK(find() == -1);
    text[15] = 0x52800022;
    ro[0x4c] = 'X';
    CHECK(find() == -1);
}

static void TestTextSize() {
    using namespace dsr;
    std::vector<uint32_t> text(64, 0xD503201F);
    CHECK(FindLetterScale(text.data(), text.size()) == -1);
    std::copy(std::begin(kLetterScaleCode), std::end(kLetterScaleCode), text.begin() + 60);
    CHECK(FindLetterScale(text.data(), text.size()) == 240);
    std::copy(std::begin(kLetterScaleCode), std::end(kLetterScaleCode), text.begin() + 7);
    CHECK(FindLetterScale(text.data(), text.size()) == -1);  // twice: not known which

    // 100% is exactly the game's own arithmetic.
    CHECK(LetterScale(24, 50, 1) == 1.0f / 50 * 24);
    CHECK(LetterScale(24, 56, 1.25f) == 1.0f / 56 * 24 * 1.25f);
}

static void TestChipTemps() {
    using namespace dsr::platform;
    for (const char* t : {"cpu-1-7", "cpuss-0", "cpu-0-0-usr", "mtktscpu", "cpu-big-core0", "BIG", "MID", "LITTLE"})
        CHECK(ChipOfZone(t) == Chip::kCpu);
    for (const char* t : {"gpuss-7", "gpu", "gpuss-0-usr", "mtktsgpu", "G3D"}) CHECK(ChipOfZone(t) == Chip::kGpu);
    for (const char* t : {"battery", "pa", "ddr", "socd", "pm8550b-bcl-lvl0", "cpu-max-step", "gpu-lowf", "ocp_gpu",
                          "VIRTUAL-SKIN-CPU", "xo-therm", "mdmss-0", "vbat"})
        CHECK(ChipOfZone(t) == Chip::kNone);
    CHECK(ZoneDegrees(56400) == 56.4f && ZoneDegrees(48) == 48 && ZoneDegrees(0) == 0 && ZoneDegrees(-40960) == 0);
    CHECK(ZoneDegrees(200000) == 0);

    char dir[] = "/tmp/dsr_zones_XXXXXX";
    CHECK(mkdtemp(dir));
    const std::string root = std::string(dir) + "/thermal_zone";
    const char* zones[][2] = {{"pa", "99000"}, {"cpu-1-0", "52800"}, {"cpu-1-5", "56400"}, {"gpuss-4", "43200"},
                              {"gpuss-5", "-273000"}, {"cpu-0-0", nullptr}, {"battery", "25000"}};
    for (int i = 0; i < 7; i++) {
        const std::string d = root + std::to_string(i);
        mkdir(d.c_str(), 0700);
        for (int k = 0; k < 2; k++)
            if (zones[i][k])
                if (FILE* f = fopen((d + (k ? "/temp" : "/type")).c_str(), "w")) {
                    fprintf(f, "%s\n", zones[i][k]);
                    fclose(f);
                }
    }
    float cpu = -1, gpu = -1;
    ChipTemps(root).Read(&cpu, &gpu);
    CHECK(cpu == 56.4f && gpu == 43.2f);
    ChipTemps(root + "_none").Read(&cpu, &gpu);
    CHECK(cpu == 0 && gpu == 0);
}

static void TestDockedImages() {
    std::vector<uint32_t> text(256, 0xD503201F);
    auto surface = [&](size_t i, uint32_t a, uint32_t b) {
        text[i] = a, text[i + 1] = b, text[i + 2] = 0x320003E4, text[i + 4] = 0xAA1F03E5;
    };
    surface(10, 0x52808702, 0x32190FE1);  // mov w2, #1080 / mov w1, #1920
    surface(30, 0x52808702, 0x32190FE1);
    surface(50, 0x5280C801, 0x52807082);  // mov w1, #1600 / mov w2, #900
    surface(70, 0x5280C801, 0x52807082);
    surface(90, 0x52808702, 0x32190FE1);
    text[120] = 0x5280A001;  // the handheld screen's width, then the docked screen's size
    text[125] = 0x52808702, text[126] = 0x32190FE1;
    text[200] = 0x52808702, text[201] = 0x32190FE1;  // another 1920x1080 (the movie player's): left alone
    auto s = dsr::FindDockedImages(text.data(), text.size(), 0x1000, 0x1000 + 120 * 4);
    CHECK(s.size() == 6);
    if (s.size() == 6) {
        CHECK(s[0].at_width == 0x1000 + 11 * 4 && s[0].at_height == 0x1000 + 10 * 4 && s[0].num == 3 && s[0].den == 2);
        CHECK(s[2].at_width == 0x1000 + 50 * 4 && s[2].width_insn == 0x5280C801 && s[2].num == 5 && s[2].den == 4);
        CHECK(s[5].at_width == 0x1000 + 126 * 4 && s[5].height_insn == 0x52808702);
    }
    text[90] = 0xD503201F;  // one missing: nothing is changed
    CHECK(dsr::FindDockedImages(text.data(), text.size(), 0x1000, 0x1000 + 120 * 4).empty());
}

static void TestRenderSize() {
    auto is = [](dsr::RenderSize r, int w, int h, int fw, int fh) {
        return r.width == w && r.height == h && r.frame_width == fw && r.frame_height == fh;
    };
    const float wide = 16.0f / 9.0f;
    CHECK(is(dsr::ComputeRenderSize(wide, 1.0f, false), 1280, 720, 1280, 720));
    CHECK(is(dsr::ComputeRenderSize(wide, 1.0f, true), 1280, 720, 1920, 1080));
    CHECK(is(dsr::ComputeRenderSize(wide, 0.75f, true), 968, 544, 1452, 816));  // heights in steps of 8
    CHECK(is(dsr::ComputeRenderSize(4.0f / 3.0f, 1.0f, true), 960, 720, 1440, 1080));
    // Wider than 16:9: handheld keeps 720 lines, docked stays within the 1920 wide frame buffers.
    CHECK(is(dsr::ComputeRenderSize(20.0f / 9.0f, 1.0f, false), 1600, 720, 1600, 720));
    CHECK(is(dsr::ComputeRenderSize(20.0f / 9.0f, 1.0f, true), 1280, 576, 1920, 864));
    // Docked on and off while playing: only with the same resolution underneath.
    for (float s : {0.4f, 0.5f, 0.75f, 1.0f}) CHECK(dsr::ComputeDockSizes(wide, s).same_base);
    CHECK(dsr::ComputeDockSizes(21.0f / 9.0f, 0.5f).same_base);
    CHECK(!dsr::ComputeDockSizes(21.0f / 9.0f, 1.0f).same_base);
}

static void TestHudMarkers() {
    CHECK(dsr::HudSiteBuilds().size() == 3);
    for (const auto& build : dsr::HudSiteBuilds())
        for (const auto& s : build.sites)
            for (int width : {512, 960, 1280, 1600, 1680, 1920}) {
                uint32_t to[3];
                s.Patched(width, to);
                const uint32_t r = s.from[0] & 31;
                // The sites load one register, used by all three instructions, in order.
                CHECK((s.from[1] & 31) == r && (s.from[1] >> 5 & 31) == r && (s.from[2] >> 5 & 31) == r);
                CHECK(s.at[0] < s.at[1] && s.at[1] < s.at[2]);
                CHECK((to[0] & 0xFFE0001F) == (0x52A00000 | r) && (to[1] & 0xFFE0001F) == (0x72800000 | r));
                const uint32_t bits = (to[0] >> 5 & 0xFFFF) << 16 | (to[1] >> 5 & 0xFFFF);
                float value;
                memcpy(&value, &bits, 4);
                CHECK(value == (s.kind == dsr::HudSite::LimitX ? 1280.0f
                                : s.kind == dsr::HudSite::LimitY ? 720.0f : width * 0.5625f));
                CHECK((to[2] & 0x3FF) == (r << 5 | (s.from[2] & 31)));
                CHECK((to[2] >> 10) == ((s.from[2] >> 24) == 0x0D ? 0x4E0C1C00u >> 10 : 0x1E270000u >> 10));
            }
}

static void TestDepthPass() {
    using dsr::hle::nvn::DepthPass;
    DepthPass images[5];
    // Reference the former per-frame serial tables even across splits and skipped frames.
    for (uint64_t frame = 0; frame < 40; ++frame) {
        uint32_t count[5] = {}, seg[5] = {};
        for (int i = 0; i < 1600; ++i) {
            const unsigned j = (i * 7 + frame) % (1 + frame % 5);
            const bool resumed = i < 400 || i % 13 == 0;
            CHECK(images[j].Count(frame) == count[j]);
            if (resumed && count[j]) seg[j] = std::min<uint32_t>(seg[j] + 1, 255);
            else {
                ++count[j];
                seg[j] = 0;
            }
            const uint64_t serial = 100 + j;
            const uint64_t ordinal = std::min<uint32_t>(count[j] - 1, 255);
            const uint64_t key = ((serial << 16) | (ordinal << 8) | seg[j]) + 1;
            CHECK(images[j].Begin(serial, frame, resumed) == key);
            CHECK(images[j].Count(frame) == count[j]);
        }
    }
    auto parked = images[0];
    CHECK(parked.Count(39) == images[0].Count(39));
    CHECK(!parked.Count(40));
    CHECK(parked.Begin(100, 42, true) == (100ull << 16) + 1);
}

static void TestGeometrySpill() {
    using dsr::hle::nvn::GeometrySpill;
    GeometrySpill spill;
    constexpr uint64_t room = GeometrySpill::kReserve + 64 + 15;
    CHECK(!spill.Try(64, room - 1));
    CHECK(!spill.Try(UINT64_MAX, room));
    CHECK(!spill.bytes);
    CHECK(spill.Try(64, room));
    CHECK(spill.Try(GeometrySpill::kLimit - 64, 48ull << 20));
    CHECK(!spill.Try(64, 48ull << 20));
    CHECK(spill.bytes == GeometrySpill::kLimit);
    spill = {};
    CHECK(spill.Try(GeometrySpill::kLimit, 48ull << 20));
}

static void TestAndroidPauseReasons() {
    using State = dsr::android::PauseState;
    using R = State::Reason;
    State state;
    CHECK(state.Set(R::Menu, false));
    CHECK(!state.Set(R::Background, false));
    CHECK(state.Set(R::Menu, true));
    CHECK(state.Set(R::Background, true));  // PAUSE
    CHECK(state.Set(R::Background, true));  // STOP
    CHECK(state.Set(R::Menu, false));       // delayed settings dismissal
    CHECK(state.Set(R::ScreenOff, true));
    CHECK(state.Set(R::Background, false));
    CHECK(!state.Set(R::ScreenOff, false));
    CHECK(state.Set(R::ScreenOff, true));   // sleep without activity pause
    CHECK(state.Set(R::Menu, true));
    CHECK(state.Set(R::ScreenOff, false));
    CHECK(state.Set(R::Background, true));
    CHECK(state.Set(R::Background, false));
    CHECK(!state.Set(R::Menu, false));
}

static void TestMailboxPredictive() {
    using dsr::hle::nvn::MailboxFeedback;
    MailboxFeedback f;
    // Two ordinary reports, both heavier than typical and finishing closer to the compositor.
    auto report = [&](uint32_t id, double gpu, double margin, int64_t start, int64_t now) {
        return f.Predict(16.7, 9, margin, false, id, gpu, 11, start, now);
    };
    CHECK(!report(1, 14, 6, 10, 50).correction_ms);
    auto s = report(2, 14, 5, 20, 60);
    CHECK(s.predicted && s.correction_ms == -1.25 && !s.error_ms);
    // Already queued reports cannot stack corrections, even once the old cooldown expires.
    for (int i = 3; i <= 6; ++i) {
        s = report(i, 14, 1, i * 10, 70);
        CHECK(s.in_flight && !s.correction_ms && !s.error_ms);
    }
    s = report(7, 14, 1, 80, 120);
    CHECK(!s.in_flight && !s.predicted && s.correction_ms == -3);
    // A sustained shift can act on the first fresh report even within three reports.
    CHECK(report(8, 14, 6, 130, 160).predicted);
    f = {};
    CHECK(!report(1, 8, 12, 10, 50).predicted);
    CHECK(!report(3, 8, 12, 30, 70).predicted);  // skipped ID breaks the trend
    CHECK(!report(4, -1, 12, 40, 80).predicted);
    CHECK(!report(5, 8, 12, 50, 90).predicted);
    s = report(6, 8, 12, 60, 100);
    CHECK(s.predicted && s.correction_ms > 0 && s.correction_ms <= 1.25);
    f = {};
    CHECK(!report(1, 14, 12, 10, 50).predicted);  // GPU and margin disagree
    CHECK(!report(2, 14, 6, 20, 60).predicted);
    CHECK(!report(3, 14, 6, 0, 70).predicted);
    CHECK(!report(4, 14, 6, 90, 80).predicted);
    CHECK(!report(5, 14, 6, 1, 400000000).predicted);
    CHECK(!f.Predict(16.7, 9, 6, true, 6, 14, 11, 400000010, 400000050).predicted);
}

static void TestMailboxFeedback() {
    dsr::hle::nvn::MailboxFeedback f;
    auto s = f.Update(16.7, 9, 10, false);
    CHECK(s.error_ms == 1 && s.correction_ms == 0 && !s.suppressed);
    s = f.Update(16.7, 9, 1, true);
    CHECK(s.correction_ms == -3 && s.error_ms == 0);
    // A batch of delayed reports must not undo or stack the first correction.
    CHECK(f.Update(16.7, 9, 1, true).suppressed);
    CHECK(f.Update(16.7, 9, 16, false).suppressed);
    CHECK(f.Update(16.7, 9, 10, false).error_ms == 0);
    CHECK(f.Update(16.7, 9, 16, false).correction_ms == 3);
    f = {};
    CHECK(f.Update(16.7, 9, 8, true).correction_ms == -1);
    f = {};
    CHECK(f.Update(16.7, 9, 2, false).correction_ms == -3);
    f = {};
    s = f.Update(8.33, 4.2, 0, true);
    CHECK(s.correction_ms < 0 && s.correction_ms >= -1.5);
}

static void TestGuestRangeCollisions() {
    using namespace dsr::hle::nvn;
    // Two disjoint pools on the same page always share a primary cache slot.
    alignas(4096) static uint8_t storage[4096];
    static uint8_t builders[2][64], pools[2][256];
    for (int i = 0; i < 2; ++i) {
        Nvn<void (*)(void*)>("nvnMemoryPoolBuilderSetDefaults")(builders[i]);
        Nvn<void (*)(void*, void*, size_t)>("nvnMemoryPoolBuilderSetStorage")(builders[i], storage + i * 2048, 1024);
        CHECK(Nvn<bool (*)(void*, const void*)>("nvnMemoryPoolInitialize")(pools[i], builders[i]));
    }
    const uint64_t a = uintptr_t(storage), b = a + 2048;
    CHECK(GuestRangeValid(a, 64));
    CHECK(GuestRangeValid(b, 64));
    TakeGuestRangeVictimHits();
    for (int i = 0; i < 1000; ++i) CHECK(GuestRangeValid((i & 1) ? b : a, 1024));
    CHECK(TakeGuestRangeVictimHits() == 1000);
    CHECK(!GuestRangeValid(a + 1023, 2));
    CHECK(!GuestRangeValid(a + 1500, 1));
    CHECK(!GuestRangeValid(a, SIZE_MAX));
    auto finalize = Nvn<void (*)(void*)>("nvnMemoryPoolFinalize");
    finalize(pools[0]);  // a is the victim
    CHECK(!GuestRangeValid(a, 64));
    CHECK(GuestRangeValid(b, 64));
    finalize(pools[1]);
    CHECK(!GuestRangeValid(b, 64));
}

// Game memory checks after pools are destroyed: only the destroyed memory stops being valid, whether the thread's
// cache entries are carried over or the pool list is rebuilt (more removals than are kept pending).
static void TestGuestRangeAfterDestroy() {
    using dsr::hle::nvn::GuestRangeValid;
    constexpr int kPools = 80;
    constexpr size_t kSize = 0x1000;
    alignas(4096) static uint8_t storage[kPools * kSize];
    static uint8_t builders[kPools][64], pools[kPools][256];
    for (int i = 0; i < kPools; i++) {
        Nvn<void (*)(void*)>("nvnMemoryPoolBuilderSetDefaults")(builders[i]);
        Nvn<void (*)(void*, void*, size_t)>("nvnMemoryPoolBuilderSetStorage")(builders[i], storage + i * kSize, kSize);
        CHECK(Nvn<bool (*)(void*, const void*)>("nvnMemoryPoolInitialize")(pools[i], builders[i]));
    }
    auto at = [&](int i, size_t off = 0) { return uint64_t(reinterpret_cast<uintptr_t>(storage + i * kSize + off)); };
    // Fill the cache with the whole block, then destroy pool 10.
    for (int i = 0; i < kPools; i++) CHECK(GuestRangeValid(at(i, 16), 64));
    CHECK(GuestRangeValid(at(0), kPools * kSize));
    auto finalize = Nvn<void (*)(void*)>("nvnMemoryPoolFinalize");
    finalize(pools[10]);
    CHECK(GuestRangeValid(at(9, 16), 64));
    CHECK(GuestRangeValid(at(11, 16), 64));
    CHECK(!GuestRangeValid(at(10, 16), 64));
    CHECK(!GuestRangeValid(at(9, 16), kSize));  // runs into the destroyed pool
    CHECK(GuestRangeValid(at(30, 16), 64));
    CHECK(GuestRangeValid(at(11), (kPools - 11) * kSize));
    // Many more destroyed at once than are kept pending: the list is rebuilt.
    for (int i = 20; i < kPools; i += 1)
        if (i != 70) finalize(pools[i]);
    CHECK(!GuestRangeValid(at(30, 16), 64));
    CHECK(GuestRangeValid(at(70, 16), 64));
    CHECK(GuestRangeValid(at(15, 16), 64));
    CHECK(!GuestRangeValid(at(69, 16), 64));
    finalize(pools[70]);
    CHECK(!GuestRangeValid(at(70, 16), 64));
    for (int i = 0; i < 20; i++)
        if (i != 10) finalize(pools[i]);
    CHECK(!GuestRangeValid(at(0, 16), 64));
}

// The row-copy BcDecode against the earlier texel-by-texel one: random blocks of every kind, sizes with and without
// edge blocks.
static void TestBcDecodeRows() {
    using dsr::hle::nvn::BcKind;
    uint32_t seed = 12345;
    auto rnd = [&] {
        seed = seed * 1664525u + 1013904223u;
        return uint8_t(seed >> 24);
    };
    const BcKind kinds[] = {BcKind::BC1, BcKind::BC2, BcKind::BC3, BcKind::BC4U, BcKind::BC4S, BcKind::BC5U,
                            BcKind::BC5S, BcKind::BC6H_U, BcKind::BC6H_S, BcKind::BC7};
    const int sizes[][2] = {{4, 4}, {16, 8}, {13, 7}, {1, 1}, {5, 9}, {64, 3}};
    for (BcKind k : kinds)
        for (auto& sz : sizes) {
            const int w = sz[0], h = sz[1], bx = (w + 3) / 4, by = (h + 3) / 4;
            const int bb = (k == BcKind::BC1 || k == BcKind::BC4U || k == BcKind::BC4S) ? 8 : 16;
            std::vector<uint8_t> blocks(size_t(bx) * by * bb);
            for (auto& v : blocks) v = rnd();
            const size_t n = size_t(w) * h * dsr::hle::nvn::BcDecodedBytes(k);
            std::vector<uint8_t> a(n + 64, 0xAB), b(n + 64, 0xAB);
            dsr::hle::nvn::BcDecode(k, blocks.data(), bx, by, a.data(), w, h);
            dsr::hle::nvn::BcDecodeReference(k, blocks.data(), bx, by, b.data(), w, h);
            CHECK(a == b);  // the same texels, and nothing written past the image
        }
}
static void TestBc7Bc6h() {
    using dsr::hle::nvn::BcDecode;
    using dsr::hle::nvn::BcKind;
    static const int kW2[4] = {0, 21, 43, 64}, kW3[8] = {0, 9, 18, 27, 37, 46, 55, 64},
                     kW4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    uint8_t out[16 * 8];
    // BC7 mode 6: one subset, RGBA 7 bits + a p-bit per endpoint, 4-bit indices (texel 0: 3 bits).
    {
        const int e0[4] = {10, 100, 50, 127}, e1[4] = {120, 5, 90, 64}, p0 = 1, p1 = 0;
        BitWriter w;
        w.Put(1u << 6, 7);
        for (int c = 0; c < 4; c++) {
            w.Put(uint32_t(e0[c]), 7);
            w.Put(uint32_t(e1[c]), 7);
        }
        w.Put(p0, 1);
        w.Put(p1, 1);
        int idx[16];
        for (int i = 0; i < 16; i++) idx[i] = i == 0 ? 5 : (i * 7) & 15;
        for (int i = 0; i < 16; i++) w.Put(uint32_t(idx[i]), i == 0 ? 3 : 4);
        CHECK(w.pos == 128);
        BcDecode(BcKind::BC7, w.b, 1, 1, out, 4, 4);
        bool ok = true;
        for (int i = 0; i < 16; i++)
            for (int c = 0; c < 4; c++)
                ok &= out[i * 4 + c] == Interp(e0[c] << 1 | p0, e1[c] << 1 | p1, kW4[idx[i]]);
        CHECK(ok);
    }
    // BC7 mode 5: rotation 0, RGB 7 bits (expanded), alpha 8 bits, separate 2-bit colour and alpha indices.
    {
        const int e0[3] = {3, 64, 127}, e1[3] = {90, 0, 33}, a0 = 200, a1 = 17;
        BitWriter w;
        w.Put(1u << 5, 6);
        w.Put(0, 2);
        for (int c = 0; c < 3; c++) {
            w.Put(uint32_t(e0[c]), 7);
            w.Put(uint32_t(e1[c]), 7);
        }
        w.Put(a0, 8);
        w.Put(a1, 8);
        int ci[16], ai[16];
        for (int i = 0; i < 16; i++) ci[i] = i == 0 ? 1 : i & 3, ai[i] = i == 0 ? 0 : (3 - (i & 3));
        for (int i = 0; i < 16; i++) w.Put(uint32_t(ci[i]), i == 0 ? 1 : 2);
        for (int i = 0; i < 16; i++) w.Put(uint32_t(ai[i]), i == 0 ? 1 : 2);
        CHECK(w.pos == 128);
        BcDecode(BcKind::BC7, w.b, 1, 1, out, 4, 4);
        auto x7 = [](int v) { return v << 1 | v >> 6; };
        bool ok = true;
        for (int i = 0; i < 16; i++) {
            for (int c = 0; c < 3; c++) ok &= out[i * 4 + c] == Interp(x7(e0[c]), x7(e1[c]), kW2[ci[i]]);
            ok &= out[i * 4 + 3] == Interp(a0, a1, kW2[ai[i]]);
        }
        CHECK(ok);
    }
    // BC7 mode 1, partition 0 (texels in columns 2-3 are subset 1; anchors 0 and 15): RGB 6 bits + a shared
    // p-bit per subset, 3-bit indices.
    {
        const int e[4][3] = {{1, 20, 63}, {40, 33, 0}, {63, 10, 5}, {7, 50, 31}}, pb[2] = {1, 0};
        BitWriter w;
        w.Put(1u << 1, 2);
        w.Put(0, 6);
        for (int c = 0; c < 3; c++)
            for (int k = 0; k < 4; k++) w.Put(uint32_t(e[k][c]), 6);
        w.Put(pb[0], 1);
        w.Put(pb[1], 1);
        int idx[16];
        for (int i = 0; i < 16; i++) idx[i] = (i == 0 || i == 15) ? 3 : (i * 3) & 7;
        for (int i = 0; i < 16; i++) w.Put(uint32_t(idx[i]), (i == 0 || i == 15) ? 2 : 3);
        CHECK(w.pos == 128);
        BcDecode(BcKind::BC7, w.b, 1, 1, out, 4, 4);
        auto ep = [&](int k, int c) {
            const int v = e[k][c] << 1 | pb[k / 2];
            return v << 1 | v >> 6;
        };
        bool ok = true;
        for (int i = 0; i < 16; i++) {
            const int s = (i & 3) >= 2;
            for (int c = 0; c < 3; c++) ok &= out[i * 4 + c] == Interp(ep(2 * s, c), ep(2 * s + 1, c), kW3[idx[i]]);
            ok &= out[i * 4 + 3] == 255;
        }
        CHECK(ok);
    }
    // BC6H unsigned, mode 11 (bits 00011): one subset, 10-bit endpoints, no delta transform, 4-bit indices.
    {
        const int e0[3] = {0, 300, 1023}, e1[3] = {512, 1, 77};
        BitWriter w;
        w.Put(0x03, 5);
        for (int c = 0; c < 3; c++) w.Put(uint32_t(e0[c]), 10);
        for (int c = 0; c < 3; c++) w.Put(uint32_t(e1[c]), 10);
        int idx[16];
        for (int i = 0; i < 16; i++) idx[i] = i == 0 ? 6 : (i * 5) & 15;
        for (int i = 0; i < 16; i++) w.Put(uint32_t(idx[i]), i == 0 ? 3 : 4);
        CHECK(w.pos == 128);
        BcDecode(BcKind::BC6H_U, w.b, 1, 1, out, 4, 4);
        auto unq = [](int v) { return v == 0 ? 0 : v == 1023 ? 0xffff : ((v << 16) + 0x8000) >> 10; };
        bool ok = true;
        for (int i = 0; i < 16; i++) {
            uint16_t h[4];
            memcpy(h, out + i * 8, 8);
            for (int c = 0; c < 3; c++) ok &= h[c] == uint16_t((Interp(unq(e0[c]), unq(e1[c]), kW4[idx[i]]) * 31) >> 6);
            ok &= h[3] == 0x3c00;
        }
        CHECK(ok);
    }
    // Reserved BC7 mode (first byte 0): transparent black, not garbage.
    {
        uint8_t z[16] = {};
        memset(out, 0xab, sizeof(out));
        BcDecode(BcKind::BC7, z, 1, 1, out, 4, 4);
        bool ok = true;
        for (int i = 0; i < 64; i++) ok &= out[i] == 0;
        CHECK(ok);
    }
}

static void TestTexDiskCache() {
    using dsr::hle::nvn::TexDiskCache;
    char tmpl[] = "/tmp/dsr_tex_cache_XXXXXX";
    const char* dir = mkdtemp(tmpl);
    CHECK(dir != nullptr);
    if (!dir) return;
    const std::string d = dir;
    std::mt19937 rng(1234);
    struct Level { uint64_t key, tag; std::vector<uint8_t> data; };
    std::vector<Level> levels;
    for (int i = 0; i < 200; i++) {
        Level l;
        l.key = (uint64_t(rng()) << 32 | rng()) | 1;
        l.tag = uint64_t(rng()) << 32 | rng();
        l.data.resize(8 + rng() % 5000);
        for (auto& b : l.data) b = uint8_t(rng());
        levels.push_back(std::move(l));
    }
    {   // store, read back
        TexDiskCache c;
        c.Open(d, 64u << 20);
        CHECK(c.Enabled());
        for (auto& l : levels) c.Store(l.key, l.tag, l.data.data(), l.data.size());
        c.Flush();
        bool all = true;
        for (auto& l : levels) {
            std::vector<uint8_t> out(l.data.size());
            all = all && c.Lookup(l.key, l.tag, out.data(), out.size()) && out == l.data;
        }
        CHECK(all);
        std::vector<uint8_t> out(levels[0].data.size());
        CHECK(!c.Lookup(levels[0].key, levels[0].tag ^ 1, out.data(), out.size()));      // other source blocks
        CHECK(!c.Lookup(levels[0].key, levels[0].tag, out.data(), out.size() - 1));      // other size
        CHECK(!c.Lookup(0x1234567, levels[0].tag, out.data(), out.size()));              // unknown key
        CHECK(c.GetStats().entries == levels.size());
    }
    {   // a new run (new instance) finds everything again
        TexDiskCache c;
        c.Open(d, 64u << 20);
        bool all = true;
        for (auto& l : levels) {
            std::vector<uint8_t> out(l.data.size());
            all = all && c.Lookup(l.key, l.tag, out.data(), out.size()) && out == l.data;
        }
        CHECK(all);
        // storing the same level again does not grow the files
        const uint64_t before = c.GetStats().data_bytes;
        for (auto& l : levels) c.Store(l.key, l.tag, l.data.data(), l.data.size());
        c.Flush();
        CHECK(c.GetStats().data_bytes == before);
    }
    {   // a flipped byte in the data file is a miss, not a wrong texture
        FILE* f = fopen((d + "/tex_cache.dat").c_str(), "r+b");
        CHECK(f != nullptr);
        if (f) {
            fseek(f, 3, SEEK_SET);   // inside the first stored level
            int b = fgetc(f);
            fseek(f, 3, SEEK_SET);
            fputc(b ^ 0xff, f);
            fclose(f);
        }
        TexDiskCache c;
        c.Open(d, 64u << 20);
        std::vector<uint8_t> out(levels[0].data.size());
        CHECK(!c.Lookup(levels[0].key, levels[0].tag, out.data(), out.size()));
        CHECK(c.GetStats().corrupt == 1);
        std::vector<uint8_t> out1(levels[1].data.size());
        CHECK(c.Lookup(levels[1].key, levels[1].tag, out1.data(), out1.size()) && out1 == levels[1].data);
    }
    {   // a half-written index entry and a data file cut short: loads what is intact
        FILE* f = fopen((d + "/tex_cache.idx").c_str(), "ab");
        CHECK(f != nullptr);
        if (f) { const char junk[17] = {1}; fwrite(junk, 1, sizeof(junk), f); fclose(f); }
        CHECK(truncate((d + "/tex_cache.dat").c_str(), 4000) == 0);
        TexDiskCache c;
        c.Open(d, 64u << 20);
        const auto s = c.GetStats();
        CHECK(s.entries > 0 && s.entries < levels.size());
        struct stat st {};
        CHECK(stat((d + "/tex_cache.idx").c_str(), &st) == 0 && (st.st_size - 16) % 40 == 0);
        bool intact = true;
        for (auto& l : levels) {   // whatever the index still lists is correct
            std::vector<uint8_t> out(l.data.size());
            if (c.Lookup(l.key, l.tag, out.data(), out.size())) intact = intact && out == l.data;
        }
        CHECK(intact);
    }
    {   // another codec revision: the old contents are discarded
        FILE* f = fopen((d + "/tex_cache.idx").c_str(), "r+b");
        CHECK(f != nullptr);
        if (f) { fseek(f, 8, SEEK_SET); uint32_t rev = TexDiskCache::kCodecRevision + 1; fwrite(&rev, 4, 1, f); fclose(f); }
        TexDiskCache c;
        c.Open(d, 64u << 20);
        CHECK(c.GetStats().entries == 0 && c.GetStats().data_bytes == 0);
    }
    {   // size limit: levels beyond it are dropped, and what fit is still readable
        TexDiskCache c;
        c.Open(d, 20000);
        for (auto& l : levels) c.Store(l.key, l.tag, l.data.data(), l.data.size());
        c.Flush();
        const auto s = c.GetStats();
        CHECK(s.data_bytes <= 20000 && s.dropped > 0 && s.entries > 0);
    }
    {   // several threads storing and reading at once
        TexDiskCache c;
        c.Open(d + "/missing_dir", 1u << 20);   // cannot be opened: stays off, calls are harmless
        CHECK(!c.Enabled());
        CHECK(!c.Lookup(1, 2, nullptr, 0));
        c.Store(1, 2, nullptr, 0);
        TexDiskCache c2;
        c2.Open(d, 64u << 20);
        std::atomic<int> bad{0};
        std::vector<std::thread> ts;
        for (int t = 0; t < 4; t++)
            ts.emplace_back([&, t] {
                for (size_t i = size_t(t); i < levels.size(); i += 4) {
                    auto& l = levels[i];
                    c2.Store(l.key, l.tag, l.data.data(), l.data.size());
                    std::vector<uint8_t> out(l.data.size());
                    if (c2.Lookup(l.key, l.tag, out.data(), out.size()) && out != l.data) bad++;
                }
            });
        for (auto& t : ts) t.join();
        c2.Flush();
        CHECK(bad == 0);
        for (auto& l : levels) {
            std::vector<uint8_t> out(l.data.size());
            CHECK(c2.Lookup(l.key, l.tag, out.data(), out.size()) && out == l.data);
        }
    }
    unlink((d + "/tex_cache.dat").c_str());
    unlink((d + "/tex_cache.idx").c_str());
    rmdir(d.c_str());
}

static void TestCheats() {
    using namespace dsr::cheats;
    const std::string file =
        "Title line\r\n"
        "{Master}\r\n"
        "04000000 00000010 0000002A\r\n"  // main+0x10 = 42 (4 bytes)
        "\n"
        "[Pointer]\n"
        "58000000 00000100\n"            // r0 = [main+0x100] (8 bytes)
        "78000000 00000020\n"            // r0 += 0x20
        "64000000 00000000 12345678\n"   // [r0] = 0x12345678 (4 bytes)
        "[Keys]\n"
        "80000001\n"                     // if A held
        "04100000 00000008 00000001\n"   //   heap+8 = 1
        "21000000\n"                     // else
        "04100000 00000008 00000002\n"   //   heap+8 = 2
        "20000000\n"
        "[Loop] 30000000 00000003 04100000 0000000C 00000000 3100000\n"
        "[Bad]\n"
        "0400000 00000010\n";
    std::vector<Cheat> c = Parse(file);
    CHECK(c.size() == 5);
    CHECK(c[0].master && c[0].name == "Master" && c[0].error.empty() && c[0].code.size() == 3);
    CHECK(c[1].name == "Pointer" && c[1].error.empty() && c[1].code.size() == 7);
    CHECK(c[2].error.empty() && OpenBlocks(c[2].code) == 0);
    CHECK(!c[3].error.empty());  // "3100000" is 7 digits
    CHECK(!c[4].error.empty());
    CHECK(file.substr(c[1].begin, c[1].end - c[1].begin) == c[1].text && c[1].text.rfind("[Pointer]", 0) == 0);

    FakeMemory mem;
    const uint64_t ptr = 0x100100;
    memcpy(&mem.main[0x100], &ptr, 8);
    // Cheats run as one program (as on the Switch): registers carry over from one cheat to the next.
    std::vector<uint32_t> prog = c[0].code;
    prog.insert(prog.end(), c[1].code.begin(), c[1].code.end());
    Vm vm;
    CHECK(vm.Execute(prog, mem, 0, 0));
    CHECK(mem.U32(0x1010) == 42);
    CHECK(mem.U32(0x100120) == 0x12345678);
    CHECK(vm.Register(0) == 0x100120);
    CHECK(vm.Execute(c[2].code, mem, 0, 0));
    CHECK(mem.U32(0x100008) == 2);  // A not held: else branch
    CHECK(vm.Execute(c[2].code, mem, 1, 0));
    CHECK(mem.U32(0x100008) == 1);

    // Loop: heap+0x10.. 4 words = 7 via register 1 as a moving pointer (type A with increment).
    std::vector<uint32_t> loop = {0x40010000, 0x00000000, 0x00100010,  // r1 = 0x100010
                                  0x30020000, 0x00000004,              // loop r2 = 4
                                  0x40030000, 0x00000000, 0x00000007,  //   r3 = 7
                                  0xA4311000,                          //   [r1] = r3 (4 bytes), r1 += 4
                                  0x31020000};                         // end loop
    CHECK(Validate(loop).empty());
    CHECK(vm.Execute(loop, mem, 0, 0));
    for (int i = 0; i < 4; i++) CHECK(mem.U32(0x100010 + i * 4) == 7);
    CHECK(mem.U32(0x100020) == 0);

    // Register conditional (C0) against a static value, 9 arithmetic with an immediate, nested blocks.
    std::vector<uint32_t> cond = {0x40050000, 0x00000000, 0x00000005,      // r5 = 5
                                  0x94055100, 0x00000003,                  // r5 = r5 + 3 (4 bytes)
                                  0xC0455400, 0x00000008,                  // if r5 == 8
                                  0x80000002,                              //   if B held
                                  0x04100000, 0x00000030, 0x00000063,      //     heap+0x30 = 99
                                  0x20000000,
                                  0x04100000, 0x00000034, 0x00000058,      //   heap+0x34 = 88
                                  0x20000000};
    CHECK(Validate(cond).empty());
    CHECK(vm.Execute(cond, mem, 0, 0));
    CHECK(mem.U32(0x100030) == 0 && mem.U32(0x100034) == 88);
    CHECK(vm.Execute(cond, mem, 2, 0));
    CHECK(mem.U32(0x100030) == 99);

    // Outside the memory: counted, nothing breaks; an endless loop stops at the step limit.
    const size_t before = vm.failed_writes();
    CHECK(vm.Execute({0x04000000, 0x00009000, 0x00000001}, mem, 0, 0));
    CHECK(vm.failed_writes() == before + 1);
    CHECK(!vm.Execute({0x30000000, 0xFFFFFFFF, 0x31000000}, mem, 0, 0, 1000));
    CHECK(!Validate({0x04000000, 0x00000010}).empty());  // cut off
    CHECK(!Validate({0xE0000000}).empty());              // unknown type
}

// Translated shaders on disk: kept across opens, keyed, a torn last entry cut off, another build starts over.
static void TestShaderDiskCache() {
    using dsr::hle::nvn::shader::ShaderDiskCache;
    using dsr::hle::nvn::shader::TranslateResult;
    char path[] = "/tmp/dsr_shc_testXXXXXX";
    const int tfd = mkstemp(path);
    CHECK(tfd >= 0);
    close(tfd);
    ShaderDiskCache::Key k1{{1, 2, 3, 4, 5, 6, 7}}, k2{{1, 2, 3, 4, 5, 6, 8}};
    TranslateResult r;
    r.ok = true;
    r.info.instruction_count = 42;
    r.info.cbuf_mask = 5;
    r.spirv = {0x07230203, 1, 2, 3, 4};
    {
        ShaderDiskCache c;
        CHECK(c.Open(path, "abc", 0));
        TranslateResult o;
        CHECK(!c.Find(k1, &o));
        c.Add(k1, r);
        r.spirv.push_back(9);
        c.Add(k2, r);
        CHECK(c.Flush() == 2);
        CHECK(c.Find(k1, &o) && o.spirv.size() == 5 && o.info.instruction_count == 42 && o.info.cbuf_mask == 5);
    }
    {
        // A torn write after the two entries.
        FILE* f = fopen(path, "ab");
        CHECK(f);
        fwrite("\x45\x58\x48\x53garbage", 1, 11, f);
        fclose(f);
        ShaderDiskCache c;
        CHECK(c.Open(path, "abc", 0));
        CHECK(c.Entries() == 2);
        TranslateResult o;
        CHECK(c.Find(k2, &o) && o.spirv.size() == 6 && o.spirv[5] == 9);
    }
    {
        ShaderDiskCache c;
        CHECK(c.Open(path, "abd", 0));
        CHECK(c.Entries() == 0 && c.StartedOver());
    }
    unlink(path);
}

// Mods: IPS / IPS32 / .pchtxt parsing, build id matching, folder scan and order.
static void TestMods() {
    using namespace dsr::mods;
    const std::string bid = "5a797a3a5da6c4f3468cb7c84e4dde630000000000000000";
    CHECK(BuildIdMatches("5A797A3A5DA6C4F3468CB7C84E4DDE63", bid));
    CHECK(BuildIdMatches("5a797a3a5da6c4f3468cb7c84e4dde6300000000000000000000000000000000", bid));
    CHECK(!BuildIdMatches("df3766a2aaaaaaaa", bid));
    CHECK(!BuildIdMatches("5a797a3a", bid));  // too short to tell
    // IPS: one record at 0x104 (image 4), one run of 3 x 0xAA at 0x200.
    std::vector<uint8_t> ips = {'P', 'A', 'T', 'C', 'H', 0x00, 0x01, 0x04, 0x00, 0x02, 0x11, 0x22,
                                0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x03, 0xAA, 'E', 'O', 'F'};
    std::vector<BytePatch> p;
    std::string err;
    CHECK(ParseIps(ips, &p, &err));
    CHECK(p.size() == 2 && p[0].offset == 4 && p[0].bytes == std::vector<uint8_t>({0x11, 0x22}));
    CHECK(p[1].offset == 0x100 && p[1].bytes == std::vector<uint8_t>(3, 0xAA));
    std::vector<uint8_t> ips32 = {'I', 'P', 'S', '3', '2', 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x7F,
                                  'E', 'E', 'O', 'F'};
    p.clear();
    CHECK(ParseIps(ips32, &p, &err));
    CHECK(p.size() == 1 && p[0].offset == 0x100000 - 0x100 && p[0].bytes[0] == 0x7F);
    std::vector<uint8_t> bad = {'P', 'A', 'T', 'C', 'H', 0x00, 0x01};
    p.clear();
    CHECK(!ParseIps(bad, &p, &err));
    const char* pch =
        "@nsobid-5A797A3A5DA6C4F3468CB7C84E4DDE63\n"
        "@flag offset_shift 0x100\n"
        "@enabled\n"
        "00001000 1F2003D5 // nop\n"
        "@disabled\n"
        "00002000 C0035FD6\n"
        "@enabled\n"
        "00003000 \"hi\\n\"\n"
        "@stop\n"
        "00004000 00\n";
    p.clear();
    CHECK(ParsePchtxt(pch, bid, &p, &err));
    CHECK(p.size() == 2);
    CHECK(p[0].offset == 0x1000 && p[0].bytes == std::vector<uint8_t>({0x1F, 0x20, 0x03, 0xD5}));
    CHECK(p[1].offset == 0x3000 && p[1].bytes == std::vector<uint8_t>({'h', 'i', '\n'}));
    p.clear();
    CHECK(ParsePchtxt(pch, "df3766a2" + std::string(56, '1'), &p, &err) && p.empty());  // another build
    // Scan: folder layouts and order.
    char tmpl[] = "/tmp/dsr_mods_XXXXXX";
    const std::string root = mkdtemp(tmpl);
    auto mk = [&](const std::string& rel) {
        std::string cur = root;
        size_t b = 0;
        while (b < rel.size()) {
            size_t e = rel.find('/', b);
            if (e == std::string::npos) e = rel.size();
            cur += "/" + rel.substr(b, e - b);
            mkdir(cur.c_str(), 0775);
            b = e + 1;
        }
    };
    mk("B Dub/romfs/movww");
    mk("A Fix/exefs");
    mk("load/01004AB00A260800/C/romfs");
    mk("Zip/Inner/romfs");
    mk("empty/nothing");
    std::vector<Mod> m = Scan(root, "Zip/Inner|B Dub", "A Fix");
    CHECK(m.size() == 4);
    CHECK(m[0].id == "Zip/Inner" && m[1].id == "B Dub" && m[2].id == "A Fix" &&
          m[3].id == "load/01004AB00A260800/C");
    CHECK(m[0].enabled && !m[2].enabled);
    FILE* f = fopen((root + "/B Dub/romfs/movww/frpg_title.mp4").c_str(), "wb");
    CHECK(f != nullptr);
    if (f) fclose(f);
    Start(root, "", "");
    std::string host;
    CHECK(FindRom("/movww/frpg_title.mp4", &host) && host == root + "/B Dub/romfs/movww/frpg_title.mp4");
    CHECK(FindRom("MOVWW\\FRPG_TITLE.MP4", &host));  // case-insensitive fallback
    CHECK(!FindRom("movww/frpg_opening.mp4", &host));
    CHECK(RomDirs("movww").size() == 1);
    Start("", "", "");
    CHECK(!FindRom("movww/frpg_title.mp4", &host));
    std::string cmd = "rm -rf '" + root + "'";
    CHECK(system(cmd.c_str()) == 0);
}

// Single files replaced inside the game's archives, seen through the game's own file calls.
static void TestArchiveOverlay() {
    namespace ar = dsr::archive;
    char tmpl[] = "/tmp/dsr_archive_XXXXXX";
    const std::string root = mkdtemp(tmpl);
    CHECK(system(("mkdir -p '" + root + "/game' '" + root + "/lang/msg/ENGLISH' '" + root +
                  "/mods/M/romfs/MSG/english' '" + root + "/mods/M/romfs/font'").c_str()) == 0);
    auto put = [&](const std::string& rel, const std::string& text) {
        FILE* f = fopen((root + rel).c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            fwrite(text.data(), 1, text.size(), f);
            fclose(f);
        }
    };
    const char* names[3] = {"/msg/ENGLISH/item.msgbnd.dcx", "/msg/ENGLISH/menu.msgbnd.dcx", "/font/a.ccm.dcx"};
    const std::string bdt = "item-original...menu-original...font-original...";
    // Two buckets: header 32, buckets 2 x 16, entries 3 x 16.
    std::vector<uint8_t> idx(32 + 32 + 48);
    auto w32 = [&](size_t at, uint32_t v) { memcpy(&idx[at], &v, 4); };
    memcpy(&idx[0], "BHD5\xff", 5);
    w32(8, 1), w32(12, uint32_t(idx.size())), w32(16, 2), w32(24, 32);
    w32(32, 2), w32(40, 64), w32(48, 1), w32(56, 96);
    for (int i = 0; i < 3; i++) w32(64 + i * 16, ar::PathHash(names[i])), w32(68 + i * 16, 13), w32(72 + i * 16, i * 16);
    // The game's own index holds this hash for its English item text.
    CHECK(ar::PathHash(names[0]) == 0x50B424BFu);
    CHECK(ar::PathHash("msg\\English/ITEM.msgbnd.dcx") == ar::PathHash(names[0]));
    put("/game/dvdbnd1.bhd5", std::string(idx.begin(), idx.end()));
    put("/game/dvdbnd1.bdt", bdt);
    put("/lang/msg/ENGLISH/item.msgbnd.dcx", "language item");
    put("/lang/msg/ENGLISH/menu.msgbnd.dcx", std::string(9000, 'L'));
    put("/lang/msg/ENGLISH/unknown.dcx", "not in the index");
    put("/mods/M/romfs/MSG/english/item.msgbnd.dcx", "mod's item file");
    put("/mods/M/romfs/font/a.ccm.dcx", "");  // empty: refused, the game's own stays

    dsr::mods::Start(root + "/mods", "", "");
    ar::Start(root + "/game", root + "/lang");
    dsr::GetRuntime().config.game_dir = root + "/game";
    auto Find = [](const char* n) { return dsr::hle::FindFunction(n); };
    auto mount = reinterpret_cast<uint32_t (*)(const char*, void*, size_t)>(Find("_ZN2nn2fs8MountRomEPKcPvm"));
    auto unmount = reinterpret_cast<void (*)(const char*)>(Find("_ZN2nn2fs7UnmountEPKc"));
    auto open = reinterpret_cast<uint32_t (*)(void**, const char*, int)>(Find("_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci"));
    auto close = reinterpret_cast<void (*)(void*)>(Find("_ZN2nn2fs9CloseFileENS0_10FileHandleE"));
    auto read = reinterpret_cast<uint32_t (*)(void*, int64_t, void*, size_t)>(Find("_ZN2nn2fs8ReadFileENS0_10FileHandleElPvm"));
    auto readn = reinterpret_cast<uint32_t (*)(size_t*, void*, int64_t, void*, size_t)>(Find("_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvm"));
    auto size = reinterpret_cast<uint32_t (*)(int64_t*, void*)>(Find("_ZN2nn2fs11GetFileSizeEPlNS0_10FileHandleE"));
    CHECK(mount && unmount && open && close && read && readn && size);
    CHECK(mount("arctest", nullptr, 0) == 0);
    void *hi = nullptr, *hd = nullptr;
    CHECK(open(&hi, "arctest:/dvdbnd1.bhd5", 1) == 0 && open(&hd, "arctest:/dvdbnd1.bdt", 1) == 0);
    int64_t n = 0, total = 0;
    CHECK(size(&n, hi) == 0 && n == int64_t(idx.size()) && size(&total, hd) == 0 && total > int64_t(bdt.size()));
    std::vector<uint8_t> got(idx.size());
    CHECK(read(hi, 0, got.data(), got.size()) == 0);
    auto entry = [&](int i) {
        uint32_t len;
        uint64_t off;
        memcpy(&len, &got[68 + i * 16], 4);
        memcpy(&off, &got[72 + i * 16], 8);
        std::string s(len, '?');
        CHECK(off % 16 == 0 && read(hd, int64_t(off), s.data(), len) == 0);
        return s;
    };
    CHECK(entry(0) == "mod's item file");  // mods win over the language pack
    CHECK(entry(1) == std::string(9000, 'L'));
    CHECK(entry(2) == "font-original");
    // The archive itself is unchanged, and one read may cross from it into the added part.
    std::string cross(8192, '?');
    CHECK(read(hd, 0, cross.data(), cross.size()) == 0);
    CHECK(cross.compare(0, bdt.size(), bdt) == 0 && cross[bdt.size()] == 0 && cross.compare(4096, 15, "mod's item file") == 0);
    size_t part = 0;
    CHECK(readn(&part, hd, total - 10, cross.data(), 100) == 0 && part == 10);
    CHECK(readn(&part, hd, total, cross.data(), 100) == 0 && part == 0);
    CHECK(read(hd, total - 10, cross.data(), 100) != 0);
    close(hi);
    close(hd);
    // Damaged indexes are left alone.
    std::vector<std::string> applied;
    const std::vector<ar::Replacement> one = {{names[0], root + "/lang/msg/ENGLISH/item.msgbnd.dcx"}};
    for (size_t cut : {size_t(0), size_t(20), size_t(40), size_t(100)}) {
        std::vector<uint8_t> bad(idx.begin(), idx.begin() + cut);
        CHECK(!ar::Patch(&bad, 48, one, &applied));
    }
    // Nothing to replace: the game reads its own files.
    dsr::mods::Start("", "", "");
    ar::Start(root + "/game", "");
    CHECK(!ar::Find("dvdbnd1.bhd5").index && !ar::Find("dvdbnd1.bdt").extra);
    unmount("arctest");
    CHECK(system(("rm -rf '" + root + "'").c_str()) == 0);
}

static void TestAreaBackground() {
    using namespace dsr::area;
    // One representative point per asset in numerical order, including both states of shared maps.
    struct Landmark { int map; float x, y, z; };
    const Landmark landmarks[] = {
        {181, 5, 196, 6}, {102, -52, -61, 56}, {101, 3, -10, -61}, {101, -73, -44, -17},
        {101, 10, 32, 126}, {100, -120, -74, 12}, {140, -198, -215, 100}, {140, 54, -243, 123},
        {160, 155, -174, -85}, {120, 258, -3, -12}, {120, 153, -74, -191}, {150, 72, 60, 301},
        {151, 370, 117, 255}, {151, 370, 117, 255}, {110, -23, 52, 944}, {170, 378, 270, 552},
        {170, 139, 137, 825}, {151, 392, 70, 255}, {160, -50, -136, 51}, {160, -50, -136, 51},
        {160, 85, -311, 3}, {130, 44, -119, 203}, {131, 76, -214, 44}, {132, -319, -236, 122},
        {132, -388, -408, 155}, {141, 195, -267, 130}, {141, 456, -380, 169}, {180, 53, -63, 107},
        {180, 387, -118, 190}, {121, 898, -329, 452}, {121, 972, -314, 583}, {121, 844, -373, 728},
        {121, 1041, -332, 876}, {121, 863, -448, 911}, {121, 854, -577, 848}, {121, 1250, -445, 677},
    };
    std::vector<uint8_t> slot(kSize);
    auto put = [&](size_t off, uint32_t value) { std::memcpy(slot.data() + off, &value, 4); };
    CHECK(FromSlot(slot.data(), slot.size()) == 0);
    put(0x10, 0x41);
    put(0x44, 0x1f249);
    put(0x54, 0x36051);
    int id = 0;
    for (const auto& p : landmarks) {
        ++id;
        slot[0x17] = uint8_t(p.map / 10);
        slot[0x16] = uint8_t(p.map % 10);
        float pos[] = {p.x, p.y, p.z, 1.f};
        std::memcpy(slot.data() + 0x36061, pos, sizeof(pos));
        put(0x1f259 + 14 * 0x500 + 48, id == 14 ? 0x8000 : 0);
        put(0x1f259 + 15 * 0x500 + 12, id == 20 ? 0x08000000 : 0);
        CHECK(FromSlot(slot.data(), slot.size()) == id);
    }
    CHECK(FromSlot(slot.data(), 16) == 0);
    put(0x54, 0xffffffff);
    CHECK(FromSlot(slot.data(), slot.size()) == 0);
    CHECK(Scene(999, 0, 0, 0, false, false) == 0);
}

static void TestMovieSource() {
    using namespace dsr::hle::movie;
    char path[] = "/tmp/dsr_movieXXXXXX";
    const int file = mkstemp(path);
    CHECK(file >= 0);
    if (file < 0) return;
    int attempts = 0, opened = 0;
    bool reject = false;
    auto fallback = [&](int64_t* offset, int64_t* length) {
        ++opened;
        *offset = 1234;  // an uncompressed asset inside an APK
        *length = 567;
        return dup(file);
    };
    auto attach = [&](int fd, int64_t offset, int64_t length) {
        ++attempts;
        CHECK(fcntl(fd, F_GETFD) >= 0);
        CHECK((offset == 0 && length == 3) || (offset == 1234 && length == 567));
        if (reject && !offset) return false;
        close(fd);  // ownership transferred
        return true;
    };
    CHECK(OpenSource(path, fallback, attach) == Source::Fallback);  // empty
    CHECK(write(file, "mp4", 3) == 3);
    CHECK(OpenSource(path, fallback, attach) == Source::Original);
    CHECK(attempts == 2 && opened == 1);
    reject = true;
    CHECK(OpenSource(path, fallback, attach) == Source::Fallback);  // extractor rejected original
    CHECK(attempts == 4 && opened == 2);
    unlink(path);
    CHECK(OpenSource(path, fallback, attach) == Source::Fallback);  // missing
    CHECK(OpenSource(nullptr, fallback, attach) == Source::Fallback);  // unresolved mount
    CHECK(attempts == 6 && opened == 4);
    int rejected_fd = -1;
    CHECK(OpenSource(path, fallback, [&](int fd, int64_t, int64_t) {
        rejected_fd = fd;
        return false;
    }) == Source::Failed);
    CHECK(opened == 5 && rejected_fd >= 0 && fcntl(rejected_fd, F_GETFD) == -1 && errno == EBADF);
    CHECK(OpenSource(path, [](int64_t*, int64_t*) { return -1; }, attach) == Source::Failed);
    CHECK(attempts == 6);
    close(file);
}

static void TestAsyncDrawGuard() {
    using namespace dsr::hle::nvn;
    constexpr auto gpu = "Adreno (TM) 810";
    constexpr uint32_t driver = 0x8032004a;
    CHECK(UseAsyncDrawGuard(-1, true, false, gpu, driver));
    CHECK(!UseAsyncDrawGuard(-1, true, false, "Adreno (TM) 740", driver));  // Thor
    CHECK(!UseAsyncDrawGuard(-1, true, false, "Adreno (TM) 660", driver));
    CHECK(!UseAsyncDrawGuard(-1, true, false, gpu, driver + 1));
    CHECK(!UseAsyncDrawGuard(-1, true, true, gpu, driver));  // custom driver
    CHECK(!UseAsyncDrawGuard(0, true, false, gpu, driver));
    CHECK(!UseAsyncDrawGuard(1, false, false, gpu, driver));
    CHECK(UseAsyncDrawGuard(1, true, false, gpu, driver + 1));

    CHECK(ProtectColourDraw(false, true, false, true, false, false, 4));
    CHECK(ProtectColourDraw(true, true, false, false, false, false, 8));
    CHECK(!ProtectColourDraw(false, true, true, true, false, false, 4));  // blended
    CHECK(!ProtectColourDraw(false, false, false, true, true, false, 2));  // depth only
    CHECK(!ProtectColourDraw(false, true, false, true, false, true, 4));  // stencil
    CHECK(!ProtectColourDraw(false, true, false, true, false, false, 8));

    using Us = AsyncDrawBudget::Us;
    AsyncDrawBudget b;
    Us t{0}, ready_at{1400};
    auto ready = [&] { return t >= ready_at; };
    auto now = [&] { return t; };
    auto sleep = [&](Us us) { t += us; };
    CHECK(!b.Wait(1, Us{1000}, ready, now, sleep));
    CHECK(b.Wait(1, AsyncDrawBudget::kRetry, ready, now, sleep));
    CHECK(t == Us{1400});
    ready_at = Us{10000};
    CHECK(!b.Wait(1, Us{2500}, ready, now, sleep));
    CHECK(t == AsyncDrawBudget::kFrame && b.exhausted == 1);
    CHECK(!b.Wait(1, AsyncDrawBudget::kRetry, ready, now, sleep));
    CHECK(b.Wait(1, Us{1000}, [] { return true; }, now, sleep));  // ready despite no budget
    CHECK(t == AsyncDrawBudget::kFrame);
    CHECK(!b.Wait(2, Us{1000}, ready, now, [&](Us us) { t += us + Us{4000}; }));
    CHECK(b.exhausted == 2 && b.peak == Us{4100} && b.spent == Us{7600});
}

// Times from a #173 log (13:40, Turnip): full speed, held down, full speed again.
static void TestHintTimeline() {
    using namespace dsr::platform;
    HintTimeline timeline;
    FrameHint f{100, 20, 50, 15};
    int count = 0;
    HintDurations sample{};
    auto report = [&](FrameHint frame, HintDurations d) {
        CHECK(frame.start == 100);
        ++count;
        sample = d;
    };
    // Full drain in slot order, two overlapping intervals followed by a gap.
    timeline.Add({3, 140, 150, 130, true, f}, 2, report);
    timeline.Add({1, 100, 120, 110}, 2, report);
    CHECK(!count);
    timeline.Add({2, 115, 130, 120}, 2, report);
    CHECK(count == 1 && sample.cpu == 15 && sample.gpu == 80 && sample.total == 95 && sample.excluded == 15);
    CHECK(timeline.gpu_gaps.count == 2 && timeline.gpu_gaps.sum == 20);
    CHECK(timeline.submissions.count == 2 && timeline.submissions.sum == 20);
    // Missing timestamp invalidates the whole frame. Resume skips a report and resets state.
    timeline.Add({4, 0, 0, 110}, 2, report);
    timeline.Add({5, 200, 210, 120, true, f}, 2, report);
    CHECK(count == 2 && sample.total == 0 && timeline.missing == 1 && sample.reject == HintReject::Timestamp);
    timeline.Add({6, 220, 230, 130, true, {}}, 2, report);
    CHECK(count == 2);
    timeline.Add({7, 240, 245, 110, true, f}, 2, report);
    CHECK(count == 3 && sample.gpu == 10 && sample.total == 20);
    timeline.Add({8, 250, 100000250, 110, true, f}, 2, report);
    CHECK(count == 4 && sample.reject == HintReject::Excessive);
    timeline.Add({9, 610, 630, 80, true, f}, 2, report);
    CHECK(count == 5 && sample.reject == HintReject::Order);
    timeline.Add({10, 640, 650, 300000110, true, {}}, 2, report);
    CHECK(count == 5 && timeline.submissions.peak < 250000000);

    // 60 fps, 90 ms queued ahead, 38 ms of GPU work. The old 4-frame cutoff discarded this.
    HintTimeline slow;
    FrameHint game{100, 24000000, 16666666, 8000000};
    slow.Add({1, 1, 38000001, 90000100, true, game}, 1, report);
    CHECK(count == 6 && sample.cpu == 8000000 && sample.gpu == 38000000);
    CHECK(sample.total == 46000000 && sample.excluded == 82000000);
    slow.Add({2, 40000001, 50000001, 95000100}, 1, report);
    slow.Add({3, 53000001, 54000001, 96000100, true, game}, 1, report);
    CHECK(slow.boundaries == 1 && slow.long_gaps == 1);  // ignore the gap inside the frame
    slow.Add({4, 56000001, 60000001, 300000100, true, game}, 1, report);
    CHECK(sample.reject == HintReject::Stale);
    game.cpu = 0;
    slow.Add({5, 60000001, 61000001, 310000100, true, game}, 1, report);
    CHECK(sample.reject == HintReject::Clock);
}

static void TestRecorderSleep() {
    using dsr::hle::nvn::RecorderSpin;
    RecorderSpin original, adaptive;
    CHECK(original.Budget(false, true) == 60);
    CHECK(adaptive.Budget(true, true) == 15);
    for (int i = 0; i < 2; ++i) {
        original.Finish(false, false);
        adaptive.Finish(false, true);
    }
    CHECK(original.us == 60 && adaptive.us == 30);
    for (int i = 0; i < 20; ++i) {
        original.Finish(false, false);
        adaptive.Finish(false, true);
    }
    CHECK(original.us == 15 && adaptive.us == 5);
    for (int i = 0; i < 12; ++i) adaptive.Finish(true, true);
    CHECK(adaptive.us == 200 && adaptive.Budget(true, false) == 200);
    CHECK(!RecorderSpin::Pressure(false, 1000, 850, 0));
    CHECK(RecorderSpin::Pressure(false, 1000, 900, 0));
    CHECK(RecorderSpin::Pressure(true, 1000, 850, 0));
    CHECK(!RecorderSpin::Pressure(true, 1000, 810, 0));
    CHECK(!RecorderSpin::Pressure(true, 1000, 980, 2));
    CHECK(!RecorderSpin::Pressure(true, 2000, 1950, 0));
}

static void TestAdaptiveSubmit() {
    dsr::hle::nvn::AdaptiveSubmit policy;
    CHECK(!policy.CanSplit(500, 3000000, 0, true));
    policy.Update(1000, 0.7, 0.15, 40, 1);
    CHECK(policy.CanSplit(300, 0, 0, true));
    CHECK(!policy.CanSplit(160, 2000000, 0, true));
    policy.Update(1000, 0.85, 0.15, 40, 10);
    CHECK(policy.CanSplit(160, 2000000, 0, true));
    CHECK(!policy.CanSplit(159, 2000000, 0, true));
    CHECK(!policy.CanSplit(160, 1999999, 0, true));
    CHECK(!policy.CanSplit(160, 2000000, 0, false));
    CHECK(!policy.CanSplit(400, 2000000, 2, true));
    policy.Update(1000, 0.93, 0.15, 40, 20);
    CHECK(!policy.enabled);
    policy.Update(1000, 0.86, 0.15, 40, 20);
    CHECK(!policy.enabled);
    policy.Update(1000, 0.6, 0.51, 40, 20);
    CHECK(!policy.enabled);
    policy.Update(1000, 0.6, 0.12, 0, 0);
    CHECK(!policy.enabled);
    policy.Update(5000, 0.6, 0.12, 40, 20);
    CHECK(!policy.enabled);
    CHECK(!policy.TakeWake());
    policy.first_batch = true;
    CHECK(policy.TakeWake());
    CHECK(!policy.TakeWake());
}

static void TestGpuSpeed() {
    using namespace dsr::hle::nvn;
    using C = GpuSpeed::Change;
    GpuSpeed g;
    const std::string p = "no targets 242x136";
    CHECK(g.Sample(p, 0.61, 28.8, 16.7, 0) == C::None && g.speed == 0);  // nothing to compare with yet
    g = {};
    CHECK(g.Sample(p, 0.24, 12.8, 16.7, 0) == C::None);
    CHECK(g.Sample(p, 0.23, 13.0, 16.7, 10) == C::None);
    CHECK(g.Sample(p, 0.44, 12.0, 16.7, 20) == C::None && !g.suspect);  // slow with time to spare: a normal low clock
    CHECK(g.Sample(p, 0.61, 28.8, 16.7, 30) == C::None && g.suspect);
    CHECK(g.Sample(p, 0.23, 12.0, 16.7, 40) == C::None && !g.suspect);  // a single dip
    CHECK(g.Sample(p, 0.61, 28.8, 16.7, 50) == C::None);
    CHECK(g.Sample(p, 0.61, 28.8, 16.7, 60) == C::Started && g.limited && g.LimitedSeconds(60) == 10);
    CHECK(g.Sample(p, 0.60, 10.0, 16.7, 70) == C::None && g.limited);   // a light scene: still held down
    CHECK(g.Sample("no targets 160x90", 0.10, 9, 16.7, 75) == C::None && g.limited);  // another render scale
    CHECK(g.Sample(p, 0.22, 11.7, 16.7, 80) == C::Ended && g.LimitedSeconds(200) == 30 && g.episodes == 1);
    CHECK(g.Sample(p, 0, 11.7, 16.7, 90) == C::None);
}

static void TestDrawBindings() {
    dsr::hle::nvn::DrawBindings<uint32_t, uint64_t, int> state;
    struct Binding { uint32_t binding, buf; uint64_t off; };
    // Compare the result of the new range binds with individual slot updates.
    uint32_t buffers[16]{}, expected[16]{};
    uint64_t offsets[16]{}, expected_offsets[16]{};
    auto draw = [&](const Binding* inputs, uint32_t n) {
        uint32_t changes = 0, calls = 0;
        for (uint32_t i = 0; i < n; ++i) {
            auto [slot, buf, off] = inputs[i];
            if (expected[slot] != buf || expected_offsets[slot] != off) ++changes;
            expected[slot] = buf;
            expected_offsets[slot] = off;
        }
        auto saved = state.Vertices(inputs, n, [&](uint32_t first, uint32_t count, const auto* b, const auto* o) {
            ++calls;
            CHECK(count && first + count <= 16);
            for (uint32_t i = 0; i < count; ++i) {
                CHECK(buffers[first + i] != b[i] || offsets[first + i] != o[i]);
                buffers[first + i] = b[i];
                offsets[first + i] = o[i];
            }
        });
        CHECK(calls + saved == changes);
        CHECK(!memcmp(buffers, expected, sizeof buffers));
        CHECK(!memcmp(offsets, expected_offsets, sizeof offsets));
        return calls;
    };
    Binding vb[16] = {{0, 1, 0}, {1, 2, 64}, {2, 1, 128}, {15, 3, 0}};
    CHECK(draw(vb, 4) == 2);
    CHECK(draw(vb, 4) == 0);
    vb[0].off = vb[2].off = 256;
    CHECK(draw(vb, 4) == 2);  // unchanged middle slot
    std::mt19937 rng(173);
    for (int i = 0; i < 4096; ++i) {
        uint32_t n = 0;
        for (uint32_t slot = 0; slot < 16; ++slot)
            if (rng() & 1) vb[n++] = {slot, uint32_t(1 + rng() % 3), (rng() % 4) * 16};
        draw(vb, n);
    }

    uint32_t bound = 0, calls = 0;
    int format = 0;
    uint64_t base = 0;
    auto indexed = [&](uint32_t buf, uint64_t off, int type, uint32_t stride) {
        bool saved = state.Indices(buf, off, type, stride, 12, [&](auto b, auto o, auto t) {
            ++calls;
            bound = b;
            base = o;
            format = t;
        });
        CHECK(bound == buf && format == type);
        CHECK(base + uint64_t(state.first) * stride == off);
        return saved;
    };
    CHECK(!indexed(1, 128, 1, 2) && calls == 1);
    CHECK(indexed(1, 0, 1, 2) && calls == 1);
    CHECK(!indexed(1, 0, 1, 2) && calls == 1);
    CHECK(!indexed(1, 128, 2, 4) && calls == 2);
    CHECK(indexed(1, 512, 2, 4) && calls == 2);
    CHECK(!indexed(2, 512, 2, 4) && calls == 3);
    CHECK(!indexed(2, uint64_t(UINT32_MAX - 1) * 4, 2, 4) && state.first == 0);
    CHECK(!indexed(2, 7, 2, 4) && state.first == 0);
    CHECK(!indexed(2, 32, 3, 0) && state.first == 0);
    state = {};  // a new command buffer must rebind everything
    CHECK(!indexed(2, 32, 3, 0) && calls == 7);
    CHECK(state.buffers[15] == 0);
}

static void TestR4() {
    using namespace dsr::hle::nvn::r4;
    CHECK(Step(0) == Mode::Normal && Step(8) == Mode::Normal && Step(7) == Mode::Off);
    for (unsigned i = 0; i < 8; i += 2) CHECK(Step(i) == Mode::Normal);
    int32_t origin = 20;
    uint32_t width = 100;
    Narrow(Mode::Quarter, 320, origin, width);
    CHECK(origin == 80 && width == 40);
    Narrow(Mode::Pixel, 320, origin, width);
    CHECK(width == 0);
    origin = 0;
    width = 242;
    Narrow(Mode::Pixel, 242, origin, width);
    CHECK(origin == 120 && width == 1);
    uint32_t counts[Words]{};
    CHECK(Summarize(counts).Rectangle() == 0);
    counts[0] = 8;
    counts[Grid + 2] = 4;
    counts[Outside] = 3;
    counts[Fragments] = 9;
    counts[Words - 1] = 2;
    auto c = Summarize(counts);
    CHECK(c.tiles == 2 && c.Rectangle() == 6 && c.right == 3 && c.bottom == 2);
    CHECK(c.fragments == 11 && c.outside == 3 && c.taps == 15);
    counts[Outside - 1] = 1;
    CHECK(Summarize(counts).Rectangle() == Grid * Grid);
}

static void TestReflection() {
    using namespace dsr::hle::nvn::water;
    CHECK(!DiscardDepth(59, 0, true, false));
    CHECK(DiscardDepth(60, 0, true, false));
    CHECK(!DiscardDepth(600, 1, true, false));
    CHECK(!DiscardDepth(600, 0, false, false));
    CHECK(!DiscardDepth(600, 0, true, true));

    Bounds box;
    float points[] = {-1, -2, 0, 0, 1, 2, 0};
    CHECK(box.Build(reinterpret_cast<const uint8_t*>(points), sizeof points, 16));
    using namespace dsr::hle::nvn::shader;
    using namespace enc;
    // x' = x * c3[16] + c3[17]. The first 16 floats deliberately contain
    // no transform. Test actual translated register writes and GLSL Fma.
    constexpr uint64_t fma = (0x5980ull << 48) | (5ull << 39) | (4ull << 20) | kPT;
    auto make = [&](uint32_t attribute) {
        auto code = MakeShader(1, 0, {Ald(0, attribute), Ald(1, 0x84), Ald(2, 0x88), Ald(3, 0x8c),
             MovCbuf(4, 3, 64), MovCbuf(5, 3, 68), fma, Ast(0, 0x70), Ast(1, 0x74), Ast(2, 0x78), Ast(3, 0x7c), kExit});
        return Translate(code.data(), code.size(), TranslateOptions{});
    };
    ClipProgram clip;
    auto translated = make(0x80);
    CHECK(translated.ok && clip.Compile(translated.spirv));
    ClipProgram::Inputs buffers;
    uint64_t key = 0, old = 0;
    CHECK(clip.Test(box, buffers, key) == ClipProgram::Unsupported);
    float c3[18]{};
    buffers.c3 = {reinterpret_cast<const uint8_t*>(c3), sizeof c3};
    c3[16] = 1;
    c3[17] = 2.05f;
    CHECK(clip.Test(box, buffers, old) == ClipProgram::Keep);
    for (float x : {-3.f, 3.f}) {
        c3[17] = x;
        CHECK(clip.Test(box, buffers, key) == ClipProgram::Outside && key != old);
    }
    c3[16] = -4;
    CHECK(clip.Test(box, buffers, key) == ClipProgram::Keep);
    c3[17] = NAN;
    CHECK(clip.Test(box, buffers, key) == ClipProgram::Unsupported);
    std::string report;
    CHECK(clip.Compile(translated.spirv, &report));
    CHECK(!clip.Compile(make(0x90).spirv, &report));  // second attribute not in bounds
    CHECK(report.find("X:") != std::string::npos && report.find("location=1") != std::string::npos);
    CHECK(report.find("OpAccessChain") != std::string::npos);
    // Minimal instruction stream for the analyzer: X = c3[128 + 48 * attr1.x], Y = 0, W = 1.
    // Exercise the actual masked vec4 address and lane extraction, including high bits.
    std::vector<uint32_t> palette{SpvMagicNumber, 0, 0, 64, 0};
    auto inst = [&](SpvOp op, std::initializer_list<uint32_t> args) {
        palette.push_back((uint32_t(args.size() + 1) << 16) | uint32_t(op));
        palette.insert(palette.end(), args);
    };
    inst(SpvOpDecorate, {1, SpvDecorationLocation, 1});
    inst(SpvOpDecorate, {2, SpvDecorationBinding, 3});
    inst(SpvOpDecorate, {3, SpvDecorationBuiltIn, SpvBuiltInPosition});
    inst(SpvOpVariable, {50, 1, SpvStorageClassInput});
    inst(SpvOpVariable, {51, 2, SpvStorageClassUniform});
    inst(SpvOpVariable, {52, 3, SpvStorageClassOutput});
    uint32_t id = 4;
    for (uint32_t value : {0u, 1u, 2u, 3u, 4u, 16u, 48u, 128u, 4095u, 0x3f800000u})
        inst(SpvOpConstant, {53, id++, value});
    inst(SpvOpLabel, {14});
    inst(SpvOpAccessChain, {54, 15, 1, 4});
    inst(SpvOpLoad, {53, 16, 15});
    inst(SpvOpBitFieldUExtract, {53, 17, 16, 4, 9});
    inst(SpvOpIMul, {53, 18, 17, 10});
    inst(SpvOpIAdd, {53, 19, 18, 11});
    inst(SpvOpShiftLeftLogical, {53, 20, 16, 9});
    inst(SpvOpIAdd, {53, 21, 20, 19});
    inst(SpvOpShiftRightLogical, {53, 22, 21, 8});
    inst(SpvOpBitwiseAnd, {53, 23, 22, 12});
    inst(SpvOpShiftRightLogical, {53, 24, 21, 6});
    inst(SpvOpBitwiseAnd, {53, 25, 24, 7});
    inst(SpvOpAccessChain, {55, 26, 2, 4, 23});
    inst(SpvOpLoad, {56, 27, 26});
    inst(SpvOpVectorExtractDynamic, {53, 28, 27, 25});
    inst(SpvOpAccessChain, {57, 29, 3, 4});
    inst(SpvOpAccessChain, {57, 30, 3, 5});
    inst(SpvOpAccessChain, {57, 31, 3, 7});
    inst(SpvOpStore, {29, 28});
    inst(SpvOpStore, {30, 4});
    inst(SpvOpStore, {31, 13});
    CHECK(clip.Compile(palette) && clip.IndexedTransform());
    CHECK(clip.Test(box, buffers, key) == ClipProgram::Unsupported);
    struct Vertex { float x, y, z; uint32_t index; };
    Vertex verts[2]{{0, 0, 0, 0}, {1, 1, 1, 0xabcd1001}};
    ClipProgram::Groups groups;
    const auto* data = reinterpret_cast<const uint8_t*>(verts);
    float uniforms[45]{};
    buffers.c3 = {reinterpret_cast<const uint8_t*>(uniforms), sizeof uniforms};
    for (unsigned width : {1u, 2u, 4u}) {
        CHECK(ClipProgram::GroupVertices(groups, data, sizeof verts, 16, 12, width));
        CHECK(groups.size() == 2 && groups[1].selector == 1);
        uniforms[32] = uniforms[44] = 3;
        CHECK(clip.Test(groups, buffers, old) == ClipProgram::Outside);
        uniforms[44] = 4;
        CHECK(clip.Test(groups, buffers, key) == ClipProgram::Outside && key != old);
        uniforms[44] = -3;
        CHECK(clip.Test(groups, buffers, key) == ClipProgram::Keep);
    }
    buffers.c3.size--;
    CHECK(clip.Test(groups, buffers, key) == ClipProgram::Unsupported);
    CHECK(!ClipProgram::GroupVertices(groups, data, sizeof verts - 1, 16, 12, 4) && groups.empty());
    auto branch = translated.spirv;
    branch.insert(branch.begin() + 5, {(2u << 16) | SpvOpBranch, 1u});
    CHECK(!clip.Compile(branch, &report));
    CHECK(report.find("word=5") != std::string::npos && report.find("OpBranch") != std::string::npos);
    CHECK(clip.Test(box, buffers, key) == ClipProgram::Unsupported);
    translated.spirv.pop_back();
    translated.spirv.push_back(0);
    CHECK(!clip.Compile(translated.spirv, &report));
    CHECK(report.find("instruction length") != std::string::npos);
    points[4] = NAN;
    CHECK(!box.Build(reinterpret_cast<const uint8_t*>(points), sizeof points, 16));

    Proof proof;
    proof.Observe(8);
    proof.Observe(8);
    proof.Observe(9);
    CHECK(!proof.Ready());
    proof.Observe(10);
    CHECK(proof.Ready());
    proof.tested = 10;
    proof.Result(false);
    CHECK(!proof.CanSkip(12));
    proof.Result(false);
    CHECK(proof.CanSkip(13));
    CHECK(!proof.CanSkip(130));
    auto moved = proof;
    moved.Observe(15);
    CHECK(!moved.CanSkip(15) && moved.empty == 0);
    proof.pending = true;
    CHECK(!proof.CanSkip(14));
    proof.Result(true);
    proof.Result(false);
    CHECK(!proof.CanSkip(15));
}

static void TestWater() {
    using namespace dsr::hle::nvn::water;
    for (int mode : {-1, 0, 1, 2, 3, 4}) {
        auto plan = ForMode(mode);
        CHECK(plan.resolve == (mode == 1));
        CHECK(plan.full == (mode == 2 || mode == 3));
        CHECK(plan.reflections == (mode == 3));
    }
    for (unsigned w : {640u, 960u}) {
        unsigned h = w * 9 / 16;
        float dims[] = {float(w), float(h), 1.f / w, 1.f / h};
        CHECK(!ScaleSurface(dims, w + 1, h));
        CHECK(ScaleSurface(dims, w, h));
        CHECK(dims[0] == 2 * w && dims[1] == 2 * h);
        CHECK(dims[2] == 0.5f / w && dims[3] == 0.5f / h);
        CHECK(!ScaleSurface(dims, w, h));
        dims[3] = 1.f;
        CHECK(!ScaleSurface(dims, w * 2, h * 2));
    }
}

int RunReflectionCheckTests();  // reflection_check_tests.cpp
int RunSharpUseTests();  // sharp_use_tests.cpp
int RunDrawLookupTests();  // draw_lookup_tests.cpp
int RunDriverCostTests();  // driver_cost_tests.cpp
int RunDepthSplitTests();  // depth_split_tests.cpp
int RunEarlyDepthTests();  // early_depth_tests.cpp

int main() {
    TestWater();
    TestR4();
    TestReflection();
    g_failures += RunReflectionCheckTests();
    struct T { const char* name; void (*fn)(); } tests[] = {
        {"area_background", TestAreaBackground},
        {"movie_source", TestMovieSource},
        {"async_draw_guard", TestAsyncDrawGuard},
        {"draw_bindings", TestDrawBindings},
        {"frame_hint", TestHintTimeline},
        {"recorder_sleep", TestRecorderSleep},
        {"adaptive_submit", TestAdaptiveSubmit},
        {"gpu_speed", TestGpuSpeed},
        {"lz4", TestLz4},
        {"shader_disk_cache", TestShaderDiskCache},
        {"sha256", TestSha256},
        {"standard_allocator", TestStandardAllocator},
        {"os_sync", TestOsSync},
        {"null_nvn", TestNullNvn},
        {"nvn_commands", TestNvnCommands},
        {"shader_translator", TestShaderTranslator},
        {"block_linear", TestBlockLinear},
        {"etc_encode", TestEtcEncode},
        {"astc_encode", TestAstcEncode},
        {"bc1_to_astc", TestBc1ToAstc},
        {"bc3_to_astc", TestBc3ToAstc},
        {"flat_map", TestFlatMap},
        {"flat_map_sweep", TestFlatMapSweep},
        {"astc_block_sizes", TestAstcBlockSizes},
        {"bc7_bc6h", TestBc7Bc6h},
        {"guest_range_after_destroy", TestGuestRangeAfterDestroy},
        {"guest_range_collisions", TestGuestRangeCollisions},
        {"mailbox_feedback", TestMailboxFeedback},
        {"mailbox_predictive", TestMailboxPredictive},
        {"android_pause_reasons", TestAndroidPauseReasons},
        {"geometry_spill", TestGeometrySpill},
        {"depth_pass", TestDepthPass},
        {"hud_markers", TestHudMarkers},
        {"render_size", TestRenderSize},
        {"docked_msaa", TestDockedMsaa},
        {"text_size", TestTextSize},
        {"chip_temps", TestChipTemps},
        {"docked_images", TestDockedImages},
        {"bc_decode_rows", TestBcDecodeRows},
        {"tex_disk_cache", TestTexDiskCache},
        {"cheats", TestCheats},
        {"mods", TestMods},
        {"archive_overlay", TestArchiveOverlay},
#if defined(__aarch64__)
        {"abi_arm64", TestAbi},
#endif
    };
    for (const T& t : tests) {
        int before = g_failures;
        t.fn();
        printf("%-20s %s\n", t.name, g_failures == before ? "ok" : "FAILED");
    }
    {
        const int failed = RunSharpUseTests();
        g_failures += failed;
        printf("%-20s %s\n", "sharp_use", failed ? "FAILED" : "ok");
    }
    {
        const int failed = RunDrawLookupTests();
        g_failures += failed;
        printf("%-20s %s\n", "draw_lookup", failed ? "FAILED" : "ok");
    }
    {
        const int failed = RunDriverCostTests();
        g_failures += failed;
        printf("%-20s %s\n", "driver_cost", failed ? "FAILED" : "ok");
    }
    {
        const int failed = RunDepthSplitTests();
        g_failures += failed;
        printf("%-20s %s\n", "depth_split", failed ? "FAILED" : "ok");
    }
    {
        const int failed = RunEarlyDepthTests();
        g_failures += failed;
        printf("%-20s %s\n", "early_depth", failed ? "FAILED" : "ok");
    }
#if !defined(__aarch64__)
    printf("%-20s skipped (not arm64)\n", "abi_arm64");
#endif
    printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
