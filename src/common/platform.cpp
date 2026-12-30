#include "common/platform.h"

#include <cerrno>
#include <cmath>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>
#endif

#if defined(__ANDROID__)
#include <dlfcn.h>
#endif

#include "common/log.h"
#include "runtime/runtime.h"

namespace dsr::platform {
namespace {
std::atomic<CreateUserFileFn> g_create{nullptr};
}
// The cores to keep busy threads on (all but the slowest kind), computed once. count 0: one kind of core.
namespace {
#if defined(__ANDROID__)
struct FastCores {
    cpu_set_t set;       // fast cores in use
    cpu_set_t slow;      // the slowest kind
    cpu_set_t left_out;  // fast cores fast_core_limit leaves unused
    int count = 0, slow_count = 0, left_out_count = 0;
    std::string list;
};
const FastCores& GetFastCores() {
    static FastCores fc;
    static std::once_flag once;
    std::call_once(once, [] {
        long khz[32] = {}, lowest = 0, highest = 0;
        for (int cpu = 0; cpu < 32; cpu++) {
            char path[96];
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", cpu);
            if (FILE* f = fopen(path, "r")) {
                if (fscanf(f, "%ld", &khz[cpu]) != 1) khz[cpu] = 0;
                fclose(f);
            }
            if (khz[cpu] > 0 && (!lowest || khz[cpu] < lowest)) lowest = khz[cpu];
            if (khz[cpu] > highest) highest = khz[cpu];
        }
        CPU_ZERO(&fc.set);
        CPU_ZERO(&fc.slow);
        CPU_ZERO(&fc.left_out);
        if (!lowest || lowest == highest) return;  // one kind of core: nothing to avoid
        for (int cpu = 0; cpu < 32; cpu++)
            if (khz[cpu] > lowest) {
                CPU_SET(cpu, &fc.set);
                fc.list += " " + std::to_string(cpu);
                fc.count++;
            } else if (khz[cpu] > 0) {
                CPU_SET(cpu, &fc.slow);
                fc.slow_count++;
            }
        // fast_core_limit: the slowest of the fast cores are left out (unused) until `limit` remain.
        const int limit = dsr::GetRuntime().config.fast_core_limit;
        if (limit > 0 && fc.count > limit) {
            while (fc.count > limit) {
                int drop = -1;
                for (int cpu = 0; cpu < 32; cpu++)
                    if (CPU_ISSET(cpu, &fc.set) && (drop < 0 || khz[cpu] <= khz[drop])) drop = cpu;
                CPU_CLR(drop, &fc.set);
                CPU_SET(drop, &fc.left_out);
                fc.left_out_count++;
                fc.count--;
            }
            fc.list.clear();
            for (int cpu = 0; cpu < 32; cpu++)
                if (CPU_ISSET(cpu, &fc.set)) fc.list += " " + std::to_string(cpu);
            std::string out;
            for (int cpu = 0; cpu < 32; cpu++)
                if (CPU_ISSET(cpu, &fc.left_out)) out += " " + std::to_string(cpu);
            LOGI("platform", "fast_core_limit %d: fast cores%s used, CPUs%s left out (acting like a phone with %d fast "
                 "cores)", limit, fc.list.c_str(), out.c_str(), limit);
        }
    });
    return fc;
}
// Android moves an app's threads between cpusets as it changes state (start-up, dialogs, focus), and on older
// kernels (4.x: Snapdragon 845) that resets their CPU affinity: the busy threads ended up on the efficiency
// cores for the whole session. A watchdog thread checks the registered threads every second and restores it.
struct Watched {
    pid_t tid;
    std::string who;
    int restores = 0;
    // Back-off: the next check, and the wait after a restore the system undid at once or refused (see WatchAffinity).
    std::chrono::steady_clock::time_point next_check{}, last_restore{}, calm_since{};
    int backoff_ms = 0;
};
std::mutex g_watch_mutex;
std::vector<Watched> g_watched;
// The cpuset a thread is in and that cpuset's CPUs, e.g. "/top-app (0-7)" (diagnostics).
std::string CpusetOf(pid_t tid) {
    char path[96], name[128] = {}, cpus[64] = {};
    snprintf(path, sizeof(path), "/proc/self/task/%d/cpuset", int(tid));
    if (FILE* f = fopen(path, "r")) {
        if (!fgets(name, sizeof(name), f)) name[0] = 0;
        fclose(f);
    }
    name[strcspn(name, "\n")] = 0;
    snprintf(path, sizeof(path), "/dev/cpuset%s/cpus", name);
    if (FILE* f = fopen(path, "r")) {
        if (!fgets(cpus, sizeof(cpus), f)) cpus[0] = 0;
        fclose(f);
    }
    cpus[strcspn(cpus, "\n")] = 0;
    return std::string(name[0] ? name : "?") + " (" + (cpus[0] ? cpus : "?") + ")";
}
// Online CPUs and their current clocks, e.g. "0:1766 1:1766 2:- 3:- 4:2803 ..." (MHz; "-" = offline). Phones
// take cores offline when hot (thermal) or idle: the affinity resets on the 6T came with that.
std::string CpuState() {
    std::string out;
    for (int cpu = 0; cpu < 16; cpu++) {
        char path[96];
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/online", cpu);
        int online = 1;
        if (FILE* f = fopen(path, "r")) {
            if (fscanf(f, "%d", &online) != 1) online = 1;
            fclose(f);
        } else if (cpu > 0) {
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d", cpu);
            if (FILE* d = fopen(path, "r")) fclose(d);
            else break;  // no such CPU
        }
        long khz = 0;
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", cpu);
        if (online)
            if (FILE* f = fopen(path, "r")) {
                if (fscanf(f, "%ld", &khz) != 1) khz = 0;
                fclose(f);
            }
        char item[32];
        if (!online) snprintf(item, sizeof(item), "%d:off ", cpu);
        else if (khz) snprintf(item, sizeof(item), "%d:%ld ", cpu, khz / 1000);
        else snprintf(item, sizeof(item), "%d:on ", cpu);
        out += item;
    }
    return out;
}
// First line of a small text file ("" if unreadable).
std::string ReadLine(const char* path) {
    char buf[256] = {};
    if (FILE* f = fopen(path, "r")) {
        if (!fgets(buf, sizeof(buf), f)) buf[0] = 0;
        fclose(f);
    }
    buf[strcspn(buf, "\n")] = 0;
    return buf;
}
// Why a thread may not use the performance cores: its cpuset, the CPUs the kernel allows it (Cpus_allowed_list)
// and the CPUs isolated by the Qualcomm core control (where the kernel shows them).
std::string WhyRefused(pid_t tid) {
    char path[96];
    snprintf(path, sizeof(path), "/proc/self/task/%d/status", int(tid));
    std::string allowed = "?";
    if (FILE* f = fopen(path, "r")) {
        char line[256];
        while (fgets(line, sizeof(line), f))
            if (!strncmp(line, "Cpus_allowed_list:", 18)) {
                line[strcspn(line, "\n")] = 0;
                const char* v = line + 18;
                while (*v == ' ' || *v == '\t') v++;
                allowed = v;
                break;
            }
        fclose(f);
    }
    std::string isolated = ReadLine("/sys/devices/system/cpu/isolated");
    std::string ctl;
    for (int cpu : {4, 6, 7}) {
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/core_ctl/active_cpus", cpu);
        std::string a = ReadLine(path);
        if (!a.empty()) {
            ctl = " | core control: " + a + " active of the cluster at CPU " + std::to_string(cpu);
            break;
        }
    }
    return "cpuset " + CpusetOf(tid) + ", allowed CPUs " + allowed + ", isolated " +
           (isolated.empty() ? std::string("?") : isolated) + ctl;
}
void WatchAffinity() {
    pthread_setname_np(pthread_self(), "dsr-affinity");
    const FastCores& fc = GetFastCores();
    // Checked 10 times a second: on the OnePlus 6T the system reset the affinity about once a second, so with
    // a one-second check the threads still spent much of their time on the efficiency cores.
    // Back-off: some phones fight back. The 6T (Android 11) undid the restore again within a second, hundreds of times
    // per 10 s, and more and more often refused it (the performance cores taken away from the app: thermal / core
    // control), its threads moving every time. A thread whose restore was refused, or undone within a second, is
    // left where the system put it for a while: 200 ms, doubling up to 5 s each time it happens again; after 10 s
    // without a fight it is watched every 100 ms again.
    constexpr int kMinBackoffMs = 200, kMaxBackoffMs = 5000;
    using clock = std::chrono::steady_clock;
    int restored = 0, refused = 0, backoffs = 0;
    std::string why;
    bool why_logged = false;
    auto summary_at = clock::now() + std::chrono::seconds(10);
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        WaitWhilePaused();  // in the background the system moves threads as it likes: nothing to restore
        std::lock_guard<std::mutex> lk(g_watch_mutex);
        const auto now = clock::now();
        pid_t refused_tid = 0;
        for (size_t i = 0; i < g_watched.size();) {
            Watched& w = g_watched[i];
            cpu_set_t cur;
            CPU_ZERO(&cur);
            if (sched_getaffinity(w.tid, sizeof(cur), &cur) != 0) {  // thread gone
                g_watched.erase(g_watched.begin() + long(i));
                continue;
            }
            i++;
            if (now < w.next_check) continue;
            if (CPU_EQUAL(&cur, &fc.set)) {
                if (w.backoff_ms && now - w.calm_since > std::chrono::seconds(10)) w.backoff_ms = 0;
                continue;
            }
            // Undone within a second of our last restore: the system is fighting it.
            const bool fight = w.last_restore != clock::time_point{} && now - w.last_restore < std::chrono::seconds(1);
            const int r = sched_setaffinity(w.tid, sizeof(fc.set), &fc.set);
            (r == 0 ? restored : refused)++;
            if (r != 0 && !refused_tid) refused_tid = w.tid;
            if (++w.restores <= 2)
                LOGI("platform", "%s (tid %d): CPU affinity reset by the system (%d CPUs allowed, cpuset %s), "
                     "restored to CPUs%s: %s", w.who.c_str(), int(w.tid), CPU_COUNT(&cur), CpusetOf(w.tid).c_str(),
                     fc.list.c_str(), r == 0 ? "ok" : "refused");
            if (r == 0) w.last_restore = now;
            if (r != 0 || fight) {
                w.backoff_ms = w.backoff_ms ? std::min(w.backoff_ms * 2, kMaxBackoffMs) : kMinBackoffMs;
                w.next_check = now + std::chrono::milliseconds(w.backoff_ms);
                w.calm_since = w.next_check;
                backoffs++;
            }
        }
        if (refused_tid && !why_logged) why = WhyRefused(refused_tid), why_logged = true;
        if (now >= summary_at) {
            summary_at += std::chrono::seconds(10);
            if (restored || refused) {
                int longest = 0;
                for (const Watched& w : g_watched) longest = std::max(longest, w.backoff_ms);
                LOGI("platform", "CPU affinity of the busy threads reset by the system and restored %d times in the "
                     "last 10 s (%d refused: none of CPUs%s online/allowed; %d back-offs, longest now %d ms); CPUs now: %s",
                     restored, refused, fc.list.c_str(), backoffs, longest, CpuState().c_str());
            }
            if (refused && !why.empty()) LOGI("platform", "refused: %s", why.c_str());
            restored = refused = backoffs = 0;
            why.clear();
            why_logged = false;
        }
    }
}
#endif
}  // namespace

