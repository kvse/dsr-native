#pragma once
// The file the translated shaders are kept in (shader/shader_disk_cache.h): one per shader translator version and
// pvr_safe setting. With a single file, a build with another translator started it over, and so did going back:
// pipelines saved for the preload were then skipped for want of their shaders, and objects popped in again.
//
// Not part of shader_disk_cache.h on purpose: that file counts towards the translator version (CMakeLists.txt), so
// a change there gives everybody an empty cache.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace dsr::hle::nvn {

inline std::string ShaderCachePath(const std::string& dir, const char* version, uint32_t flags) {
    return dir + (std::string("/shaders_spirv_") + version) + ((flags & 1) ? "_safe.bin" : ".bin");
}

namespace shader_cache_detail {
// The start of ShaderDiskCache's header (another layout there means another translator version).
struct Head {
    char magic[8];
    char version[24];
    uint32_t info_size;
    uint32_t flags;
};
// The single file of earlier builds, if this version wrote it: copied, so that those builds keep it.
inline void TakeOver(const std::string& dir, const std::string& path, const char* version, uint32_t flags) {
    namespace fs = std::filesystem;
    const std::string old = dir + "/shaders_spirv.bin", tmp = path + ".tmp";
    Head have{}, want{};
    memcpy(want.magic, "DSRSHC01", sizeof(want.magic));
    strncpy(want.version, version, sizeof(want.version) - 1);
    want.flags = flags;
    {
        std::ifstream f(old, std::ios::binary);
        if (!f.read(reinterpret_cast<char*>(&have), sizeof(have))) return;
    }
    if (memcmp(have.magic, want.magic, sizeof(have.magic)) != 0
        || memcmp(have.version, want.version, sizeof(have.version)) != 0 || have.flags != want.flags)
        return;
    // Under another name until it is complete (the app closed while copying).
    std::error_code ec;
    if (fs::copy_file(old, tmp, fs::copy_options::overwrite_existing, ec)) fs::rename(tmp, path, ec);
    if (ec) fs::remove(tmp, ec);
}
}  // namespace shader_cache_detail

// Before the cache is opened: takes over the earlier single file, and deletes the versions not used for longest.
inline void PrepareShaderCache(const std::string& dir, const char* version, uint32_t flags) {
    namespace fs = std::filesystem;
    constexpr size_t kKeepOthers = 3;
    const std::string path = ShaderCachePath(dir, version, flags);
    std::error_code ec;
    if (!fs::exists(path, ec)) shader_cache_detail::TakeOver(dir, path, version, flags);
    fs::last_write_time(path, fs::file_time_type::clock::now(), ec);  // used now
    std::vector<std::pair<fs::file_time_type, fs::path>> others;
    fs::directory_iterator it(dir, ec);
    for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
        const fs::path& p = it->path();
        const std::string name = p.filename().string();
        if (name.rfind("shaders_spirv_", 0) != 0 || p.extension() != ".bin" || p == path) continue;
        std::error_code e;
        const fs::file_time_type t = fs::last_write_time(p, e);
        if (!e) others.emplace_back(t, p);
    }
    std::sort(others.begin(), others.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = kKeepOthers; i < others.size(); i++) fs::remove(others[i].second, ec);
}

}  // namespace dsr::hle::nvn
