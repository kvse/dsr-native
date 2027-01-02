#pragma once

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace dsr::platform {

// CPU and GPU temperatures from the kernel's thermal zones, for the detailed FPS counter. Many phones close these files
// to apps; handhelds often do not. Each chip has many sensors: the hottest one counts, as in other monitoring tools.
enum class Chip { kNone, kCpu, kGpu };

// What a zone measures, by its type: Qualcomm "cpu-1-7", "cpuss-0", "cpu-0-0-usr", "gpuss-3"; MediaTek "mtktscpu",
// "mtktsgpu", "cpu-big-core0"; Exynos and Tensor "BIG", "MID", "LITTLE", "G3D".
inline Chip ChipOfZone(std::string type) {
    for (char& c : type) c = c >= 'A' && c <= 'Z' ? char(c + 32) : c;
    // Not sensors: throttling helpers with a step or limit in their name, current limits ("lvl"), coldest-of zones.
    for (const char* no : {"step", "lowf", "lvl", "ocp", "virtual", "current"})
        if (type.find(no) != std::string::npos) return Chip::kNone;
    if (type == "big" || type == "mid" || type == "little") return Chip::kCpu;
    if (type == "g3d" || type.rfind("gpu", 0) == 0 || type.rfind("mtktsgpu", 0) == 0 ||
        type.rfind("mtk_gpu", 0) == 0 || type.rfind("mali", 0) == 0)
        return Chip::kGpu;
    if (type.rfind("cpu", 0) == 0 || type.rfind("mtktscpu", 0) == 0 || type.rfind("mtk_cpu", 0) == 0) return Chip::kCpu;
    return Chip::kNone;
}

// A zone's reading in degrees Celsius: thousandths, or whole degrees on some phones. 0 = not a chip that is running.
inline float ZoneDegrees(long v) {
    const float c = v >= 1000 ? float(v) / 1000.0f : float(v);
    return c > 5.0f && c < 130.0f ? c : 0.0f;
}

class ChipTemps {
public:
    explicit ChipTemps(std::string root = "/sys/class/thermal/thermal_zone") : root_(std::move(root)) {}

    // The hottest CPU and GPU sensor now, 0 = not known. The zones are looked up at the first call.
    void Read(float* cpu, float* gpu) {
        *cpu = *gpu = 0;
        if (!looked_) Look();
        for (const auto& [path, chip] : zones_) {
            std::string v;
            if (!Line(path, &v)) continue;
            float* to = chip == Chip::kCpu ? cpu : gpu;
            const float c = ZoneDegrees(std::strtol(v.c_str(), nullptr, 10));
            if (c > *to) *to = c;
        }
    }

private:
    static bool Line(const std::string& path, std::string* out) {
        FILE* f = std::fopen(path.c_str(), "re");
        if (!f) return false;
        char buf[128] = {};
        const bool ok = std::fgets(buf, sizeof buf, f) != nullptr;
        std::fclose(f);
        buf[std::strcspn(buf, "\r\n")] = 0;
        *out = buf;
        return ok;
    }
    void Look() {
        looked_ = true;
        int refused = 0;
        for (int i = 0; i < 150; i++) {
            const std::string dir = root_ + std::to_string(i) + "/";
            std::string type, v;
            errno = 0;
            if (!Line(dir + "type", &type)) {
                if (errno == ENOENT || ++refused >= 5) break;  // closed: each try is a line in Android's log
                continue;
            }
            const Chip chip = ChipOfZone(type);
            if (chip == Chip::kNone) continue;
            errno = 0;
            if (Line(dir + "temp", &v)) zones_.emplace_back(dir + "temp", chip);
            else if (errno == EACCES && ++refused >= 5 && zones_.empty()) break;
        }
    }

    std::string root_;
    bool looked_ = false;
    std::vector<std::pair<std::string, Chip>> zones_;
};

}  // namespace dsr::platform