namespace {
#if defined(__ANDROID__)
// Below this many fast cores, only the game's main thread is pinned. On a Helio G80 (2 fast + 6 slow) eight busy
// threads were kept on CPUs 6-7 with the pipeline compilers inheriting the same two cores while six cores idled:
// pipelines took seconds to build and objects went undrawn meanwhile (issue #27). The scheduler places the rest.
constexpr int kFewFastCores = 4;
bool FewFastCores() {
    if (!dsr::GetRuntime().config.fast_cores) return false;
    const FastCores& fc = GetFastCores();
    return fc.count > 0 && fc.count < kFewFastCores;
}
int SetAllCores() {
    cpu_set_t all;
    CPU_ZERO(&all);
    const long n = sysconf(_SC_NPROCESSORS_CONF);
    const FastCores& fc = GetFastCores();
    for (long c = 0; c < n && c < CPU_SETSIZE; c++)
        if (!CPU_ISSET(c, &fc.left_out)) CPU_SET(c, &all);
    return sched_setaffinity(0, sizeof(all), &all);
}
#endif
}  // namespace

void UseAllCores() {
#if defined(__ANDROID__)
    SetAllCores();  // best effort
#endif
}

void ApplyCoreLimit() {
#if defined(__ANDROID__)
    if (GetFastCores().left_out_count > 0) SetAllCores();
#endif
}

