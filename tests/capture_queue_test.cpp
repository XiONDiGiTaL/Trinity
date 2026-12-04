// SPDX-License-Identifier: GPL-3.0-or-later
// Host-side tests for nxp.capture request bookkeeping
// (hosts/capture/capture_queue.cpp). The PNG writer itself is the host's; this
// checks the request id, path rules and status lifecycle a plugin sees.
#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "capture_queue.h"

using namespace trinity::capture;

namespace {

int g_failures = 0;

void expect(bool condition, const char* what) {
    if (condition) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++g_failures;
}

void test_paths() {
    std::string why;
    expect(CaptureQueue::valid_path("shot.png", &why), "a bare name ending in .png is accepted");
    expect(CaptureQueue::valid_path("E:/EmblemWeave/shots/Trinity.PNG", &why), "a Windows path with an upper-case suffix is accepted");
    expect(CaptureQueue::valid_path("/home/user/shots/a.png", &why), "a POSIX path is accepted");
    expect(CaptureQueue::valid_path("folder/my shot.png", &why), "a space in the name is accepted");

    expect(!CaptureQueue::valid_path(nullptr, &why), "a null path is rejected");
    expect(!CaptureQueue::valid_path("", &why), "an empty path is rejected");
    expect(!CaptureQueue::valid_path("shot.jpg", &why), "a non-png suffix is rejected");
    expect(!CaptureQueue::valid_path("shot.png.tmp", &why), "a temporary suffix is rejected");
    expect(!CaptureQueue::valid_path("../shot.png", &why), "a leading .. component is rejected");
    expect(!CaptureQueue::valid_path("shots/../../shot.png", &why), "an embedded .. component is rejected");
    expect(!CaptureQueue::valid_path("shots/..\\shot.png", &why), "a .. component with a backslash is rejected");
    expect(!CaptureQueue::valid_path("shot\n.png", &why), "a control character is rejected");
    const std::string long_path(CaptureQueue::kMaxPathBytes, 'a');
    expect(!CaptureQueue::valid_path((long_path + ".png").c_str(), &why), "an over-long path is rejected");
}

void test_lifecycle() {
    std::vector<std::pair<uint32_t, std::string>> dispatched;
    CaptureQueue queue([&dispatched](uint32_t id, const std::string& path) {
        dispatched.emplace_back(id, path);
        return true;
    });

    const uint32_t first = queue.request("shots/first.png");
    expect(first != 0, "a valid request gets an id");
    expect(dispatched.size() == 1 && dispatched[0].first == first, "the host receives the id and path");
    expect(queue.status(first) == NXP_CAPTURE_PENDING, "a new request is pending");
    expect(queue.outstanding() == 1, "pending requests are counted");

    queue.complete(first, true);
    expect(queue.status(first) == NXP_CAPTURE_WRITTEN, "a completion marks the request written");
    expect(queue.error(first).empty(), "a written request has no error");
    expect(queue.outstanding() == 0, "the completed request is no longer outstanding");

    const uint32_t second = queue.request("shots/second.png");
    expect(second != 0 && second != first, "ids do not repeat");
    queue.complete(second, false, "disk full");
    expect(queue.status(second) == NXP_CAPTURE_FAILED, "a failed write is reported");
    expect(queue.error(second) == "disk full", "the failure text is kept");

    queue.complete(second, true);
    expect(queue.status(second) == NXP_CAPTURE_FAILED, "a late success cannot rewrite a failure");

    expect(queue.status(0) == NXP_CAPTURE_UNKNOWN, "id 0 is unknown");
    expect(queue.status(9999) == NXP_CAPTURE_UNKNOWN, "an unknown id is unknown");

    expect(queue.request("../escape.png") == 0, "a rejected path returns no id");
    expect(dispatched.size() == 2, "a rejected path is not dispatched");
}

void test_dispatch_failure() {
    CaptureQueue queue([](uint32_t, const std::string&) { return false; });
    const uint32_t id = queue.request("shot.png");
    expect(id != 0, "a request the host cannot queue still gets an id");
    expect(queue.status(id) == NXP_CAPTURE_FAILED, "a refused dispatch fails immediately");
    expect(!queue.error(id).empty(), "the failure has a reason");

    // A host with no dispatch cannot capture at all, so it answers 0 like the ABI's
    // "the host cannot capture": no id, and nothing left pending behind it.
    CaptureQueue empty(nullptr);
    expect(empty.request("shot.png") == 0, "a host without a capture path returns no id");
    expect(empty.outstanding() == 0, "the refused-by-absence request is not pending");
    expect(empty.status(1) == NXP_CAPTURE_UNKNOWN, "a host without a capture path knows no ids");
}

void test_history_is_bounded() {
    CaptureQueue queue([](uint32_t, const std::string&) { return true; });
    uint32_t last = 0;
    for (int i = 0; i < 200; ++i) {
        last = queue.request("shot.png");
        queue.complete(last, true);
    }
    expect(queue.status(last) == NXP_CAPTURE_WRITTEN, "the most recent request is still known");
    size_t known = 0;
    for (uint32_t id = 1; id <= 200; ++id) {
        if (queue.status(id) != NXP_CAPTURE_UNKNOWN) ++known;
    }
    expect(known <= CaptureQueue::kMaxRemembered, "completed history stays bounded");
    expect(known >= 32, "the ABI's promise of the last 32 requests holds");
    expect(CaptureQueue::kMaxRemembered >= 32, "the host keeps at least the promised history");
}

void test_threads() {
    std::atomic<bool> stop{false};
    CaptureQueue queue([&stop](uint32_t, const std::string&) { return !stop.load(); });
    std::atomic<int> requests{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&queue, &requests, t] {
            for (int i = 0; i < 100; ++i) {
                const uint32_t id = queue.request("shot.png");
                if (id == 0) continue;
                ++requests;
                expect(queue.status(id) != NXP_CAPTURE_UNKNOWN, "a request is visible while it is pending");
                queue.complete(id, (i % 7) != 0, (i % 7) == 0 ? "synthetic failure" : nullptr);
            }
        });
    }
    for (auto& thread : threads) thread.join();
    expect(requests.load() == 400, "every request got an id");
    expect(queue.outstanding() == 0, "no request is left pending");
}

}  // namespace

int main() {
    test_paths();
    test_lifecycle();
    test_dispatch_failure();
    test_history_is_bounded();
    test_threads();
    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS: nxp.capture requests (ids, path rules, pending/written/failed, bounded history)\n");
    return 0;
}
