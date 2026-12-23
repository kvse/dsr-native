#pragma once

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>

#include "common/log.h"

namespace dsr::hle::movie {
enum class Source { Original, Fallback, Failed };

// The game can crash while cleaning up an extractor that never produced a decoder (#171).
// Try a real, short movie once so the normal decoder and end-of-stream path can run.
// Attach takes ownership of the descriptor only on success.
template <typename OpenFallback, typename Attach>
Source OpenSource(const char* host, OpenFallback open_fallback, Attach attach) {
    if (host) {
        const int fd = open(host, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) {
            const int error = errno;
            LOGW("movie", "cannot open %s: errno %d (%s)", host, error, strerror(error));
        } else {
            struct stat st{};
            if (fstat(fd, &st) < 0) {
                const int error = errno;
                LOGW("movie", "cannot stat %s: errno %d (%s)", host, error, strerror(error));
            } else if (!S_ISREG(st.st_mode) || st.st_size <= 0) {
                LOGW("movie", "empty or non-regular movie: %s", host);
            } else if (attach(fd, 0, st.st_size)) {
                return Source::Original;
            }
            close(fd);
        }
    }
    int64_t offset = 0, length = 0;
    const int fd = open_fallback(&offset, &length);
    if (fd >= 0) {
        if (offset >= 0 && length > 0 && attach(fd, offset, length)) return Source::Fallback;
        close(fd);
    }
    return Source::Failed;
}
}  // namespace dsr::hle::movie
