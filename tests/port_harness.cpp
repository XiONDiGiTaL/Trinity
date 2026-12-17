// SPDX-License-Identifier: GPL-3.0-or-later
// Loads each real Linux port through dlopen and calls its NxModApi entry points with a synthetic v6 host table.
// This proves the ELF loads, its imports resolve, and the entry points can be entered safely without game data.
// It is not gameplay verification: no game executable is mapped, so mods are expected to decline or wait.
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "nxp/nxp.h"
#include "nxrt/mod_api.h"

namespace {

std::vector<std::string> g_logs;

void stub_log(const NxModApi*, int, const char* text) {
    if (text) g_logs.emplace_back(text);
}
uint32_t stub_hook(uint64_t, NxModInlineFn, void*) { return 0; }
uint32_t stub_hook_site(uint64_t, NxModSiteFn, void*) { return 0; }
int stub_hook_remove(uint32_t) { return 0; }
uint64_t stub_call_guest(Ctx*, uint64_t, const uint64_t*, int) { return 0; }
int stub_is_mapped(uint64_t, uint64_t) { return 0; }
void stub_on_frame(NxModFrameFn, void*) {}
int stub_is_function(uint64_t) { return 0; }
uint64_t stub_make_function(NxModFunctionFn, void*) { return 0; }
int stub_make_writable(uint64_t, uint64_t) { return 0; }
int stub_edit_file(const char*, NxModFileFn, void*) { return 1; }
uint32_t stub_mod_count() { return 0; }
const char* stub_mod_folder(uint32_t) { return nullptr; }
int64_t stub_read_file(const char*, void*, uint64_t) { return -1; }
int stub_write_file(const char*, const void*, uint64_t) { return 0; }
int64_t stub_zstd_decompress(const void*, uint64_t, void*, uint64_t) { return -1; }
int64_t stub_zstd_compress(const void*, uint64_t, void*, uint64_t, int) { return -1; }
void* stub_alloc(uint64_t size) { return std::calloc(1, static_cast<size_t>(size)); }
void stub_free(void* p) { std::free(p); }
int stub_add_panel(const char*, NxModPanelFn, void*) { return 1; }
int stub_panel_visible() { return 0; }

int input_hold(const char*) { return 1; }
void input_release(const char*) {}
void input_mouse(float* dx, float* dy) { if (dx) *dx = 0; if (dy) *dy = 0; }
int input_pad(uint32_t* buttons, int16_t axes[6]) {
    if (buttons) *buttons = 0;
    if (axes) std::memset(axes, 0, sizeof(int16_t) * 6);
    return 0;
}
int input_key(uint32_t) { return 0; }

const void* stub_get_interface(const NxModApi* api, const char* name, uint32_t version) {
    if (!name || version > 1) return nullptr;
    if (std::strcmp(name, "nxp.nxmod") == 0) return api;
    if (std::strcmp(name, "nxp.input") == 0) {
        static NxpInputApi table{};
        table.size = sizeof(table);
        table.version = 1;
        table.hold = &input_hold;
        table.release = &input_release;
        table.mouse_delta = &input_mouse;
        table.pad = &input_pad;
        table.key_down = &input_key;
        return &table;
    }
    return nullptr;
}

NxModApi synthetic_api() {
    NxModApi api{};
    api.version = 6;
    api.size = sizeof(api);
    api.game_id = "fefw";
    api.main_base = 0x100000000ull;
    api.log = &stub_log;
    api.hook_inline = &stub_hook;
    api.hook_mid = &stub_hook_site;
    api.hook_entry = &stub_hook_site;
    api.hook_remove = &stub_hook_remove;
    api.call_guest = &stub_call_guest;
    api.is_mapped = &stub_is_mapped;
    api.on_frame = &stub_on_frame;
    api.is_function = &stub_is_function;
    api.make_function = &stub_make_function;
    api.make_writable = &stub_make_writable;
    api.edit_file = &stub_edit_file;
    api.mod_count = &stub_mod_count;
    api.mod_folder = &stub_mod_folder;
    api.read_file = &stub_read_file;
    api.write_file = &stub_write_file;
    api.zstd_decompress = &stub_zstd_decompress;
    api.zstd_compress = &stub_zstd_compress;
    api.alloc = &stub_alloc;
    api.free_mem = &stub_free;
    api.add_panel = &stub_add_panel;
    api.panel_visible = &stub_panel_visible;
    api.get_interface = &stub_get_interface;
    return api;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: port_harness <port.so>...\n");
        return 2;
    }
    int failures = 0;
    int ports_checked = 0;
    const std::filesystem::path mod_dir = std::filesystem::temp_directory_path() /
        ("trinity-port-harness-" + std::to_string(static_cast<unsigned long>(getpid())));
    std::error_code ec;
    std::filesystem::create_directories(mod_dir, ec);
    for (int i = 1; i < argc; ++i) {
        const std::string path = argv[i];
        const std::string name = std::filesystem::path(path).filename().string();
        if (name.size() >= 6 && name.substr(name.size() - 6) == ".sites") {
            std::ifstream in(path, std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const bool has_bid = text.find("@nsobid ") != std::string::npos;
            bool has_site = false;
            size_t pos = 0;
            while (pos < text.size()) {
                size_t end = text.find_first_of("\r\n", pos);
                if (end == std::string::npos) end = text.size();
                const std::string line = text.substr(pos, end - pos);
                if (line.rfind("inline ", 0) == 0 || line.rfind("mid ", 0) == 0 || line.rfind("entry ", 0) == 0) has_site = true;
                pos = end + 1;
            }
            if (!has_bid || !has_site) {
                std::printf("FAIL %s: .sites file needs @nsobid and at least one hook site\n", name.c_str());
                ++failures;
            } else {
                std::printf("PASS %s: @nsobid and hook site present\n", name.c_str());
                ++ports_checked;
            }
            continue;
        }
        g_logs.clear();
        dlerror();
        void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        const char* err = dlerror();
        if (!handle) {
            std::printf("FAIL %s: dlopen failed: %s\n", name.c_str(), err ? err : "unknown error");
            ++failures;
            continue;
        }
        auto init = reinterpret_cast<NxModInitFn>(dlsym(handle, "nxmod_init"));
        auto early = reinterpret_cast<NxModEarlyFn>(dlsym(handle, "nxmod_early"));
        if (!init) {
            std::printf("FAIL %s: nxmod_init export missing\n", name.c_str());
            ++failures;
            dlclose(handle);
            continue;
        }
        NxModApi api = synthetic_api();
        int early_rc = -1;
        if (early) early_rc = early(&api, mod_dir.string().c_str());
        const int init_rc = init(&api, mod_dir.string().c_str());
        std::printf("PASS %s: dlopen=ok nxmod_init=present early=%d init=%d logs=%zu\n",
                    name.c_str(), early_rc, init_rc, g_logs.size());
        ++ports_checked;
        dlclose(handle);
    }
    std::filesystem::remove_all(mod_dir, ec);
    if (failures) {
        std::printf("port_harness: %d port(s) failed to load\n", failures);
        return 1;
    }
    std::printf("port_harness: all %d item(s) loaded/validated and port entry points were entered (synthetic host, no game data)\n", ports_checked);
    return 0;
}
