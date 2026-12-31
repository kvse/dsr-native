// Frame captures (L3 + R3): what a captured frame does differently from a played one.
//
// Until 2026-12-31 a capture cleared its targets with separate commands, made no early depth copies and counted the
// pixels of every draw. On Qualcomm's own driver (Adreno 740, 512.676) such a frame lost a 128x128 square of its
// depth-only pass that the played frames around it had: the capture showed a fault of its own. By default a captured
// frame is now drawn like a played one; `capture_changes` brings the parts back one by one.
#pragma once

namespace dsr::hle::nvn {

enum CapturePart : int {
    kCaptureClears = 1,       // targets cleared by separate commands instead of by the pass
    kCaptureDepthCopies = 2,  // no depth copies made early, at a pass's start
    kCaptureCounts = 4,       // an occlusion query around every draw (the "samples passed" lines)
};

inline bool CaptureChanges(bool capturing, int setting, int part) { return capturing && (setting & part) != 0; }

}  // namespace dsr::hle::nvn
