#include "runtime/archive_overlay.h"

#include <dirent.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <unordered_map>

#include "common/log.h"
#include "runtime/mods.h"

namespace dsr::archive {
namespace {
constexpr const char* kTag = "archive";
constexpr int64_t kAlign = 0x1000;               // the archives align entries to 16
constexpr int64_t kMaxFile = int64_t(256) << 20;  // a replacement larger than any file of the game is a mistake

uint32_t U32(const std::vector<uint8_t>& d, size_t at) {
    uint32_t v;
    memcpy(&v, d.data() + at, 4);
    return v;
}
uint64_t U64(const std::vector<uint8_t>& d, size_t at) {
    uint64_t v;
    memcpy(&v, d.data() + at, 8);
    return v;
}

bool ReadAll(const std::string& path, size_t max, std::vector<uint8_t>* out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    struct stat st;
    bool ok = fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && uint64_t(st.st_size) <= max;
    if (ok) {
        out->resize(size_t(st.st_size));
        ok = fread(out->data(), 1, out->size(), f) == out->size();
    }
    fclose(f);
    return ok;
}

// The byte position of each entry (16 bytes: hash, size, offset u64) by hash. False if this is no index we know.
bool Entries(const std::vector<uint8_t>& d, std::unordered_map<uint32_t, size_t>* out) {
    if (d.size() < 32 || memcmp(d.data(), "BHD5", 4) != 0 || d[4] != 0xFF) return false;
    const uint32_t buckets = U32(d, 16);
    const uint64_t at = U64(d, 24);
    if (at > d.size() || buckets > (d.size() - at) / 16) return false;
    for (uint32_t b = 0; b < buckets; b++) {
        const uint32_t count = U32(d, at + b * 16);
        const uint64_t off = U64(d, at + b * 16 + 8);
        if (off > d.size() || count > (d.size() - off) / 16) return false;
        for (uint32_t i = 0; i < count; i++) (*out)[U32(d, off + i * 16)] = size_t(off) + i * 16;
    }
    return !out->empty();
}

void List(const std::string& dir, const std::string& rel, std::vector<Replacement>* out) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        const std::string host = dir + "/" + e->d_name, r = rel.empty() ? e->d_name : rel + "/" + e->d_name;
        struct stat st;
        if (stat(host.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) List(host, r, out);
        else out->push_back({r, host});
    }
    closedir(d);
}

struct Archive {
    std::shared_ptr<const std::vector<uint8_t>> index;
    std::shared_ptr<const Extra> extra;
};
std::mutex g_m;
std::unordered_map<std::string, Archive> g_archives;  // "dvdbnd1"
}  // namespace

uint32_t PathHash(const std::string& path) {
    uint32_t h = 0;
    auto add = [&](char c) {
        if (c == '\\') c = '/';
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        h = h * 37 + uint8_t(c);
    };
    if (path.empty() || (path[0] != '/' && path[0] != '\\')) add('/');
    for (char c : path) add(c);
    return h;
}

size_t Extra::Read(int64_t off, void* out, size_t n) const {
    if (off < real_size || off >= size) return 0;
    n = size_t(std::min<int64_t>(int64_t(n), size - off));
    memset(out, 0, n);
    const int64_t end = off + int64_t(n);
    for (const Piece& p : pieces) {
        const int64_t a = std::max(off, p.offset), b = std::min(end, p.offset + p.size);
        if (a >= b) continue;
        const int fd = open(p.host.c_str(), O_RDONLY | O_CLOEXEC);
        size_t done = 0;
        const size_t want = size_t(b - a);
        while (fd >= 0 && done < want) {
            const ssize_t r = pread(fd, static_cast<uint8_t*>(out) + (a - off) + done, want - done,
                                    a - p.offset + int64_t(done));
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            done += size_t(r);
        }
        const int err = errno;
        if (fd >= 0) close(fd);
        if (done != want) {
            LOGE(kTag, "%s: reading a replaced file failed after %zu of %zu bytes: %s", p.host.c_str(), done, want,
                 fd < 0 || err ? strerror(err) : "it became shorter");
            return 0;
        }
    }
    return n;
}

