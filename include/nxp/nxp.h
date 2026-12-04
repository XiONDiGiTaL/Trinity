/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * NXP: the unified plugin ABI shared by EmblemWeave, fefw-recomp and
 * ObeliskChamber.
 *
 * A plugin exports exactly one discovery function:
 *
 *     NXP_EXPORT const NxpPluginDesc* nxp_get_plugin(uint32_t host_abi_version);
 *
 * The host calls it once, checks the descriptor's abi_version and size, then
 * calls descriptor->init(host). The host calls descriptor->shutdown() once if
 * it supports orderly unload; a plugin must also tolerate process exit without
 * shutdown.
 *
 * Every structure that crosses the boundary starts with `size` and `version`.
 * Members are appended, never reordered or removed. A host or plugin must check
 * the size of a table before reading a member added after the version it was
 * written for. Optional capabilities are discovered with host->get_interface.
 *
 * All strings are UTF-8. Host-owned strings and interface tables remain valid
 * until the plugin's shutdown (or process exit). Plugin-owned strings passed to
 * the host remain valid for the duration of the call; the host must copy any
 * string it keeps. No allocation crosses the boundary unless the interface says
 * so explicitly.
 */
#ifndef NXP_NXP_H
#define NXP_NXP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NXP_ABI_VERSION 1u

#define NXP_INTERFACE_UI "nxp.ui"
#define NXP_INTERFACE_SETTINGS "nxp.settings"
#define NXP_INTERFACE_FILES "nxp.files"
#define NXP_INTERFACE_FRAME "nxp.frame"
#define NXP_INTERFACE_HOST "nxp.host"
#define NXP_INTERFACE_NXMOD "nxp.nxmod"
#define NXP_INTERFACE_INPUT "nxp.input"
#define NXP_INTERFACE_CAPTURE "nxp.capture"

#define NXP_PLUGIN_ENTRY "nxp_get_plugin"

/* Result codes for plugin initialization. A host logs the code and the
 * plugin's own diagnostic message; zero is success. */
#define NXP_OK 0
#define NXP_ERR_ARGUMENT 1
#define NXP_ERR_UNSUPPORTED 2
#define NXP_ERR_INIT 3
#define NXP_ERR_HOST_ABI 4

/* Capability bits. get_interface is authoritative; these bits are a cheap
 * first look and may be a superset of what a particular interface version
 * supports. */
#define NXP_CAP_HOST_INFO (1u << 0)
#define NXP_CAP_LOG (1u << 1)
#define NXP_CAP_UI_PANEL (1u << 2)
#define NXP_CAP_UI_WIDGETS (1u << 3)
#define NXP_CAP_SETTINGS (1u << 4)
#define NXP_CAP_FILES (1u << 5)
#define NXP_CAP_FRAME (1u << 6)
/* Appended: the compatibility adapter found the loaded Trinity registry.
 * get_interface remains authoritative; the registry is optional. */
#define NXP_CAP_REGISTRY (1u << 7)
/* Appended: nxp.nxmod can return the host's legacy NxModApi table. The
 * interface is still discovered through get_interface, never assumed. */
#define NXP_CAP_NXMOD (1u << 8)
/* Appended: the host can lend the player's input to one plugin at a time.
 * Advisory; get_interface("nxp.input") is authoritative. */
#define NXP_CAP_INPUT (1u << 9)
/* Appended: the host can write the presented frame to a PNG. Advisory;
 * get_interface("nxp.capture") is authoritative. */
#define NXP_CAP_CAPTURE (1u << 10)
/* Appended: nxp.host carries the game's configured language. Advisory; a host
 * that does not know the language leaves the member NULL and this bit clear. */
#define NXP_CAP_GAME_LANGUAGE (1u << 11)

typedef enum NxpLogLevel {
    NXP_LOG_ERROR = 0,
    NXP_LOG_WARN = 1,
    NXP_LOG_INFO = 2,
    NXP_LOG_DEBUG = 3
} NxpLogLevel;

typedef struct NxpHostApi NxpHostApi;
typedef struct NxpUiCanvas NxpUiCanvas;

typedef void (*NxpLogFn)(const NxpHostApi* host, int level, const char* message);
/* Names are ASCII and case-sensitive. A host returns the requested interface
 * version or a compatible later version, or NULL. The returned table starts
 * with size and version; check both before reading a member. */
