// One-shot window snapshots with Windows Graphics Capture (PoC-03), plus the icon-card fallback.
// The D3D device is created on demand and released when idle, so an idle app holds no GPU memory.
#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "common/canvas.h"

namespace wp {

class SnapshotEngine {
public:
    SnapshotEngine();
    ~SnapshotEngine();

    // Captures all given windows in parallel. Minimized/hidden windows are skipped (no frame would
    // arrive). Result[i] is empty when capture failed; the caller then uses an icon card.
    std::vector<Image> Capture(const std::vector<HWND>& windows, int targetWidth);

    // The same, off the calling thread (one capture at a time, in order): when done, `msg` is posted to
    // `notify` with a Done* as lParam, which the receiver deletes. Folding a pile doesn't wait on it.
    struct Done {
        uint64_t token = 0;
        std::vector<HWND> windows;
        std::vector<Image> images;
    };
    void CaptureAsync(const std::vector<HWND>& windows, int targetWidth, HWND notify, UINT msg, uint64_t token);

    // Releases the D3D device if unused for `idleMs`. Call periodically.
    void ReleaseIfIdle(double idleMs);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Card with the app icon and window title, used when a snapshot is unavailable.
Image MakeIconCard(HWND hwnd, int w, int h);

}  // namespace wp
