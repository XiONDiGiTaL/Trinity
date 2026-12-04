// SPDX-License-Identifier: GPL-3.0-or-later
#include "capture_queue.h"

#include <algorithm>
#include <cstring>

namespace trinity::capture {
namespace {

bool ends_with_png(const std::string& path) {
    if (path.size() < 4) return false;
    std::string tail = path.substr(path.size() - 4);
    std::transform(tail.begin(), tail.end(), tail.begin(), [](unsigned char c) { return static_cast<char>(c | 0x20); });
    return tail == ".png";
}

}  // namespace

CaptureQueue::CaptureQueue(Dispatch dispatch) : dispatch_(std::move(dispatch)) {}

bool CaptureQueue::valid_path(const char* utf8_path, std::string* why) {
    auto reject = [why](const char* reason) {
        if (why) *why = reason;
        return false;
    };
    if (!utf8_path || !*utf8_path) return reject("path is empty");
    const size_t length = std::strlen(utf8_path);
    if (length > kMaxPathBytes) return reject("path is too long");
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8_path); *p; ++p) {
        if (*p < 0x20 || *p == 0x7f) return reject("path contains a control character");
    }
    if (!ends_with_png(utf8_path)) return reject("path is not a .png file");
    // Reject traversal as accident prevention, not as a sandbox: a plugin is
    // native code and can call the platform file APIs directly.
    const std::string path(utf8_path);
    size_t at = 0;
    while (at <= path.size()) {
        const size_t sep = path.find_first_of("/\\", at);
        const std::string part = path.substr(at, sep == std::string::npos ? std::string::npos : sep - at);
        if (part == "..") return reject("path contains a .. component");
        if (sep == std::string::npos) break;
        at = sep + 1;
    }
    if (why) why->clear();
    return true;
}

uint32_t CaptureQueue::request(const char* utf8_path) {
    if (!valid_path(utf8_path)) return 0;
    // No dispatch is a host that cannot capture at all: answer the ABI's "cannot
    // capture" with no id rather than invent a request that is already failed.
    // A host in that state must not publish the interface (see hosts/capture/).
    if (!dispatch_) return 0;
    const std::string path(utf8_path);
    uint32_t id = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        do {
            id = next_id_++;
        } while (id == 0 || entries_.count(id) != 0);
        entries_[id] = Entry{};
        prune_locked();
    }
    if (!dispatch_(id, path)) {
        complete(id, false, "the host could not queue the capture");
        return id;
    }
    return id;
}

int CaptureQueue::status(uint32_t id) const {
    std::lock_guard<std::mutex> lock(mu_);
    const auto it = entries_.find(id);
    return it == entries_.end() ? NXP_CAPTURE_UNKNOWN : it->second.state;
}

std::string CaptureQueue::error(uint32_t id) const {
    std::lock_guard<std::mutex> lock(mu_);
    const auto it = entries_.find(id);
    return it == entries_.end() ? std::string() : it->second.error;
}

void CaptureQueue::complete(uint32_t id, bool ok, const char* error) {
    std::lock_guard<std::mutex> lock(mu_);
    const auto it = entries_.find(id);
    if (it == entries_.end() || it->second.state != NXP_CAPTURE_PENDING) return;
    it->second.state = ok ? NXP_CAPTURE_WRITTEN : NXP_CAPTURE_FAILED;
    it->second.error = ok ? std::string() : (error && *error ? error : "capture failed");
    prune_locked();
}

size_t CaptureQueue::outstanding() const {
    std::lock_guard<std::mutex> lock(mu_);
    size_t n = 0;
    for (const auto& [id, entry] : entries_) {
        (void)id;
        if (entry.state == NXP_CAPTURE_PENDING) ++n;
    }
    return n;
}

void CaptureQueue::prune_locked() {
    // Completed entries only: a pending request must keep its id until the host
    // reports the write, even if a plugin asks for many pictures at once.
    while (entries_.size() > kMaxRemembered) {
        auto oldest = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.state == NXP_CAPTURE_PENDING) continue;
            oldest = it;
            break;
        }
        if (oldest == entries_.end()) return;
        entries_.erase(oldest);
    }
}

}  // namespace trinity::capture