typedef const void* (*NxpGetInterfaceFn)(const NxpHostApi* host, const char* name, uint32_t version);

/* The host-provided root table. `plugin_dir` is the absolute UTF-8 directory
 * the host loaded this plugin from. The plugin may use it for diagnostics, but
 * should use the files interface for relative asset access. */
struct NxpHostApi {
    uint32_t abi_version;
    uint32_t size;
    const char* host_id;       /* "emblemweave", "fefw-recomp", "obelisk-chamber", or a compatible id */
    const char* host_name;     /* human-readable */
    const char* host_version;  /* host release or host API description */
    const char* plugin_dir;
    uint32_t capabilities;
    NxpLogFn log;
    NxpGetInterfaceFn get_interface;
};

#define NXP_HOST_API_V1_SIZE (offsetof(NxpHostApi, get_interface) + sizeof(NxpGetInterfaceFn))

/* ---- nxp.ui, version 1 -------------------------------------------------- */

/* The immediate-mode canvas passed to a panel callback. The host owns it for
 * the duration of the callback. Widget labels are UTF-8; make them unique with
 * a "##suffix" that the host hides. Functions returning int return 1 when the
 * player changed the value or pressed the button this frame.
 *
 * The host controls fonts, colours, spacing, scaling, controller navigation and
 * clipping. A plugin must not assume a particular widget size or draw outside
 * the callback.
 *
 * Headings, selectable rows and progress bars are compositions of separator,
 * button and a disabled slider. They stay plugin-side until a host primitive
 * (text input, images) needs a new canvas version; do not bump the version for
 * aliases. See docs/NXP.md. */
struct NxpUiCanvas {
    uint32_t size;
    uint32_t version;
    void (*text)(const char* text);
    void (*text_disabled)(const char* text);
    void (*text_colored)(uint32_t rgba, const char* text);
    int (*checkbox)(const char* label, int* value);
    int (*slider_float)(const char* label, float* value, float min, float max, const char* format);
    int (*slider_int)(const char* label, int* value, int min, int max, const char* format);
    int (*button)(const char* label);
    void (*same_line)(void);
    void (*separator)(const char* label);
    void (*begin_disabled)(int disabled);
    void (*end_disabled)(void);
    int (*tree_node)(const char* label, int default_open);
    void (*tree_pop)(void);
    void (*tooltip)(const char* text);
};

typedef void (*NxpPanelFn)(const NxpUiCanvas* ui, void* user);

typedef struct NxpUiApi {
    uint32_t size;
    uint32_t version;
    /* Adds a section to the host's Mods/Plugins surface. Returns 1 on success.
     * The title is copied. The callback runs on the host's presenting thread,
     * not the game's main thread. The panel lives until shutdown. */
    int (*panel_add)(const char* title, NxpPanelFn fn, void* user);
    /* 1 while the host's plugin surface is on screen. Safe from any thread. */
    int (*panel_visible)(void);
} NxpUiApi;

#define NXP_UI_API_V1_SIZE (offsetof(NxpUiApi, panel_visible) + sizeof(int (*)(void)))

/* ---- nxp.settings, version 1 ------------------------------------------- */

/* Persisted key/value settings owned by the host. Keys are ASCII identifiers
 * ([A-Za-z0-9_.-]); values are UTF-8 without embedded NULs. Implementations
 * must be thread-safe. get_string returns the full value length excluding the
 * terminating NUL, or -1 on error; it truncates the output safely. set_*
 * returns 1 on success. flush returns 1 when the current values reached durable
 * storage. A host may implement this in memory and still return 1. */
typedef struct NxpSettingsApi {
    uint32_t size;
    uint32_t version;
    int (*get_int)(const char* key, int fallback);
    int (*set_int)(const char* key, int value);
    int (*get_string)(const char* key, char* out, uint32_t cap, const char* fallback);
    int (*set_string)(const char* key, const char* value);
    int (*flush)(void);
} NxpSettingsApi;

#define NXP_SETTINGS_API_V1_SIZE (offsetof(NxpSettingsApi, flush) + sizeof(int (*)(void)))

/* ---- nxp.files, version 1 ---------------------------------------------- */

/* File access scoped to the plugin's directory. Relative paths use '/' and may
 * not contain "." or ".." components. read_file returns the whole file size
 * (even when cap is smaller) or -1. write_file replaces the file and returns 1
 * on success. The host must not let a plugin escape plugin_dir through this
 * interface. */
