// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal NXP plugin showing host-rendered player notices:
// - discover nxp.notice through get_interface, never assume it exists;
// - fall back to the host log when the interface is absent;
// - use all severity levels, including optional success;
// - report a background task without touching rendering from the worker thread.
#include "nxp/nxp.h"

#include <atomic>
#include <chrono>
#include <thread>

namespace {

const NxpHostApi* g_host = nullptr;
const NxpNoticeApi* g_notice = nullptr;
std::atomic<bool> g_stop{false};
std::thread g_worker;

void notify_or_log(int level, const char* text) {
    if (!text) return;
    if (g_notice && g_notice->post) {
        g_notice->post(level, text);
        return;
    }
    // Fallback hosts: log severity stays in the log's vocabulary; success is
    // informational.
    if (g_host && g_host->log) {
        const int log_level = level == NXP_NOTICE_SUCCESS ? NXP_LOG_INFO : level;
        g_host->log(g_host, log_level, text);
    }
}

int plugin_init(const NxpHostApi* host) {
    g_host = host;
    g_notice = nullptr;
    if (host && host->get_interface) {
        const void* raw = host->get_interface(host, NXP_INTERFACE_NOTICE, 1);
        if (raw) {
            const auto* table = static_cast<const NxpNoticeApi*>(raw);
            if (table->size >= NXP_NOTICE_API_V1_SIZE && table->version >= 1 && table->post) g_notice = table;
        }
    }
    if (g_notice) {
        notify_or_log(NXP_LOG_INFO, "Notice demo ready");
        notify_or_log(NXP_NOTICE_SUCCESS, "Notice demo: success style");
    } else {
        notify_or_log(NXP_LOG_INFO, "Notice demo: host has no nxp.notice; using the log fallback");
    }

    // Background work: notify_or_log copies or consumes the text before it
    // returns on the host side. The worker never draws and never touches a
    // renderer. shutdown() joins it so it cannot outlive this module.
    g_stop.store(false);
    g_worker = std::thread([] {
        for (int i = 0; i < 40 && !g_stop.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (!g_stop.load()) notify_or_log(NXP_LOG_WARN, "Notice demo: background check finished");
    });
    return NXP_OK;
}

void plugin_shutdown() {
    g_stop.store(true);
    if (g_worker.joinable()) g_worker.join();
    g_notice = nullptr;
    g_host = nullptr;
}

const NxpPluginDesc kDesc = {
    NXP_ABI_VERSION,
    sizeof(NxpPluginDesc),
    "org.trinity.notice-demo",
    "Notice Demo",
    "0.1.0",
    "Shows host-rendered player notifications, capability fallback and a safe background notice.",
    &plugin_init,
    &plugin_shutdown,
    nullptr,
};

}  // namespace

#if defined(_WIN32)
#define NXP_NOTICE_DEMO_EXPORT extern "C" __declspec(dllexport)
#else
#define NXP_NOTICE_DEMO_EXPORT extern "C" __attribute__((visibility("default")))
#endif

NXP_NOTICE_DEMO_EXPORT const NxpPluginDesc* nxp_get_plugin(uint32_t host_abi_version) {
    (void)host_abi_version;
    return &kDesc;
}

// nxmod_init is supplied by hosts/compat/nxmod_adapter.cpp on NxModApi hosts.