int UsableCpus() {
    const int hw = int(std::max(1u, std::thread::hardware_concurrency()));
#if defined(__ANDROID__)
    return std::max(1, hw - GetFastCores().left_out_count);
#else
    return hw;
#endif
}

int FastCoreCount() {
#if defined(__ANDROID__)
    return GetFastCores().count;
#else
    return 0;
#endif
}

int SlowCoreCount() {
#if defined(__ANDROID__)
    return GetFastCores().slow_count;
#else
    return 0;
#endif
}

bool LightHelpers() {
    static const bool light = [] {
        const int mode = dsr::GetRuntime().config.cpu_scaling;
        const int fast = FastCoreCount(), slow = SlowCoreCount();
        const bool l = mode == 2 || (mode == 0 && fast > 0 && fast <= 4 && slow > 0);
        LOGI("platform", "helper threads: %s (cpu_scaling %d; %d fast cores, %d efficiency cores, %d CPUs usable)",
             l ? "light: fewer, on the efficiency cores" : "full", mode, fast, slow, UsableCpus());
        return l;
    }();
    return light;
}

bool UseSlowCores() {
#if defined(__ANDROID__)
    const FastCores& fc = GetFastCores();
    if (fc.slow_count <= 0) return false;
    return sched_setaffinity(0, sizeof(fc.slow), &fc.slow) == 0;
#else
    return false;
#endif
}