typedef struct NxpFileApi {
    uint32_t size;
    uint32_t version;
    int64_t (*read_file)(const char* path, void* buf, uint64_t cap);
    int (*write_file)(const char* path, const void* data, uint64_t size);
} NxpFileApi;

#define NXP_FILE_API_V1_SIZE (offsetof(NxpFileApi, write_file) + sizeof(int (*)(const char*, const void*, uint64_t)))

/* ---- nxp.frame, version 1 ---------------------------------------------- */

typedef void (*NxpFrameFn)(void* user);

/* Calls fn(user) once per presented frame on the game's main thread, in
 * registration order. Used for work that must not run on the panel thread.
 * Returns 1 on success. The callback lives until shutdown. */
typedef struct NxpFrameApi {
    uint32_t size;
    uint32_t version;
    int (*on_frame)(NxpFrameFn fn, void* user);
} NxpFrameApi;

#define NXP_FRAME_API_V1_SIZE (offsetof(NxpFrameApi, on_frame) + sizeof(int (*)(NxpFrameFn, void*)))

/* ---- nxp.input, version 1 ----------------------------------------------- */

/* The host keeps ownership of input routing. hold() asks it to stop delivering
 * controller, keyboard and mouse input to the game and to serve this plugin
 * instead; the host decides whether the request is granted.
 *
 * hold returns 1 when the caller owns input after the call (including when it
 * already did), 0 when the request is refused. Ownership is exclusive per
 * process: while one plugin holds input another plugin's hold returns 0. hold is
 * idempotent and one release() releases it, so a plugin cannot capture input by
 * calling hold twice. release() from a plugin that does not own input does
 * nothing; one plugin can never release another's hold.
 *
 * plugin_id is the plugin's stable id (see NxpPluginDesc.id). A host that can
 * bind the interface to the module it loaded should reject a mismatched id
 * instead of trusting the argument.
 *
 * The host releases every hold when it shuts down, when the owning plugin's
 * init fails, and when the plugin is unloaded. The current hosts never unload a
 * plugin, so a plugin must release input it no longer needs; a host must not
 * leave input captured because a plugin forgot.
 *
 * The optional members are only present when the host fills them; check the
 * table size and each pointer. mouse_delta returns the movement accumulated
 * since the last call and clears it. pad returns 1 and fills buttons (SDL
 * gamepad button bits) and six axes (SDL stick and trigger order) when a pad is
 * connected. key_down returns 1 while the key with that SDL scancode is held.
 * All three return 0 when the host has no such input. */
typedef struct NxpInputApi {
    uint32_t size;
    uint32_t version;
    int (*hold)(const char* plugin_id);
    void (*release)(const char* plugin_id);
    /* Appended optional capabilities. */
    void (*mouse_delta)(float* dx, float* dy);
    int (*pad)(uint32_t* buttons, int16_t axes[6]);
    int (*key_down)(uint32_t sdl_scancode);
} NxpInputApi;

/* The required part: hold and release. */
#define NXP_INPUT_API_V1_CORE_SIZE (offsetof(NxpInputApi, release) + sizeof(void (*)(const char*)))
#define NXP_INPUT_API_V1_SIZE (offsetof(NxpInputApi, key_down) + sizeof(int (*)(uint32_t)))

/* ---- nxp.capture, version 1 --------------------------------------------- */

/* Asynchronous capture of the frame the host presents, written as PNG by the
 * host. request_png queues the request and returns a nonzero id, or 0 when the
 * path is rejected or the host cannot capture. It never waits for the file.
 *
 * status(id) returns one of the NXP_CAPTURE_* values below and never blocks. A
 * request moves from pending to written or failed exactly once; unknown ids and
 * ids the host no longer remembers return NXP_CAPTURE_UNKNOWN. A host keeps at
 * least the 32 most recent requests.
 *
 * The path is UTF-8. It must end in ".png" and may not contain ".." path
 * components. A host may require an absolute path or resolve a bare name inside
 * its own screenshots folder; that rule is part of its documented behaviour, not
 * of this ABI. The host creates missing parent directories only when it says so. */
#define NXP_CAPTURE_UNKNOWN 0
#define NXP_CAPTURE_PENDING 1
#define NXP_CAPTURE_WRITTEN 2
#define NXP_CAPTURE_FAILED 3