std::shared_ptr<const Extra> Patch(std::vector<uint8_t>* index, int64_t bdt_size,
                                   const std::vector<Replacement>& replacements, std::vector<std::string>* applied) {
    std::unordered_map<uint32_t, size_t> entries;
    if (bdt_size <= 0 || !Entries(*index, &entries)) return nullptr;
    auto extra = std::make_shared<Extra>();
    extra->real_size = extra->size = bdt_size;
    std::set<uint32_t> done;
    for (const Replacement& r : replacements) {
        const uint32_t h = PathHash(r.path);
        const auto it = entries.find(h);
        if (it == entries.end() || done.count(h)) continue;
        Extra::Piece p;
        struct stat st;
        if (stat(r.host.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > kMaxFile ||
            access(r.host.c_str(), R_OK) != 0) {
            LOGW(kTag, "%s: cannot use %s (empty, too large or unreadable)", r.path.c_str(), r.host.c_str());
            continue;
        }
        done.insert(h);
        p.offset = (extra->size + kAlign - 1) / kAlign * kAlign;
        p.host = r.host;
        p.size = st.st_size;
        extra->size = p.offset + p.size;
        const uint32_t size = uint32_t(p.size);
        const uint64_t off = uint64_t(p.offset);
        memcpy(index->data() + it->second + 4, &size, 4);
        memcpy(index->data() + it->second + 8, &off, 8);
        extra->pieces.push_back(std::move(p));
        if (applied) applied->push_back(r.path);
    }
    if (extra->pieces.empty()) return nullptr;
    // The last entry reads as any other: the game may round a read up to its own block size.
    extra->size = (extra->size + kAlign - 1) / kAlign * kAlign;
    return extra;
}

void Start(const std::string& game_dir, const std::string& lang_dir) {
    std::lock_guard<std::mutex> lk(g_m);
    g_archives.clear();
    std::vector<Replacement> all;
    for (const std::string& dir : mods::RomDirs("")) List(dir, "", &all);
    const size_t from_mods = all.size();
    if (!lang_dir.empty()) List(lang_dir, "", &all);
    if (all.empty()) return;
    for (const char* name : {"dvdbnd0", "dvdbnd1"}) {
        // A mod may replace the whole archive: its files are the ones to patch then.
        std::string bhd = game_dir + "/" + name + ".bhd5", bdt = game_dir + "/" + name + ".bdt";
        mods::FindRom(std::string(name) + ".bhd5", &bhd);
        mods::FindRom(std::string(name) + ".bdt", &bdt);
        auto index = std::make_shared<std::vector<uint8_t>>();
        struct stat st;
        if (!ReadAll(bhd, size_t(16) << 20, index.get()) || stat(bdt.c_str(), &st) != 0) {
            LOGW(kTag, "%s: cannot read the archive's index or size: nothing replaced in it", name);
            continue;
        }
        std::vector<std::string> applied;
        auto extra = Patch(index.get(), st.st_size, all, &applied);
        if (!extra) continue;
        LOGI(kTag, "%s: %zu file(s) replaced, %lld KB", name, applied.size(),
             (long long)((extra->size - extra->real_size) >> 10));
        for (size_t i = 0; i < applied.size() && i < 100; i++) LOGI(kTag, "  %s", applied[i].c_str());
        g_archives[name] = Archive{index, extra};
    }
    LOGI(kTag, "%zu file(s) from mods and %zu from the language pack checked against the archives", from_mods,
         all.size() - from_mods);
}

Opened Find(const std::string& rel) {
    Opened o;
    size_t b = 0;
    while (b < rel.size() && (rel[b] == '/' || rel[b] == '\\')) b++;
    const std::string r = rel.substr(b);
    const size_t dot = r.rfind('.');
    if (dot == std::string::npos) return o;
    std::string stem = r.substr(0, dot);
    for (char& c : stem)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    std::lock_guard<std::mutex> lk(g_m);
    const auto it = g_archives.find(stem);
    if (it == g_archives.end()) return o;
    if (strcasecmp(r.c_str() + dot, ".bhd5") == 0) o.index = it->second.index;
    else if (strcasecmp(r.c_str() + dot, ".bdt") == 0) o.extra = it->second.extra;
    return o;
}

}  // namespace dsr::archive