namespace {
std::mutex g_graph_mutex;
constexpr int kGraphKeep = 512;
float g_graph[2][kGraphKeep];
uint64_t g_graph_n[2] = {0, 0};
std::atomic<int64_t> g_graph_watched{0};
int64_t GraphNow() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
}  // namespace
void FrameGraphAdd(int series, float ms) {
    if (series < 0 || series > 1) return;
    std::lock_guard<std::mutex> lk(g_graph_mutex);
    g_graph[series][g_graph_n[series]++ % kGraphKeep] = ms;
}
int FrameGraphCopy(int series, float* out, int max) {
    g_graph_watched.store(GraphNow(), std::memory_order_relaxed);
    if (series < 0 || series > 1 || !out || max <= 0) return 0;
    std::lock_guard<std::mutex> lk(g_graph_mutex);
    const uint64_t n = g_graph_n[series];
    const int count = int(std::min<uint64_t>(n, uint64_t(std::min(max, kGraphKeep))));
    for (int i = 0; i < count; i++) out[i] = g_graph[series][(n - count + i) % kGraphKeep];
    return count;
}
bool FrameGraphWatched() { return GraphNow() - g_graph_watched.load(std::memory_order_relaxed) < 2'000'000'000; }

namespace {
std::mutex g_touch_mutex;
std::vector<uint8_t> g_touch_atlas;
int g_touch_aw = 0, g_touch_ah = 0, g_touch_vw = 1, g_touch_vh = 1;
uint64_t g_touch_ver = 0;
std::vector<float> g_touch_quads;
std::atomic<int> g_touch_state{0};
}  // namespace
void SetTouchAtlas(const uint8_t* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return;
    std::lock_guard<std::mutex> lk(g_touch_mutex);
    g_touch_atlas.assign(rgba, rgba + size_t(w) * size_t(h) * 4);
    g_touch_aw = w;
    g_touch_ah = h;
    g_touch_ver++;
}
void SetTouchQuads(const float* quads, int count, int view_w, int view_h) {
    std::lock_guard<std::mutex> lk(g_touch_mutex);
    g_touch_quads.assign(quads, quads + (quads && count > 0 ? size_t(count) * 9 : 0));
    g_touch_vw = std::max(1, view_w);
    g_touch_vh = std::max(1, view_h);
}
uint64_t TakeTouchOverlay(uint64_t have, std::vector<uint8_t>* atlas, int* aw, int* ah, std::vector<float>* quads,
                          int* view_w, int* view_h) {
    std::lock_guard<std::mutex> lk(g_touch_mutex);
    if (have != g_touch_ver) {
        *atlas = g_touch_atlas;
        *aw = g_touch_aw;
        *ah = g_touch_ah;
    }
    *quads = g_touch_quads;
    *view_w = g_touch_vw;
    *view_h = g_touch_vh;
    return g_touch_ver;
}
void SetTouchGpuState(int state) {
    if (g_touch_state.exchange(state) != state)
        LOGI("platform", "touch controls: %s", state > 0 ? "drawn by the renderer (GPU)"
                                               : state < 0 ? "drawn by Android (the renderer cannot draw them)"
                                                           : "not known yet");
}
int TouchGpuState() { return dsr::GetRuntime().config.touch_gpu ? g_touch_state.load() : -1; }

void ReleaseInheritedPin() {
#if defined(__ANDROID__)
    if (FewFastCores()) SetAllCores();
#endif
}

void PreferFastCores(const char* who, bool essential) {
#if defined(__ANDROID__)
    thread_local bool done = false;
    if (done) return;
    done = true;
    if (!dsr::GetRuntime().config.fast_cores) return;
    const FastCores& fc = GetFastCores();
    if (fc.count <= 0) return;
    if (!essential && fc.count < kFewFastCores) {
        const int r = SetAllCores();  // it may have inherited the main thread's pin
        LOGI("platform", "%s left to the scheduler on all CPUs (only %d fast cores:%s): %s", who, fc.count,
             fc.list.c_str(), r == 0 ? "ok" : "refused");
        return;
    }
    const int r = sched_setaffinity(0, sizeof(fc.set), &fc.set);
    LOGI("platform", "%s kept on CPUs%s: %s", who, fc.list.c_str(), r == 0 ? "ok" : "refused");
    {
        std::lock_guard<std::mutex> lk(g_watch_mutex);
        g_watched.push_back({pid_t(gettid()), who});
    }
    static std::once_flag watch_once;
    std::call_once(watch_once, [] { std::thread(WatchAffinity).detach(); });
#else
    (void)who;
    (void)essential;
#endif
}
namespace {
std::mutex g_pause_mutex;
std::condition_variable g_pause_cv;
std::atomic<bool> g_paused{false};
std::chrono::steady_clock::time_point g_paused_at;
}  // namespace
namespace {
std::atomic<uint64_t> g_frames_shown{0};
}
void CountFrameShown() { g_frames_shown.fetch_add(1, std::memory_order_relaxed); }
uint64_t FramesShown() { return g_frames_shown.load(std::memory_order_relaxed); }
namespace {
std::atomic<float> g_gpu_load{-1.0f};
std::atomic<int64_t> g_gpu_load_at{0};
int64_t SteadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
// The first line of a small file; false with errno set if it cannot be read.
bool ReadLine(const std::string& path, std::string* out) {
    char b[96] = {};
    FILE* f = fopen(path.c_str(), "re");
    if (!f) return false;
    const bool ok = fgets(b, sizeof(b), f) != nullptr;
    const int err = errno;
    fclose(f);
    errno = err;
    b[strcspn(b, "\r\n")] = 0;
    *out = b;
    return ok && b[0];
}
}  // namespace
void SetGpuLoad(float share) {
    g_gpu_load.store(std::clamp(share, 0.0f, 1.0f), std::memory_order_relaxed);
    g_gpu_load_at.store(SteadyMs(), std::memory_order_relaxed);
}
float GpuLoad() {
    return SteadyMs() - g_gpu_load_at.load(std::memory_order_relaxed) > 3000 ? -1.0f
                                                                             : g_gpu_load.load(std::memory_order_relaxed);
}
std::string ReadableSensors() {
    std::string out, v, type;
    int zones = 0, refused = 0;
    for (int i = 0; i < 150; i++) {
        const std::string dir = "/sys/class/thermal/thermal_zone" + std::to_string(i) + "/";
        errno = 0;
        if (!ReadLine(dir + "temp", &v)) {
            if (errno == ENOENT) break;
            if (++refused >= 5 && zones == 0) break;  // closed on this phone: each try is a line in Android's log
            continue;
        }
        zones++;
        if (!ReadLine(dir + "type", &type)) type = "?";
        out += " " + type + "=" + v;
    }
    std::string head = "thermal zones: " + std::to_string(zones) + " readable, " + std::to_string(refused) + " refused";
    for (const char* p : {"/sys/class/power_supply/battery/temp", "/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage",
                          "/sys/class/kgsl/kgsl-3d0/temp", "/sys/kernel/gpu/gpu_busy", "/sys/class/hwmon/hwmon0/temp1_input"}) {
        errno = 0;
        const bool ok = ReadLine(p, &v);
        head += std::string("; ") + p + " " + (ok ? "= " + v : errno == ENOENT ? "missing" : "refused");
    }
    return head + (out.empty() ? "" : ";" + out);
}

void SetPaused(bool paused) {
    {
        std::lock_guard<std::mutex> lk(g_pause_mutex);
        if (g_paused.load() == paused) return;
        g_paused.store(paused);
        if (paused) g_paused_at = std::chrono::steady_clock::now();
    }
    g_pause_cv.notify_all();
    LOGI("platform", "%s", paused ? "paused: the game is held until the app is back in the foreground"
                                  : "resumed");
}
bool IsPaused() { return g_paused.load(std::memory_order_relaxed); }
namespace {
std::mutex g_phone_state_mutex;
std::string g_phone_state;
long ReadLong(const std::string& path) {
    long v = -1;
    if (FILE* f = fopen(path.c_str(), "r")) {
        if (fscanf(f, "%ld", &v) != 1) v = -1;
        fclose(f);
    }
    return v;
}
}  // namespace
void SetPhoneState(const std::string& s) {
    std::lock_guard<std::mutex> lk(g_phone_state_mutex);
    g_phone_state = s;
}
std::string PhoneState() {
    std::lock_guard<std::mutex> lk(g_phone_state_mutex);
    return g_phone_state;
}
std::string ClockLimits() {
    std::string out;
    int first = -1;
    long limit = 0, highest = 0;
    auto flush = [&](int last) {
        if (first < 0) return;
        char s[80];
        const std::string cpus = std::to_string(first) + (last > first ? "-" + std::to_string(last) : "");
        snprintf(s, sizeof(s), "%s %s %ld of %ld MHz", out.empty() ? "CPU limits" : ",", cpus.c_str(), limit / 1000,
                 highest / 1000);
        out += s;
        first = -1;
    };
    for (int cpu = 0; cpu < 16; cpu++) {
        const std::string dir = "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/cpufreq/";
        const long l = ReadLong(dir + "scaling_max_freq"), h = ReadLong(dir + "cpuinfo_max_freq");
        if (l <= 0 || h <= 0) {
            flush(cpu - 1);
            continue;
        }
        if (first >= 0 && (l != limit || h != highest)) flush(cpu - 1);
        if (first < 0) first = cpu, limit = l, highest = h;
    }
    flush(15);
    if (out.empty()) out = "CPU limits not readable";
    const std::string gpu = "/sys/class/kgsl/kgsl-3d0/";  // Adreno; closed to apps on most phones
    const long clk = ReadLong(gpu + "gpuclk"), top = ReadLong(gpu + "max_gpuclk");
    if (clk > 0) {
        out += ", GPU clock " + std::to_string(clk / 1000000) + " MHz";
        if (top > 0) out += " (limit " + std::to_string(top / 1000000) + ")";
    } else {
        out += ", GPU clock not readable";
    }
    return out;
}
double WaitWhilePaused(int grace_ms) {
    if (!g_paused.load(std::memory_order_acquire)) return 0;
    const auto start = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lk(g_pause_mutex);
    if (!g_paused) return 0;
    if (grace_ms > 0 && start - g_paused_at < std::chrono::milliseconds(grace_ms)) return 0;
    g_pause_cv.wait(lk, [] { return !g_paused.load(); });
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
namespace {
std::atomic<ShowNoticeFn> g_show_notice{nullptr};
std::mutex g_rumble_mutex;
std::condition_variable g_rumble_cv;
float g_rumble[2] = {0, 0};
uint64_t g_rumble_gen = 0;
std::chrono::steady_clock::time_point g_rumble_sent_at[2];  // the game's last value for each side
bool g_rumble_stale_logged = false;
}
void SetRumble(int side, float strength) {
    if (side < 0 || side > 1) return;
    strength = std::clamp(strength, 0.0f, 1.0f);
    std::lock_guard<std::mutex> lk(g_rumble_mutex);
    g_rumble_sent_at[side] = std::chrono::steady_clock::now();
    if (std::fabs(g_rumble[side] - strength) < 1.0f / 64 && (strength > 0) == (g_rumble[side] > 0)) return;
    g_rumble[side] = strength;
    g_rumble_gen++;
    g_rumble_cv.notify_all();
}
void WaitRumble(int timeout_ms, float* left, float* right) {
    std::unique_lock<std::mutex> lk(g_rumble_mutex);
    const uint64_t gen = g_rumble_gen;
    g_rumble_cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] { return g_rumble_gen != gen; });
    const bool paused = IsPaused();
    // The game sends its rumble every frame while it lasts. One that stops sending with a value still on (a loading
    // screen, a cutscene, its thread stopped) left the controller vibrating until the next rumble (Thor 15:30 log):
    // a side the game has not sent to for half a second is still.
    const auto now = std::chrono::steady_clock::now();
    float v[2];
    for (int i = 0; i < 2; i++) {
        v[i] = paused ? 0 : g_rumble[i];
        if (v[i] > 0 && now - g_rumble_sent_at[i] > std::chrono::milliseconds(500)) {
            if (!g_rumble_stale_logged) {
                g_rumble_stale_logged = true;
                LOGI("platform", "vibration: the game stopped sending with rumble on (side %d, %.2f): stopped", i,
                     v[i]);
            }
            g_rumble[i] = 0;
            v[i] = 0;
        }
    }
    *left = v[0];
    *right = v[1];
}
void SetShowNotice(ShowNoticeFn fn) { g_show_notice.store(fn); }
std::atomic<ReportAchievementFn> g_report_achievement{nullptr};
void SetReportAchievement(ReportAchievementFn fn) { g_report_achievement.store(fn); }
int ReportAchievement(int index) {
    ReportAchievementFn fn = g_report_achievement.load();
    return fn ? fn(index) : -1;
}
std::atomic<SaveSettingFn> g_save_setting{nullptr};
void SetSaveSetting(SaveSettingFn fn) { g_save_setting.store(fn); }
bool SaveSetting(const char* key, const char* value) {
    SaveSettingFn fn = g_save_setting.load();
    return fn && fn(key, value);
}
void ShowNotice(const char* text) {
    LOGI("platform", "notice: %s", text);
    if (ShowNoticeFn fn = g_show_notice.load()) fn(text);
}
void SetCreateUserFile(CreateUserFileFn fn) { g_create.store(fn); }
int CreateUserFile(const char* name, const char* mime_type) {
    CreateUserFileFn fn = g_create.load();
    return fn ? fn(name, mime_type) : -1;
}
namespace {
std::atomic<RequestTextFn> g_request_text{nullptr};
std::mutex g_text_mutex;
bool g_text_ready = false, g_text_ok = false;
std::u16string g_text;
}  // namespace
void SetRequestText(RequestTextFn fn) { g_request_text.store(fn); }
bool RequestText(const char* title, const std::u16string& initial, int max_length) {
    {
        std::lock_guard<std::mutex> lk(g_text_mutex);
        g_text_ready = false;
    }
    RequestTextFn fn = g_request_text.load();
    return fn && fn(title, initial, max_length);
}
void DeliverText(bool ok, const std::u16string& text) {
    std::lock_guard<std::mutex> lk(g_text_mutex);
    g_text_ready = true;
    g_text_ok = ok;
    g_text = text;
}
bool TakeText(bool* ok, std::u16string* text) {
    std::lock_guard<std::mutex> lk(g_text_mutex);
    if (!g_text_ready) return false;
    g_text_ready = false;
    *ok = g_text_ok;
    *text = g_text;
    return true;
}
}  // namespace dsr::platform

