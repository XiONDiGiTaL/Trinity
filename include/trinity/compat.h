// SPDX-License-Identifier: GPL-3.0-or-later
// Trinity Compat: read a mod package and say what it is, what it needs, and what a host can do with it.
//
// The host owns downloading, extracting, installing, enabling and the build. Trinity owns the part that must agree
// across hosts: what a package contains, which format each part is in, which compatibility class it falls into, and
// the exact reason when it cannot be used. A host that shows its own answer instead of this one will drift.
//
// Nothing here executes a file from the package. Analysis reads names, sizes and a bounded prefix of each file.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace trinity::compat {

constexpr uint32_t kApiVersion = 1;

// ---- what a package is ------------------------------------------------------------------------------------------------

/// Where the package came from. It changes the wording, never the rules: a GameBanana archive and a folder a user
/// unzipped are analysed the same way.
enum class Source { Folder, Archive, GameBanana, Unknown };

/// The platform the package was built for. `Switch` means a real console or an emulator running the same content;
/// `Emulator` means the package depends on an emulator's own loader or memory layout.
enum class Platform { Switch, Emulator, Native, Unknown };

/// The compatibility class of one component, or of the whole package. Ordered from least to most work.
enum class Status {
    Direct,              ///< install as it is
    Preparation,         ///< normalise or convert before installing
    BuildIntegration,    ///< the host must apply it while it builds
    RuntimeIntegration,  ///< a Trinity runtime capability or native hook is needed
    NativePortRequired,  ///< cannot be translated automatically, but an equivalent could be written
    Unsupported,         ///< no reliable integration exists
};

const char* to_string(Status status);
const char* to_string(Source source);
const char* to_string(Platform platform);

/// True when the package can be installed at all (Direct, Preparation, BuildIntegration or RuntimeIntegration).
bool installable(Status status);

// ---- components -------------------------------------------------------------------------------------------------------

enum class ComponentKind {
    RomFs,             ///< game files under a LayeredFS-style tree
    ExeFsPatch,        ///< IPS, IPS32 or PCHTXT patch against the original executable
    ExeFsCode,         ///< a native module the runtime loads (NXP plugin or NxModApi mod)
    HookSites,         ///< a `.sites` file: hook addresses in the original executable
    NativePlugin,      ///< a Trinity/NXP plugin package with a manifest
    EmulatorScript,    ///< a script an emulator would run
    EmulatorConfig,    ///< emulator configuration the mod depends on
    Metadata,          ///< manifest, readme, licence, changelog
    Unknown,
};

const char* to_string(ComponentKind kind);

/// One part of a package. A package may hold several: a RomFS tree plus an IPS patch plus a code mod is normal.
struct Component {
    ComponentKind kind = ComponentKind::Unknown;
    Status status = Status::Unsupported;
    std::string detail;                 ///< one sentence for a user: "12 game files under romfs/"
    std::vector<std::string> files;     ///< relative paths, bounded by AnalyzeOptions::max_files_per_component
    std::string reason;                 ///< why this status, in the words the host should show
    bool needs_build = false;
    bool needs_runtime = false;
    uint64_t bytes = 0;
};

// ---- the package ------------------------------------------------------------------------------------------------------

/// Everything a host needs to decide what to do, and to explain it. Fields that the package does not state stay empty;
/// nothing is guessed and then presented as fact.
struct Package {
    uint32_t api_version = kApiVersion;

    std::string root;                   ///< the folder that was analysed
    std::string name;                   ///< folder name, or the package title from a manifest
    Source source = Source::Unknown;
    Platform platform = Platform::Unknown;

    std::string author;                 ///< from a manifest, when it states one
    std::string version;
    std::string target_game;            ///< e.g. "fefw", when a manifest or a patch names it
    std::string target_build;           ///< the executable build the patches were made for

    std::vector<Component> components;
    std::vector<std::string> dependencies;   ///< other mods or plugins the package needs
    std::vector<std::string> capabilities;   ///< NXP interfaces or host capabilities it asks for
    std::vector<std::string> conversions;    ///< operations a host or Trinity can perform on it
    std::vector<std::string> unsupported;    ///< exact incompatibilities, one sentence each
    std::vector<std::string> notes;          ///< facts that are not problems

    Status status = Status::Unsupported;     ///< the package's own class: the most demanding component
    std::string summary;                     ///< one line for a list row
    bool installable = false;
    uint64_t files = 0;                      ///< files seen
    uint64_t bytes = 0;                      ///< bytes seen
};

// ---- analysis ---------------------------------------------------------------------------------------------------------

struct AnalyzeOptions {
    /// Where the package came from. It changes the wording of the report, never the rules.
    Source source = Source::Folder;
    /// The build the host's executable has, when it knows it. A patch for another build is reported, not applied.
    std::string host_build;
    /// The game id the host targets, e.g. "fefw". Used only to compare with what the package states.
    std::string host_game;
    /// The host id a plugin manifest must list, e.g. "emblemweave". Empty skips that check.
    std::string host_id;
    /// Refuse a package larger than this. A mod is small; a bomb is not.
    uint64_t max_bytes = 8ull << 30;
    /// Refuse a package with more files than this.
    uint64_t max_files = 60000;
    /// How many paths to keep per component for the report. Analysis still counts every file.
    size_t max_files_per_component = 64;
    /// Follow symbolic links. Off by default: a link can point outside the package.
    bool follow_links = false;
};

/// Analyse a folder. Never throws for a bad package: an unreadable folder comes back as Unsupported with the reason.
Package analyze(const std::string& root, const AnalyzeOptions& options = {});

/// The report a host shows and logs. Stable keys; see docs/COMPAT.md.
std::string to_json(const Package& package);

// ---- format helpers, exposed for hosts and for tests ------------------------------------------------------------------

/// What an IPS or IPS32 patch holds. `valid` is false when the header or a record is malformed.
struct IpsPatch {
    bool valid = false;
    bool wide = false;          ///< IPS32: 4-byte offsets
    uint32_t records = 0;
    uint64_t bytes = 0;         ///< bytes the patch writes, after RLE expansion
    std::string error;          ///< why it is invalid
};

IpsPatch parse_ips(const std::vector<uint8_t>& bytes);

/// What a PCHTXT patch holds. `build` is the `@nsobid-…` value, empty when the file does not name one.
struct PchtxtPatch {
    bool valid = false;
    std::string build;
    uint32_t records = 0;
    uint64_t bytes = 0;
    std::string error;
};

PchtxtPatch parse_pchtxt(const std::string& text);

/// The mod entry points a native module may export. A DLL with none of them is not a code mod.
bool has_mod_entry(const std::vector<uint8_t>& bytes);

/// A build id a file name carries: 32 or 40 hex digits, upper case. Empty when the name has none.
std::string build_from_name(const std::string& name);

}  // namespace trinity::compat
