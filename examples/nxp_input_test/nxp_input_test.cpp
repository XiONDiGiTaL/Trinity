// SPDX-License-Identifier: GPL-3.0-or-later
// A small live test plugin for the optional nxp.input and nxp.capture interfaces.
//
// It does one automatic cycle so a gameplay run produces evidence without anyone
// clicking: at frame 300 it asks the host for exclusive input, 60 frames later it
// asks for a PNG of the presented frame, and at frame 600 it releases input. The
// panel repeats any step by hand and shows the result.
//
// Everything it prints goes through nxp.host's log, so the host's log file is the
// record: "nxp.test: input held", "nxp.test: capture 1 written ...", and so on.
// It never reads or writes game memory, and it captures input only while it says
// it does.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "nxp/nxp.h"

namespace {

const NxpHostApi* g_host = nullptr;
const NxpInputApi* g_input = nullptr;
const NxpCaptureApi* g_capture = nullptr;
const NxpFrameApi* g_frame = nullptr;
const NxpUiApi* g_ui = nullptr;

constexpr const char* kPluginId = "org.xion.trinity.nxpinputtest";
constexpr const char* kPluginName = "NXP Input/Capture Test";
constexpr const char* kPluginVersion = "0.1.0";

// The automatic cycle, in frames at the host's rate (about 5 s, 6 s and 10 s at 60 fps).
constexpr uint64_t kHoldFrame = 300;
constexpr uint64_t kCaptureAfterHold = 60;
constexpr uint64_t kReleaseAfterHold = 300;

std::atomic<uint64_t> g_frames{0};
std::atomic<int> g_held{0};
std::atomic<uint64_t> g_auto_start{kHoldFrame};
std::atomic<int> g_auto_done{0};
std::atomic<uint32_t> g_capture_id{0};
std::atomic<int> g_capture_state{NXP_CAPTURE_UNKNOWN};
std::atomic<uint32_t> g_captures_requested{0};
std::atomic<uint32_t> g_captures_written{0};
std::atomic<uint32_t> g_captures_failed{0};
std::atomic<uint32_t> g_holds{0};
std::atomic<uint32_t> g_refusals{0};

void log_line(int level, const char* text) {
    if (g_host && g_host->log) g_host->log(g_host, level, text);
}

void logf_line(int level, const char* fmt, unsigned a = 0, const char* b = nullptr) {
    char buf[640];
    std::snprintf(buf, sizeof(buf), fmt, a, b ? b : "");
    log_line(level, buf);
}

void log_counts(const char* what) {
    char buf[512];
    std::snprintf(buf, sizeof(buf), "nxp.test: %s (%u holds, %u refusals, %u captures requested, %u written, %u failed)", what,
                  g_holds.load(), g_refusals.load(), g_captures_requested.load(), g_captures_written.load(), g_captures_failed.load());
    log_line(NXP_LOG_INFO, buf);
}

const char* state_name(int s) {
    switch (s) {
        case NXP_CAPTURE_PENDING: return "pending";
        case NXP_CAPTURE_WRITTEN: return "written";
        case NXP_CAPTURE_FAILED: return "failed";
        default: return "unknown";
    }
}

const char* capture_path(char* out, size_t cap) {
    const char* dir = g_host && g_host->plugin_dir && *g_host->plugin_dir ? g_host->plugin_dir : ".";
    std::snprintf(out, cap, "%s/nxp-input-test.png", dir);
    return out;
}

void hold_input() {
    if (!g_input) {
        log_line(NXP_LOG_WARN, "nxp.test: host has no nxp.input interface");
        return;
    }
    if (g_input->hold(kPluginId)) {
        g_held.store(1, std::memory_order_relaxed);
        g_holds.fetch_add(1, std::memory_order_relaxed);
        log_line(NXP_LOG_INFO, "nxp.test: input held (the game should stop receiving controller, keyboard and mouse input)");
    } else {
        g_refusals.fetch_add(1, std::memory_order_relaxed);
        log_line(NXP_LOG_WARN, "nxp.test: the host refused the input hold (another plugin owns input, or no game is playing)");
    }
}

void release_input() {
    if (!g_input) return;
    if (!g_held.load(std::memory_order_relaxed)) {
        log_line(NXP_LOG_INFO, "nxp.test: input is not held by this plugin; release is a no-op");
        return;
    }
    g_input->release(kPluginId);
    g_held.store(0, std::memory_order_relaxed);
    log_line(NXP_LOG_INFO, "nxp.test: input released");
}

void request_capture() {
    if (!g_capture) {
        log_line(NXP_LOG_WARN, "nxp.test: host has no nxp.capture interface (is the game playing? the interface appears with the renderer)");
        return;
    }
    char path[1024];
    capture_path(path, sizeof(path));
    const uint32_t id = g_capture->request_png(path);
    if (!id) {
        log_line(NXP_LOG_ERROR, "nxp.test: the host refused the capture request (no renderer, or the path was rejected)");
        return;
    }
    g_capture_id.store(id, std::memory_order_relaxed);
    g_capture_state.store(NXP_CAPTURE_PENDING, std::memory_order_relaxed);
    g_captures_requested.fetch_add(1, std::memory_order_relaxed);
    logf_line(NXP_LOG_INFO, "nxp.test: capture %u requested -> %s", id, path);
}

void poll_capture() {
    const uint32_t id = g_capture_id.load(std::memory_order_relaxed);
    if (!id || !g_capture) return;
    const int s = g_capture->status(id);
    const int was = g_capture_state.exchange(s, std::memory_order_relaxed);
    if (s == was) return;
    if (s == NXP_CAPTURE_WRITTEN) {
        g_captures_written.fetch_add(1, std::memory_order_relaxed);
        char path[1024];
        logf_line(NXP_LOG_INFO, "nxp.test: capture %u written -> %s", id, capture_path(path, sizeof(path)));
        g_capture_id.store(0, std::memory_order_relaxed);
    } else if (s == NXP_CAPTURE_FAILED) {
        g_captures_failed.fetch_add(1, std::memory_order_relaxed);
        logf_line(NXP_LOG_ERROR, "nxp.test: capture %u failed (%s)", id, state_name(s));
        g_capture_id.store(0, std::memory_order_relaxed);
    }
}

// The automatic cycle: one hold, one capture while held, one release.
void automatic(uint64_t n) {
    const uint64_t start = g_auto_start.load(std::memory_order_relaxed);
    if (!start || g_auto_done.load(std::memory_order_relaxed)) return;
    if (n == start) {
        hold_input();
    } else if (n == start + kCaptureAfterHold) {
        request_capture();
    } else if (n == start + kReleaseAfterHold) {
        release_input();
        g_auto_done.store(1, std::memory_order_relaxed);
        log_counts("automatic cycle done");
    }
}

void on_frame(void*) {
    const uint64_t n = g_frames.fetch_add(1, std::memory_order_relaxed);
    poll_capture();
    automatic(n);
}

void draw_panel(const NxpUiCanvas* ui, void*) {
    if (!ui) return;
    ui->text("NXP input / capture test");
    if (g_host) {
        char host[256];
        std::snprintf(host, sizeof(host), "%s (%s)", g_host->host_name ? g_host->host_name : "?",
                      g_host->host_version ? g_host->host_version : "?");
        ui->text_disabled(host);
    }

    ui->separator("Input");
    ui->text(g_held.load() ? "input is held by this plugin: the game gets nothing"
                           : "input is not held: the game gets its input");
    if (ui->button("Hold input##nxp-input-test")) hold_input();
    ui->same_line();
    if (ui->button("Release##nxp-input-test")) release_input();
    if (!g_input) ui->text_disabled("This host has no nxp.input interface.");

    ui->separator("Capture");
    {
        const uint32_t id = g_capture_id.load();
        if (id) {
            char line[256];
            std::snprintf(line, sizeof(line), "capture %u is %s", id, state_name(g_capture_state.load()));
            ui->text(line);
        } else {
            char line[256];
            std::snprintf(line, sizeof(line), "%u requested, %u written, %u failed", g_captures_requested.load(),
                          g_captures_written.load(), g_captures_failed.load());
            ui->text(line);
        }
    }
    if (ui->button("Capture PNG##nxp-input-test")) request_capture();
    {
        char path[1024];
        ui->text_disabled(capture_path(path, sizeof(path)));
    }
    if (!g_capture) ui->text_disabled("This host has no nxp.capture interface (it appears while the game plays).");

    ui->separator("Automatic cycle");
    if (g_auto_done.load()) {
        ui->text_disabled("done: hold at frame 300, capture at 360, release at 600");
        if (ui->button("Run it again##nxp-input-test")) {
            g_auto_start.store(g_frames.load() + 60, std::memory_order_relaxed);
            g_auto_done.store(0, std::memory_order_relaxed);
            log_line(NXP_LOG_INFO, "nxp.test: automatic cycle scheduled again");
        }
    } else {
        ui->text_disabled("scheduled: hold, then capture 60 frames later, then release 300 frames after the hold");
    }
    {
        char line[128];
        std::snprintf(line, sizeof(line), "frames seen: %llu", static_cast<unsigned long long>(g_frames.load()));
        ui->text_disabled(line);
    }
}

int plugin_init(const NxpHostApi* host) {
    if (!host || host->abi_version != NXP_ABI_VERSION || host->size < NXP_HOST_API_V1_SIZE) return NXP_ERR_HOST_ABI;
    g_host = host;

    g_input = static_cast<const NxpInputApi*>(nxp_get_interface(host, NXP_INTERFACE_INPUT, 1));
    if (g_input && (g_input->version < 1 || g_input->size < NXP_INPUT_API_V1_CORE_SIZE || !g_input->hold || !g_input->release)) g_input = nullptr;
    g_capture = static_cast<const NxpCaptureApi*>(nxp_get_interface(host, NXP_INTERFACE_CAPTURE, 1));
    if (g_capture && (g_capture->version < 1 || g_capture->size < NXP_CAPTURE_API_V1_SIZE || !g_capture->request_png || !g_capture->status)) g_capture = nullptr;
    g_frame = static_cast<const NxpFrameApi*>(nxp_get_interface(host, NXP_INTERFACE_FRAME, 1));
    if (g_frame && (g_frame->version < 1 || g_frame->size < NXP_FRAME_API_V1_SIZE || !g_frame->on_frame)) g_frame = nullptr;
    g_ui = static_cast<const NxpUiApi*>(nxp_get_interface(host, NXP_INTERFACE_UI, 1));
    if (g_ui && (g_ui->version < 1 || g_ui->size < NXP_UI_API_V1_SIZE || !g_ui->panel_add)) g_ui = nullptr;

    char hello[512];
    std::snprintf(hello, sizeof(hello), "nxp.test: %s %s on %s (%s); input %s, capture %s, frame %s", kPluginName, kPluginVersion,
                  host->host_id ? host->host_id : "?", host->host_version ? host->host_version : "?", g_input ? "yes" : "no",
                  g_capture ? "yes" : "no", g_frame ? "yes" : "no");
    log_line(NXP_LOG_INFO, hello);
    if (!g_input) log_line(NXP_LOG_WARN, "nxp.test: this run cannot show an input hold without nxp.input");
    if (!g_capture) log_line(NXP_LOG_WARN, "nxp.test: this run cannot show a capture without nxp.capture (it is present only while the game plays)");

    if (g_frame && !g_frame->on_frame(&on_frame, nullptr)) {
        log_line(NXP_LOG_WARN, "nxp.test: the host refused the frame callback; the automatic cycle will not run");
        g_frame = nullptr;
    }
    if (g_ui && !g_ui->panel_add("NXP input / capture test", &draw_panel, nullptr)) {
        log_line(NXP_LOG_WARN, "nxp.test: the host refused the panel");
        g_ui = nullptr;
    }
    return NXP_OK;
}

void plugin_shutdown() {
    // A hold must not outlive the plugin: hosts release it too, but the plugin is
    // the one that asked, so it gives it back here.
    if (g_input && g_held.load(std::memory_order_relaxed)) {
        g_input->release(kPluginId);
        g_held.store(0, std::memory_order_relaxed);
        log_line(NXP_LOG_INFO, "nxp.test: released input at shutdown");
    }
    log_counts("shutdown");
}

const NxpPluginDesc kDesc = {
    NXP_ABI_VERSION,
    sizeof(NxpPluginDesc),
    kPluginId,
    kPluginName,
    kPluginVersion,
    "Live test of nxp.input and nxp.capture: holds input, captures the presented frame as PNG, releases input.",
    &plugin_init,
    &plugin_shutdown,
};

}  // namespace

NXP_EXPORT const NxpPluginDesc* nxp_get_plugin(uint32_t host_abi_version) {
    (void)host_abi_version;
    return &kDesc;
}

// nxmod_init comes from hosts/compat/nxmod_adapter.cpp, linked in by CMake: the
// same DLL is loadable by the EmblemWeave / fefw-recomp / ObeliskChamber loader.