typedef struct NxpCaptureApi {
    uint32_t size;
    uint32_t version;
    uint32_t (*request_png)(const char* utf8_path);
    int (*status)(uint32_t id);
} NxpCaptureApi;

#define NXP_CAPTURE_API_V1_SIZE (offsetof(NxpCaptureApi, status) + sizeof(int (*)(uint32_t)))

/* ---- game language values ----------------------------------------------- */

/* The canonical BCP-47 tags NxpHostInfoApi.game_language may carry. They cover
 * the languages a Nintendo title can be launched with (the nn::settings
 * language order the reference runtimes read through nn::oe), so a host that has
 * a numeric console language maps it to one of these instead of inventing a
 * spelling. Tags compare case-insensitively; a host may return NULL or an empty
 * string when it does not know the language, and a plugin must then use its own
 * default. */
#define NXP_LANGUAGE_JA_JP "ja-JP"   /* Japanese */
#define NXP_LANGUAGE_EN_US "en-US"   /* AmericanEnglish */
#define NXP_LANGUAGE_FR_FR "fr-FR"   /* French */
#define NXP_LANGUAGE_DE_DE "de-DE"   /* German */
#define NXP_LANGUAGE_IT_IT "it-IT"   /* Italian */
#define NXP_LANGUAGE_ES_ES "es-ES"   /* Spanish */
#define NXP_LANGUAGE_ZH_CN "zh-CN"   /* Chinese */
#define NXP_LANGUAGE_KO_KR "ko-KR"   /* Korean */
#define NXP_LANGUAGE_NL_NL "nl-NL"   /* Dutch */
#define NXP_LANGUAGE_PT_PT "pt-PT"   /* Portuguese */
#define NXP_LANGUAGE_RU_RU "ru-RU"   /* Russian */
#define NXP_LANGUAGE_ZH_TW "zh-TW"   /* Taiwanese */
#define NXP_LANGUAGE_EN_GB "en-GB"   /* BritishEnglish */
#define NXP_LANGUAGE_FR_CA "fr-CA"   /* CanadianFrench */
#define NXP_LANGUAGE_ES_419 "es-419" /* LatinAmericanSpanish */
#define NXP_LANGUAGE_ZH_HANS "zh-Hans" /* SimplifiedChinese */
#define NXP_LANGUAGE_ZH_HANT "zh-Hant" /* TraditionalChinese */
#define NXP_LANGUAGE_PT_BR "pt-BR"   /* BrazilianPortuguese */

/* ---- nxp.host, version 1 ------------------------------------------------ */

/* The host identity as a versioned interface, for plugins that prefer one
 * discovery mechanism over reading fields on the root table. Both describe the
 * same process; get_interface remains authoritative for optional features. */
typedef struct NxpHostInfoApi {
    uint32_t size;
    uint32_t version;
    uint32_t api_version;   /* the underlying NxModApi version; 0 when absent */
    uint32_t abi_version;
    const char* host_id;
    const char* host_name;
    const char* host_version;
    uint32_t capabilities;
    /* Appended: the language the game is configured to use, as a BCP-47 tag
     * ("en-US", "ja-JP", ...), or NULL when the host cannot tell. This is the
     * game's language, not the operating system locale. The string is
     * host-owned and valid for the process lifetime. Only read it when
     * size >= NXP_HOST_INFO_API_V1_LANGUAGE_SIZE; a host that does not know the
     * language must publish the shorter size or NULL, and plugins must fall
     * back to their own default in either case. */
    const char* game_language;
} NxpHostInfoApi;

#define NXP_HOST_INFO_API_V1_SIZE (offsetof(NxpHostInfoApi, capabilities) + sizeof(uint32_t))
#define NXP_HOST_INFO_API_V1_LANGUAGE_SIZE (offsetof(NxpHostInfoApi, game_language) + sizeof(const char*))

/* ---- nxp.nxmod, version 1 ----------------------------------------------- */

/* The shared bridge is the host's own NxModApi table, not a copy and not a
 * second wrapper. It is the one interface whose header order is version then
 * size, because that is NxModApi's existing layout. To read it, include
 * <nxrt/mod_api.h> and cast the get_interface result to const NxModApi*; check
 * version and size before reading members. A plugin that only includes nxp.h
 * can use the root host fields instead. The table is host-owned and valid for
 * the process lifetime. Its get_interface is NULL below API version 6. */
