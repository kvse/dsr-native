#pragma once
// Single files inside the game's big archives (dvdbnd0 / dvdbnd1), replaced without touching the archives.
//
// An archive is an index (.bhd5: path hash -> size, offset) and a data file (.bdt). When an enabled mod or a language
// pack has a file the index knows (romfs/msg/ENGLISH/item.msgbnd.dcx -> /msg/ENGLISH/item.msgbnd.dcx), the game is
// given an index in which that entry points past the end of the .bdt, and reads there return the replacement. The
// player's files are only read.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dsr::archive {

struct Replacement {
    std::string path;  // inside the archive, any case, '/' separators: "msg/ENGLISH/item.msgbnd.dcx"
    std::string host;  // file holding the new contents (as stored in the archive: DCX and all)
};

// The archives' path hash: h = h * 37 + c over the lower-case path with a leading '/'.
uint32_t PathHash(const std::string& path);

// The part of an archive's data file that lies past its real end.
struct Extra {
    struct Piece {
        int64_t offset = 0, size = 0;  // in the enlarged data file
        std::string host;              // read when the game reads it: a mod can hold gigabytes
    };
    int64_t real_size = 0;  // the .bdt on disk
    int64_t size = 0;       // with the pieces
    std::vector<Piece> pieces;
    // Copies [off, off + size) of the added part (off >= real_size) to out, zeros between pieces; returns the bytes
    // copied: less than size at the end, 0 if a replacement can no longer be read.
    size_t Read(int64_t off, void* out, size_t size) const;
};

// Points the entries of `index` (a .bhd5's bytes) at the replacements it knows; the first replacement of a path wins.
// Returns the added data, or null (index untouched) if none applies or the index is not one we understand.
std::shared_ptr<const Extra> Patch(std::vector<uint8_t>* index, int64_t bdt_size,
                                   const std::vector<Replacement>& replacements, std::vector<std::string>* applied);

// At game start: the archives of `game_dir` against the enabled mods' files, then those below `lang_dir` (may be empty).
// Mods win. Call after mods::Start.
void Start(const std::string& game_dir, const std::string& lang_dir);

// For a file the game opens (path inside the game folder): the patched index bytes, or the added data of a .bdt.
// Both null for everything else.
struct Opened {
    std::shared_ptr<const std::vector<uint8_t>> index;
    std::shared_ptr<const Extra> extra;
};
Opened Find(const std::string& rel);

}  // namespace dsr::archive