namespace dsr::platform {
bool NativeCodeOptimized() {
#ifdef __OPTIMIZE__
    return true;
#else
    return false;
#endif
}

// ---- performance hints (ADPF) -------------------------------------------------------------------------------------
#if defined(__ANDROID__)
namespace {
struct PerfHintApi {
    void* (*get_manager)() = nullptr;
    void* (*create)(void*, const int32_t*, size_t, int64_t) = nullptr;
    int (*update_target)(void*, int64_t) = nullptr;
    int (*report)(void*, int64_t) = nullptr;
    void (*close)(void*) = nullptr;
    int (*set_threads)(void*, const int32_t*, size_t) = nullptr;  // Android 14+
    void* (*make_work)() = nullptr;
    void (*release_work)(void*) = nullptr;
    void (*start)(void*, int64_t) = nullptr;
    void (*cpu)(void*, int64_t) = nullptr;
    void (*gpu)(void*, int64_t) = nullptr;
    void (*total)(void*, int64_t) = nullptr;
    int (*report2)(void*, void*) = nullptr;
    bool ok = false, extended = false;
};
const PerfHintApi& HintApi() {
    static const PerfHintApi api = [] {
        PerfHintApi a;
        void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return a;
        a.get_manager = reinterpret_cast<void* (*)()>(dlsym(lib, "APerformanceHint_getManager"));
        a.create = reinterpret_cast<void* (*)(void*, const int32_t*, size_t, int64_t)>(
            dlsym(lib, "APerformanceHint_createSession"));
        a.update_target = reinterpret_cast<int (*)(void*, int64_t)>(dlsym(lib, "APerformanceHint_updateTargetWorkDuration"));
        a.report = reinterpret_cast<int (*)(void*, int64_t)>(dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
        a.close = reinterpret_cast<void (*)(void*)>(dlsym(lib, "APerformanceHint_closeSession"));
        a.set_threads = reinterpret_cast<int (*)(void*, const int32_t*, size_t)>(dlsym(lib, "APerformanceHint_setThreads"));
        a.make_work = reinterpret_cast<decltype(a.make_work)>(dlsym(lib, "AWorkDuration_create"));
        a.release_work = reinterpret_cast<decltype(a.release_work)>(dlsym(lib, "AWorkDuration_release"));
        a.start = reinterpret_cast<decltype(a.start)>(dlsym(lib, "AWorkDuration_setWorkPeriodStartTimestampNanos"));
        a.cpu = reinterpret_cast<decltype(a.cpu)>(dlsym(lib, "AWorkDuration_setActualCpuDurationNanos"));
        a.gpu = reinterpret_cast<decltype(a.gpu)>(dlsym(lib, "AWorkDuration_setActualGpuDurationNanos"));
        a.total = reinterpret_cast<decltype(a.total)>(dlsym(lib, "AWorkDuration_setActualTotalDurationNanos"));
        a.report2 = reinterpret_cast<decltype(a.report2)>(dlsym(lib, "APerformanceHint_reportActualWorkDuration2"));
        a.extended = a.make_work && a.release_work && a.start && a.cpu && a.gpu && a.total && a.report2;
        a.ok = a.get_manager && a.create && a.update_target && a.report && a.close;
        return a;
    }();
    return api;
}
std::mutex g_hint_mutex;
std::vector<int32_t> g_hint_tids;
bool g_hint_tids_changed = false;
void* g_hint_session = nullptr;
int64_t g_hint_target = 0;
bool g_hint_failed = false;
struct HintStats {
    unsigned legacy = 0, extended = 0, errors = 0, over = 0, fallback = 0;
    int64_t cpu = 0, gpu = 0, total = 0, excluded = 0;
    unsigned clock = 0, timestamp = 0, order = 0, stale = 0, excessive = 0, api = 0;
} g_stats;
struct HintClock {
    clockid_t id;
    int64_t previous = 0;
};
std::vector<HintClock> g_clocks;
bool g_legacy_only = false;
int64_t g_hint_logged_at = 0;
bool HintsOn() { return dsr::GetRuntime().config.perf_hints; }

// Registered once even with hints off. All procfs I/O runs on the phone-state worker.
struct SchedulerSample {
    int tid;
    std::string role;
    unsigned long long run = 0, ready = 0;
    int64_t at = 0;
};
std::mutex g_sample_mutex;
std::vector<SchedulerSample> g_sample_threads;

int LastProcessor(int tid) {
    char path[80], line[2048];
    snprintf(path, sizeof(path), "/proc/self/task/%d/stat", tid);
    FILE* f = fopen(path, "r");
    if (!f) return -1;
    const bool ok = fgets(line, sizeof(line), f) != nullptr;
    fclose(f);
    // comm (field 2) may contain spaces and closing parentheses. processor is field 39.
    char* q = ok ? strrchr(line, ')') : nullptr;
    if (!q) return -1;
    for (int field = 3; field <= 39; ++field) {
        q = strchr(q, ' ');
        if (!q) return -1;
        ++q;
    }
    int cpu = -1;
    return sscanf(q, "%d", &cpu) == 1 ? cpu : -1;
}
}  // namespace

void SampleScheduler() {
    std::lock_guard<std::mutex> lock(g_sample_mutex);
    const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    for (auto& s : g_sample_threads) {
        char path[80];
        snprintf(path, sizeof(path), "/proc/self/task/%d/schedstat", s.tid);
        unsigned long long run = 0, ready = 0;
        const bool ok = sscanf(ReadLine(path).c_str(), "%llu %llu", &run, &ready) == 2 && run > 0;
        cpu_set_t mask;
        std::string allowed;
        if (sched_getaffinity(s.tid, sizeof(mask), &mask) == 0) {
            for (int i = 0; i < CPU_SETSIZE; ++i)
                if (CPU_ISSET(i, &mask)) allowed += (allowed.empty() ? "" : ",") + std::to_string(i);
        }
        char timing[128];
        const auto dt = now - s.at;
        if (ok && s.at && dt > 0 && dt < 15000000000LL && run >= s.run && ready >= s.ready)
            snprintf(timing, sizeof(timing), "CPU %.1f ms runnable wait %.1f ms over %.2f s",
                     (run - s.run) / 1e6, (ready - s.ready) / 1e6, dt / 1e9);
        else
            snprintf(timing, sizeof(timing), "%s", ok ? "baseline" : "schedstat unavailable");
        LOGI("platform", "scheduler: %s tid %d %s, allowed %s, last CPU %d", s.role.c_str(), s.tid, timing,
             allowed.empty() ? "?" : allowed.c_str(), LastProcessor(s.tid));
        s.run = run;
        s.ready = ready;
        s.at = ok ? now : 0;
    }
}

void PerfHintThread(const char* who) {
    thread_local bool done = false;
    if (done) return;
    done = true;
    {
        std::lock_guard<std::mutex> lock(g_sample_mutex);
        // A replacement Vulkan recorder may register after a GPU reset.
        bool replaced = false;
        for (auto& s : g_sample_threads) {
            if (s.role == who) {
                s = {gettid(), who};
                replaced = true;
                break;
            }
        }
        if (!replaced && g_sample_threads.size() < 16) g_sample_threads.push_back({gettid(), who});
    }
    if (!HintsOn()) return;
    std::lock_guard<std::mutex> lk(g_hint_mutex);
    if (g_hint_tids.size() >= 16) return;
    if (dsr::GetRuntime().config.perf_hints == 2) {
        clockid_t id;
        if (!pthread_getcpuclockid(pthread_self(), &id)) g_clocks.push_back({id});
    }
    g_hint_tids.push_back(int32_t(gettid()));
    g_hint_tids_changed = true;
    LOGI("platform", "performance hints: %s joins the session", who);
}

FrameHint PerfHintFrame(int64_t start_ns, int64_t work_ns, int64_t target_ns) {
    if (!HintsOn() || work_ns <= 0 || target_ns <= 0) return {};
    FrameHint f{start_ns, work_ns, target_ns};
    if (dsr::GetRuntime().config.perf_hints == 2) {
        std::lock_guard<std::mutex> lk(g_hint_mutex);
        if (g_hint_failed) return {};
        if (HintApi().extended && !g_legacy_only && !g_clocks.empty()) {
            // Estimate active CPU time from the busiest enrolled thread per game cycle.
            // Summing would count parallel work twice. Thread clocks exclude sleeps.
            for (auto& c : g_clocks) {
                timespec ts{};
                if (clock_gettime(c.id, &ts) != 0) {
                    c.previous = 0;
                    continue;
                }
                int64_t ns = int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
                if (c.previous) f.cpu = std::max(f.cpu, ns - c.previous);
                c.previous = ns;
            }
            return f;
        }
        if (!g_legacy_only) LOGI("platform", "performance hints: API 35 or thread clocks unavailable, using original");
        g_legacy_only = true;
    }
    PerfHintComplete(f, {});
    return {};
}

void PerfHintComplete(const FrameHint& f, HintDurations d) {
    std::lock_guard<std::mutex> lk(g_hint_mutex);
    // If report2 failed, newer immediate reports may already have passed queued samples.
    static int64_t last_start = 0;
    if (g_legacy_only && f.start < last_start) return;
    last_start = f.start;
    const int64_t target_ns = f.target;
    if (g_hint_failed || g_hint_tids.empty()) return;
    const PerfHintApi& api = HintApi();
    if (!api.ok) {
        g_hint_failed = true;
        LOGI("platform", "performance hints: not supported by this system (Android 13+)");
        return;
    }
    if (g_hint_session && g_hint_tids_changed) {
        // New threads: Android 14 adds them to the session; 13 needs a new one.
        const int rc = api.set_threads ? api.set_threads(g_hint_session, g_hint_tids.data(), g_hint_tids.size()) : -1;
        if (api.set_threads && rc) LOGW("platform", "performance hints: setThreads failed (%d), recreating", rc);
        if (!rc) {
            g_hint_tids_changed = false;
        } else {
            api.close(g_hint_session);
            g_hint_session = nullptr;
        }
    }
    if (!g_hint_session) {
        void* mgr = api.get_manager();
        g_hint_session = mgr ? api.create(mgr, g_hint_tids.data(), g_hint_tids.size(), target_ns) : nullptr;
        g_hint_tids_changed = false;
        if (!g_hint_session) {
            g_hint_failed = true;
            LOGI("platform", "performance hints: the system refused a session (%zu threads)", g_hint_tids.size());
            return;
        }
        g_hint_target = target_ns;
        LOGI("platform", "performance hints: session for %zu threads, target %.2f ms a frame", g_hint_tids.size(),
             target_ns / 1e6);
    }
    if (target_ns != g_hint_target) {
        const int rc = api.update_target(g_hint_session, target_ns);
        if (!rc) g_hint_target = target_ns;
        else if (!g_stats.errors++) LOGW("platform", "performance hints: target update failed (%d)", rc);
    }
    bool reported = false;
    if (d.total && api.extended && !g_legacy_only) {
        // Only the render thread submits extended samples, serialized with session changes.
        struct Work {
            void* ptr = HintApi().make_work();
            ~Work() { if (ptr) HintApi().release_work(ptr); }
        };
        static Work w;
        int rc = -1;
        if (w.ptr) {
            api.start(w.ptr, f.start);
            api.cpu(w.ptr, d.cpu);
            api.gpu(w.ptr, d.gpu);
            api.total(w.ptr, d.total);
            rc = api.report2(g_hint_session, w.ptr);
        }
        if (rc) {
            LOGW("platform", "performance hints: CPU + GPU report failed (%d), reverting to original", rc);
            g_legacy_only = true;
            g_stats.errors++;
        } else {
            reported = true;
            g_stats.extended++;
            g_stats.cpu += d.cpu;
            g_stats.gpu += d.gpu;
            g_stats.total += d.total;
            g_stats.excluded += d.excluded;
            if (d.total > g_hint_target) g_stats.over++;
        }
    }
    if (!reported) {
        if (dsr::GetRuntime().config.perf_hints == 2) {
            ++g_stats.fallback;
            switch (d.reject) {
                case HintReject::Clock: ++g_stats.clock; break;
                case HintReject::Timestamp: ++g_stats.timestamp; break;
                case HintReject::Order: ++g_stats.order; break;
                case HintReject::Stale: ++g_stats.stale; break;
                case HintReject::Excessive: ++g_stats.excessive; break;
                case HintReject::None: ++g_stats.api; break;
            }
        }
        const int rc = api.report(g_hint_session, std::min(f.work, target_ns * 4));
        if (rc) {
            if (!g_stats.errors++) LOGW("platform", "performance hints: original report failed (%d)", rc);
        } else {
            g_stats.legacy++;
            if (f.work > g_hint_target) g_stats.over++;
        }
    }
    const int64_t now = std::chrono::steady_clock::now().time_since_epoch().count();
    if (!g_hint_logged_at) g_hint_logged_at = now;
    if (now - g_hint_logged_at > 10'000'000'000) {
        const auto& s = g_stats;
        const double scale = 1e6 * std::max(1u, s.extended);
        LOGI("platform", "performance hints: mode %d original %u CPU+GPU %u fallback %u errors %u over %u "
             "target %.2f ms, CPU+GPU avg cpu/gpu/total %.2f/%.2f/%.2f ms",
             dsr::GetRuntime().config.perf_hints, s.legacy, s.extended, s.fallback, s.errors, s.over,
             g_hint_target / 1e6, s.cpu / scale, s.gpu / scale, s.total / scale);
        if (dsr::GetRuntime().config.perf_hints == 2)
            LOGI("platform", "hint fallback: clock %u timestamp %u order %u stale %u excessive %u API %u, "
                 "avg excluded wall time %.2f ms", s.clock, s.timestamp, s.order, s.stale, s.excessive,
                 s.api, s.excluded / scale);
        g_hint_logged_at = now;
        g_stats = {};
    }
}
#else
void SampleScheduler() {}
void PerfHintThread(const char*) {}
FrameHint PerfHintFrame(int64_t, int64_t, int64_t) { return {}; }
void PerfHintComplete(const FrameHint&, HintDurations) {}
#endif
}  // namespace dsr::platform
