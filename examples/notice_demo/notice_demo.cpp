// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal NXP plugin showing host-rendered player notices:
// - discover nxp.notice through get_interface, never assume it exists;
// - validate the table size, version and callback before using it;
// - fall back to the host log when the interface is absent;
// - use all severity levels, including optional success;
// - reuse the caller's text buffer immediately after posting;
// - report a background task without touching rendering from the worker thread.
#include "nxp/nxp.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

namespace {

const NxpHostApi* g_host = nullptr;
const NxpNoticeApi* g_notice = nullptr;
std::atomic<bool> g_stop{false};
std::thread g_worker;

const NxpNoticeApi* valid_notice_table(const void* raw) {
    if (!raw) return nullptr;
    const auto* table = static_cast<const NxpNoticeApi*>(raw);
    // Check the declared size first: never read post from a shorter table.
    if (table->size < NXP_NOTICE_API_V1_SIZE) return nullptr;
    if (table->version < 1 || !table->post) return nullptr;
    return table;
}

void notify_or_log(int level, const char* text) {
    if (!text || !*text) return;
    if (g_notice && g_notice->post) {
        g_notice->post(level, text);
        return;
    }
    // Fallback hosts: log severity stays in the log's vocabulary; success and
    // unknown notice styles become informational log lines.
    if (g_host && g_host->log) {
        const int log_level =
            (level == NXP_NOTICE_SUCCESS || level < NXP_LOG_ERROR || level > NXP_LOG_DEBUG) ? NXP_LOG_INFO : level;
        g_host->log(g_host, log_level, text);
    }
}

int plugin_init(const NxpHostApi* host) {
    g_host = host;
    g_notice = valid_notice_table(host ? nxp_get_interface(host, NXP_INTERFACE_NOTICE, 1) : nullptr);

    if (!g_notice) notify_or_log(NXP_LOG_INFO, "Notice demo: host has no nxp.notice; using the log fallback");
    notify_or_log(NXP_LOG_INFO, "Notice demo: informational notice");
    notify_or_log(NXP_LOG_WARN, "Notice demo: warning notice");
    notify_or_log(NXP_LOG_ERROR, "Notice demo: error notice");
    notify_or_log(NXP_NOTICE_SUCCESS, "Notice demo: success notice");

    // The host copies the text before post returns, so the caller may reuse its
    // buffer immediately. This is stack storage, not a static string literal.
    char reusable[64];
    std::snprintf(reusable, sizeof(reusable), "%s", "Notice demo: buffer copied before reuse");
    notify_or_log(NXP_LOG_INFO, reusable);
    std::memset(reusable, 'x', sizeof(reusable) - 1);

    // Background work: notify_or_log copies or consumes the text before it
    // returns on the host side. The worker never draws and never touches a
    // renderer. shutdown() joins it so it cannot outlive this module.
    if (g_worker.joinable()) g_worker.join();
    g_stop.store(false);
    g_worker = std::thread([] {
        for (int i = 0; i < 40 && !g_stop.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (!g_stop.load()) notify_or_log(NXP_LOG_WARN, "Notice demo: background task finished");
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
    "0.2.0",
    "Shows host-rendered player notifications, all severity levels, buffer reuse, capability fallback and a safe background notice.",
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
