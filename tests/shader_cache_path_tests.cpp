// Each shader translator version has its own cache file (hle/nvn/shader_cache_path.h).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "hle/nvn/shader_cache_path.h"

namespace fs = std::filesystem;
using namespace dsr::hle::nvn;

static int g_failed = 0;
#define EXPECT(c) \
    do { \
        if (!(c)) { \
            printf("shader_cache_path: line %d: %s\n", __LINE__, #c); \
            g_failed++; \
        } \
    } while (0)

static void Write(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static std::string Read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
// A cache file as ShaderDiskCache writes it: magic, version (24 bytes), info size, flags, entries.
static std::string File(const char* version, uint32_t flags, const std::string& entries) {
    std::string s("DSRSHC01", 8);
    char v[24] = {};
    snprintf(v, sizeof(v), "%s", version);
    s.append(v, sizeof(v));
    const uint32_t tail[2] = {123, flags};
    s.append(reinterpret_cast<const char*>(tail), sizeof(tail));
    return s + entries;
}

int RunShaderCachePathTests() {
    g_failed = 0;
    const fs::path dir = fs::temp_directory_path() / "dsr_shader_cache_path_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string d = dir.string();
    const fs::path old = dir / "shaders_spirv.bin";

    // One file per version and per pvr_safe setting.
    const std::string a = ShaderCachePath(d, "tr-aaaa", 0), b = ShaderCachePath(d, "tr-bbbb", 0);
    const std::string safe = ShaderCachePath(d, "tr-aaaa", 1);
    EXPECT(a != b && a != safe && b != safe);
    EXPECT(a == ShaderCachePath(d, "tr-aaaa", 0));
    EXPECT(fs::path(a).parent_path() == dir);

    // The single file of earlier builds: taken over by its own version only, and left where it is.
    Write(old, File("tr-aaaa", 0, "entries"));
    PrepareShaderCache(d, "tr-bbbb", 0);
    EXPECT(!fs::exists(b));
    PrepareShaderCache(d, "tr-aaaa", 1);
    EXPECT(!fs::exists(safe));
    PrepareShaderCache(d, "tr-aaaa", 0);
    EXPECT(Read(a) == File("tr-aaaa", 0, "entries"));
    EXPECT(Read(old) == File("tr-aaaa", 0, "entries"));

    // Taken over once: what the version has added since is not replaced.
    Write(a, File("tr-aaaa", 0, "entries and more"));
    PrepareShaderCache(d, "tr-aaaa", 0);
    EXPECT(Read(a) == File("tr-aaaa", 0, "entries and more"));

    // Going to another version and back keeps both.
    Write(b, File("tr-bbbb", 0, "b"));
    PrepareShaderCache(d, "tr-bbbb", 0);
    PrepareShaderCache(d, "tr-aaaa", 0);
    EXPECT(Read(a) == File("tr-aaaa", 0, "entries and more") && Read(b) == File("tr-bbbb", 0, "b"));

    // A damaged or cut off old file is not taken over.
    fs::remove(a);
    Write(old, "DSRSHC01");
    PrepareShaderCache(d, "tr-aaaa", 0);
    EXPECT(!fs::exists(a));
    Write(old, "XXXXXXXX" + File("tr-aaaa", 0, "").substr(8));
    PrepareShaderCache(d, "tr-aaaa", 0);
    EXPECT(!fs::exists(a));
    fs::remove(old);

    // Only the versions used last are kept (the current one and three others); other files are not touched.
    fs::remove(b);
    const auto now = fs::file_time_type::clock::now();
    for (int i = 0; i < 6; i++) {
        const fs::path p = ShaderCachePath(d, ("tr-old" + std::to_string(i)).c_str(), 0);
        Write(p, "x");
        fs::last_write_time(p, now - std::chrono::hours(10 + i));  // old0 is the newest
    }
    Write(dir / "vk_preload_1.bin", "x");
    Write(dir / "shaders_spirv.bin", "x");
    fs::last_write_time(dir / "shaders_spirv.bin", now - std::chrono::hours(99));
    // The current one is the oldest by date: kept all the same, and marked as used now.
    const fs::path cur = ShaderCachePath(d, "tr-old5", 0);
    PrepareShaderCache(d, "tr-old5", 0);
    EXPECT(fs::exists(cur) && fs::last_write_time(cur) > now - std::chrono::hours(1));
    for (int i = 0; i < 5; i++) EXPECT(fs::exists(ShaderCachePath(d, ("tr-old" + std::to_string(i)).c_str(), 0)) == (i < 3));
    EXPECT(fs::exists(dir / "vk_preload_1.bin") && fs::exists(dir / "shaders_spirv.bin"));

    // A folder that is not there: nothing happens.
    PrepareShaderCache((dir / "missing").string(), "tr-aaaa", 0);
    EXPECT(!fs::exists(dir / "missing"));
    fs::remove_all(dir, ec);
    return g_failed;
}
