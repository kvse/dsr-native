#pragma once
// Mods (settings menu "Mods" tab), laid out as for Switch emulators (LayeredFS):
//   <mods>/<Mod name>/romfs/...   files that replace or add to the game's files (same paths as in the game folder)
//                                 also files inside dvdbnd0 / dvdbnd1, by their path there: romfs/msg/ENGLISH/...
//                                 (runtime/archive_overlay.h)
//   <mods>/<Mod name>/exefs/...   code patches: <build id>.ips (IPS / IPS32) and .pchtxt (IPSwitch text)
// A mod folder may sit deeper, as emulators keep them (load/01004AB00A260800/<Mod name>/romfs,
// contents/01004AB00A260800/romfs, a folder inside the folder a .zip unpacked to): any folder holding romfs/ or exefs/
// within three levels counts, named by its path below <mods>. settings.txt `mods_order` lists mods first-wins
// (a|b|c; those not listed follow, by name) and `mods_off` the ones turned off. Read once at game start.

#include <cstdint>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

namespace dsr::mods {

struct Mod {
    std::string id;     // path below <mods>, '/'-separated: the key in mods_order / mods_off
    std::string dir;    // host folder holding romfs/ and/or exefs/
    bool enabled = true;
};

// The mods found under `root`, in priority order (first wins), with `enabled` from the settings.
std::vector<Mod> Scan(const std::string& root, const std::string& order, const std::string& off);

// Scans, indexes the enabled mods' romfs files and logs them. At game start, before the game mounts its files.
void Start(const std::string& root, const std::string& order, const std::string& off);

// A game file (path inside the game folder, e.g. "movww/frpg_title.mp4") supplied by an enabled mod: its host path.
// Folders that exist only in a mod are found too.
bool FindRom(const std::string& rel, std::string* host);
// The enabled mods' host folders for a game folder (first wins), for listings merged with the game's own.
std::vector<std::string> RomDirs(const std::string& rel);

// Applies the enabled mods' exefs patches for the game build `build_id_hex` to the loaded main module (lowest
// priority first, so the first mod wins). Before the runtime's own game fixes, which then see the changed code and
// leave it alone.
void ApplyExefs(const std::string& build_id_hex);

// One byte patch: `offset` in the loaded image (the NSO header already taken off).
struct BytePatch {
    uint64_t offset = 0;
    std::vector<uint8_t> bytes;
};
// IPS / IPS32 file -> patches (offsets made image-relative: IPS offsets count the 0x100-byte NSO header).
bool ParseIps(const std::vector<uint8_t>& file, std::vector<BytePatch>* out, std::string* err);
// IPSwitch .pchtxt -> patches for `build_id_hex` (empty when the file is for another build). Honours @nsobid,
// @flag offset_shift, @enabled / @disabled and @stop; values are hex bytes or a "quoted string".
bool ParsePchtxt(const std::string& text, const std::string& build_id_hex, std::vector<BytePatch>* out,
                 std::string* err);
// True if an exefs file name (without extension) names this build: either is a prefix of the other once trailing
// zeros are dropped, at least 16 hex digits.
bool BuildIdMatches(const std::string& name, const std::string& build_id_hex);

}  // namespace dsr::mods
