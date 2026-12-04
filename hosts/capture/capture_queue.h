// SPDX-License-Identifier: GPL-3.0-or-later
// Host-side request bookkeeping for the optional nxp.capture interface.
//
// The host owns the pixels: it takes the next presented frame from its renderer
// (EmblemWeave, fefw-recomp and ObeliskChamber all capture the presented frame
// rather than the window) and writes the PNG. This class adds what those
// one-shot paths lack: a request id, a pending/written/failed state and a thread-
// safe status lookup, so a plugin can ask for a picture without blocking the
// render thread.
//
// The compatibility adapter (hosts/compat) does not expose nxp.capture: it runs
// inside the plugin DLL and has no access to the host renderer.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>

#include "nxp/nxp.h"

namespace trinity::capture {

// Hands a queued request to the host's renderer. Called on the thread that
// called request(); it must return quickly and must not wait for the GPU. It is
// expected to call complete() later, from any thread, when the file is written or
// the write fails. Returning false marks the request failed immediately.
using Dispatch = std::function<bool(uint32_t id, const std::string& path)>;

class CaptureQueue {
public:
    // Requests kept for status() after they finish. A host may keep more; the
    // ABI promises at least 32.
    static constexpr size_t kMaxRemembered = 128;
    static constexpr size_t kMaxPathBytes = 4096;

    explicit CaptureQueue(Dispatch dispatch);

    CaptureQueue(const CaptureQueue&) = delete;
    CaptureQueue& operator=(const CaptureQueue&) = delete;

    // Queues a PNG write of `utf8_path`. Returns a nonzero request id, or 0 when
    // the path is rejected or the queue has no dispatch at all (the host cannot
    // capture, so there is nothing to ask). A dispatch that refuses this one
    // request keeps the id and reports NXP_CAPTURE_FAILED through status(), so a
    // plugin can tell a refused request from an unknown id.
    uint32_t request(const char* utf8_path);

    // One of NXP_CAPTURE_UNKNOWN / PENDING / WRITTEN / FAILED.
    int status(uint32_t id) const;

    // The failure text for a request, or an empty string. Host diagnostics only;
    // the ABI has no error string.
    std::string error(uint32_t id) const;

    // Called by the host when the write finished (ok) or failed. Unknown or
    // already finished ids are ignored, so a double completion cannot flip a
    // written request back to failed.
    void complete(uint32_t id, bool ok, const char* error = nullptr);

    size_t outstanding() const;

    // Rejects null/empty paths, paths over kMaxPathBytes, control characters,
    // ".." components and paths that do not end in ".png". Writes the reason to
    // `why` when given.
    static bool valid_path(const char* utf8_path, std::string* why = nullptr);

private:
    struct Entry {
        int state = NXP_CAPTURE_PENDING;
        std::string error;
    };

    void prune_locked();

    mutable std::mutex mu_;
    Dispatch dispatch_;
    std::map<uint32_t, Entry> entries_;
    uint32_t next_id_ = 1;
};

// A convenience for hosts whose PNG writer runs on a worker thread and reports
// completion through a callback: binds the queue to that writer.
using Completion = std::function<void(uint32_t id, bool ok, const char* error)>;

}  // namespace trinity::capture