#define NXP_NXMOD_VERSION 1u

/* ---- plugin descriptor -------------------------------------------------- */

/* Optional early callback, appended to NxpPluginDesc without changing
 * NXP_ABI_VERSION. The host has loaded the module but has not set up the game's
 * file system or reached its first frame. Only log, settings, files and
 * get_interface should be used. Return NXP_OK to continue; nonzero declines the
 * plugin. A host that only knows the original descriptor layout must not read
 * this member; check desc->size >= NXP_PLUGIN_DESC_V1_EARLY_SIZE first. */
typedef int (*NxpEarlyFn)(const NxpHostApi* host);

/* Metadata is static and remains valid for the lifetime of the loaded module.
 * id should be a reverse-DNS style stable identifier. version is the plugin's
 * own semantic version; it is not the ABI version. */
typedef struct NxpPluginDesc {
    uint32_t abi_version;
    uint32_t size;
    const char* id;
    const char* name;
    const char* version;
    const char* description;
    int (*init)(const NxpHostApi* host);
    void (*shutdown)(void);
    /* Appended after the original v1 descriptor. May be NULL. */
    NxpEarlyFn early;
} NxpPluginDesc;

typedef const NxpPluginDesc* (*NxpGetPluginFn)(uint32_t host_abi_version);

/* The original v1 descriptor, still accepted from older plugins. */
#define NXP_PLUGIN_DESC_V1_SIZE (offsetof(NxpPluginDesc, shutdown) + sizeof(void (*)(void)))
/* The appended layout; only read `early` when desc->size reaches this. */
#define NXP_PLUGIN_DESC_V1_EARLY_SIZE (offsetof(NxpPluginDesc, early) + sizeof(NxpEarlyFn))

#if defined(_WIN32)
#  ifdef __cplusplus
#    define NXP_EXPORT extern "C" __declspec(dllexport)
#  else
#    define NXP_EXPORT __declspec(dllexport)
#  endif
#elif defined(__cplusplus)
#  define NXP_EXPORT extern "C" __attribute__((visibility("default")))
#else
#  define NXP_EXPORT __attribute__((visibility("default")))
#endif

/* Convenience helpers that keep the ABI checks visible at call sites. */
static inline int nxp_host_has(const NxpHostApi* host, uint32_t capability) {
    return host && (host->capabilities & capability) != 0;
}

static inline const void* nxp_get_interface(const NxpHostApi* host, const char* name, uint32_t version) {
    if (!host || !host->get_interface || !name) return NULL;
    return host->get_interface(host, name, version);
}

/* 1 when `tag` is one of the canonical NXP_LANGUAGE_* tags, compared without
 * regard to case. NULL, an empty string and any other tag return 0: a plugin
 * must then fall back to its own default instead of guessing at the text. */
static inline int nxp_language_known(const char* tag) {
    static const char* const known[] = {
        NXP_LANGUAGE_JA_JP, NXP_LANGUAGE_EN_US, NXP_LANGUAGE_FR_FR, NXP_LANGUAGE_DE_DE, NXP_LANGUAGE_IT_IT,
        NXP_LANGUAGE_ES_ES, NXP_LANGUAGE_ZH_CN, NXP_LANGUAGE_KO_KR, NXP_LANGUAGE_NL_NL, NXP_LANGUAGE_PT_PT,
        NXP_LANGUAGE_RU_RU, NXP_LANGUAGE_ZH_TW, NXP_LANGUAGE_EN_GB, NXP_LANGUAGE_FR_CA, NXP_LANGUAGE_ES_419,
        NXP_LANGUAGE_ZH_HANS, NXP_LANGUAGE_ZH_HANT, NXP_LANGUAGE_PT_BR,
    };
    if (!tag || !*tag) return 0;
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i) {
        size_t n = 0;
        for (;; ++n) {
            unsigned char a = (unsigned char)tag[n];
            unsigned char b = (unsigned char)known[i][n];
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + ('a' - 'A'));
            if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + ('a' - 'A'));
            if (a != b) break;
            if (!a) return 1;
        }
    }
    return 0;
}

#ifdef __cplusplus
}  /* extern "C" */
#endif

#endif /* NXP_NXP_H */
