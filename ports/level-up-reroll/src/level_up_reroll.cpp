/* Adapted from the Level-Up Reroll mod by TSChampion and its MIT-licensed
 * RuntimePatcher package (copyright 2026 kybconnor). See LICENSE.txt. */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <new>

#include <nxrt/mod_api.h>

namespace {
using Address = uint64_t;
constexpr Address CaptureSite = 0x177acf8;
constexpr Address UpdateSite = 0x177c1bc;
constexpr Address LevelUpVtable = 0x20f7320;
constexpr Address ActiveProcs = 0x2206870;
constexpr Address ProcListHead = 0x10;
constexpr Address ProcListCount = 0x18;
constexpr Address ProcNodeObject = 0x18;
constexpr Address LevelUp = 0x6e2680;
constexpr Address ReadStats = 0x6df410;
constexpr Address CompareStats = 0x177cbc0;
constexpr Address SetUpWidget = 0x177cde0;
constexpr Address FindPane = 0x1592df0;
constexpr Address FindChildPane = 0x9e56c0;
constexpr Address FindPaneRaw = 0x1592200;
constexpr Address ReleasePane = 0x1a41fb0;
constexpr Address SetStatDisplay = 0x18c4ee0;
constexpr Address SetText = 0x159f690;
constexpr Address PlayAnimation = 0x1595400;
constexpr Address StopAnimation = 0x1595db0;
constexpr Address IsAnimationPlaying = 0x1596000;
constexpr Address AdvanceAnimation = 0x15969d0;
constexpr Address ArrowEnter = 0x1acc49d;  // UpIn
constexpr Address ArrowIdle = 0x1b11b7d;   // UpWait
constexpr Address ArrowOff = 0x1afe60b;    // UpDownOff
// This SDK stores the live HID registry here for build DB93B0125F48.
// EmblemWeave feeds the active controller and keyboard into player one's FullKey ring.
constexpr Address HidRegistry = 0x7500e89090;
constexpr Address PrimaryPad = 0x20;
constexpr Address FullKeyRing = 0x28;
constexpr Address RingSize = 0x350;
constexpr Address RingIndex = 0x10;
constexpr Address RingCount = 0x18;
constexpr Address RingEntries = 0x20;
constexpr Address RingEntrySize = 0x30;
constexpr Address EntryButtons = 0x10;
constexpr Address EntryAttributes = 0x28;
constexpr uint64_t RingCapacity = 17;
constexpr Address StatPanes = 0x20f74f0;
constexpr Address StatPaneStride = 0x28;
constexpr unsigned StatRows = 10;

constexpr Address UnitInSequence = 0x338;
constexpr Address WidgetInSequence = 0x3a0;
constexpr Address WidgetState = 0x10;
constexpr int32_t WaitingForPlayer = 5;
constexpr Address BonusesInUnit = 0x1d4;
constexpr Address HealthInUnit = 0x1ec;
constexpr Address LevelInUnit = 0x1f2;
constexpr uint64_t RerollButtons = (1ULL << 8) | (1ULL << 7);

using Stats = std::array<int16_t, 11>;
using Bonuses = std::array<int16_t, 9>;
using Health = std::array<int16_t, 2>;

struct Snapshot {
    Address sequence = 0;
    Address unit = 0;
    unsigned level_argument = 0;
    uint8_t level = 0;
    Bonuses bonuses{};
    Health health{};
    Stats stats{};
};

struct PaneRef {
    Address pane;
    Address weak_count;
};

struct StringView {
    Address data;
    uint64_t size;
};

struct Scratch {

    alignas(16) PaneRef status{};
    PaneRef row{};
    PaneRef number{};
    Stats before{};
    Stats after{};
    alignas(16) std::array<uint8_t, 0x30> comparison{};
    char number_pane[12] = "L_NumStatus";
    char gain_pane[8] = "T_NumUp";
    char gain_format[3] = "%d";
    char blank[1] = "";

    StringView number_name{};
};

using Clock = std::chrono::steady_clock;
struct ArrowPlayback {
    Address sequence = 0;
    uint16_t entering_rows = 0;
    Clock::time_point last_frame{};
};

const NxModApi* api = nullptr;
thread_local ArrowPlayback arrows;
thread_local Snapshot captured;
thread_local bool combo_held = false;
thread_local bool reported_ready = false;

Address address(Address offset) { return api->main_base + offset; }

template<class T>
T read(Address pointer) {
    T value{};
    std::memcpy(&value, reinterpret_cast<const void*>(pointer), sizeof(value));
    return value;
}

template<class T>
void write(Address pointer, const T& value) {
    std::memcpy(reinterpret_cast<void*>(pointer), &value, sizeof(value));
}

template<class T>
Address guest_pointer(T* pointer) { return reinterpret_cast<Address>(pointer); }

// Keep temporary guest ABI objects above the stack used by call_guest.
class GuestScratch {
public:
    explicit GuestScratch(Ctx* context) : context_(context), old_sp_(context->x[31]) {
        const Address start = (old_sp_ - sizeof(Scratch)) & ~Address{15};
        if (!api->is_mapped(start, sizeof(Scratch))) {
            return;
        }
        scratch = ::new (reinterpret_cast<void*>(start)) Scratch{};
        context_->x[31] = start;
    }

    ~GuestScratch() { context_->x[31] = old_sp_; }
    GuestScratch(const GuestScratch&) = delete;
    GuestScratch& operator=(const GuestScratch&) = delete;
    Scratch* scratch = nullptr;

private:
    Ctx* context_;
    Address old_sp_;
};

template<class... Args>
Address call(Ctx* c, Address offset, Args... args) {
    const std::array<Address, sizeof...(Args)> registers{static_cast<Address>(args)...};
    return api->call_guest(c, address(offset), registers.data(), static_cast<int>(registers.size()));
}

template<class T, class... Args>
void call_result(Ctx* c, Address offset, T* result, Args... args) {
    const Address saved = c->x[8];
    c->x[8] = guest_pointer(result);
    call(c, offset, args...);
    c->x[8] = saved;
}

void release(Ctx* c, PaneRef& ref) {
    if (ref.weak_count) {
        call(c, ReleasePane, ref.weak_count);
    }
    ref = {};
}

bool valid_sequence(Address sequence) {
    return api->is_mapped(sequence, 0x570)
        && read<Address>(sequence) == address(LevelUpVtable);
}

void capture(Ctx* c, Address, void*) {
    reported_ready = false;
    const Address unit = c->x[0];
    const Address sequence = c->x[19];
    const Address before = c->x[29] - 0x2e;
    if (valid_sequence(sequence) && api->is_mapped(unit, 0x200)
        && read<Address>(sequence + UnitInSequence) == unit
        && api->is_mapped(before, sizeof(Stats))) {
        captured = {
            sequence, unit, static_cast<unsigned>(c->x[1]),
            read<uint8_t>(unit + LevelInUnit), read<Bonuses>(unit + BonusesInUnit),
            read<Health>(unit + HealthInUnit), read<Stats>(before)
        };
        api->log(api, 2, "Reroll trace: captured the pre-roll stats.");
    } else {
        api->log(api, 1, "Reroll trace: the capture hook could not read a valid level-up.");
    }
}

template<class T>
T read_shared(Address pointer) {
    return __atomic_load_n(reinterpret_cast<const T*>(pointer), __ATOMIC_ACQUIRE);
}

struct PadSample {
    uint64_t buttons = 0;
    uint32_t attributes = 0;
    const char* status = nullptr;
};

bool readable(Address pointer, size_t size) {
    MEMORY_BASIC_INFORMATION page{};
    return pointer && VirtualQuery(reinterpret_cast<const void*>(pointer), &page, sizeof(page))
        && page.State == MEM_COMMIT && !(page.Protect & (PAGE_NOACCESS | PAGE_GUARD))
        && pointer + size <= guest_pointer(page.BaseAddress) + page.RegionSize;
}

PadSample sample_controller() {
    if (!readable(HidRegistry, sizeof(Address))) {
        return {0, 0, "SDK registry unavailable"};
    }
    const Address registry = read_shared<Address>(HidRegistry);
    if (!registry || !readable(registry + PrimaryPad, sizeof(Address))) {
        return {0, 0, "primary pad registry unavailable"};
    }
    const Address pad = read_shared<Address>(registry + PrimaryPad);
    const Address ring = pad + FullKeyRing;
    if (!pad || !readable(ring, RingSize)) {
        return {0, 0, "controller ring unavailable"};
    }
    if (read_shared<uint64_t>(ring + RingCount) == 0) {
        return {0, 0, "no controller samples"};
    }
    for (int attempt = 0; attempt < 6; ++attempt) {
        const auto index = read_shared<uint64_t>(ring + RingIndex);
        if (index >= RingCapacity) {
            return {0, 0, "controller ring index is invalid"};
        }
        const Address entry = ring + RingEntries + index * RingEntrySize;
        const auto sequence = read_shared<uint64_t>(entry);
        if (sequence & 1) {
            continue;
        }
        const auto buttons = read_shared<uint64_t>(entry + EntryButtons);
        const auto attributes = read_shared<uint32_t>(entry + EntryAttributes);
        if (sequence == read_shared<uint64_t>(entry)
            && index == read_shared<uint64_t>(ring + RingIndex)) {
            return {buttons, attributes, "sample received"};
        }
    }
    return {0, 0, "controller sample changed while reading"};
}

bool keyboard_chord() {
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId() && (GetAsyncKeyState(VK_F8) & 0x8000);
}

void trace_input(const PadSample& pad) {
    static uint64_t previous_buttons = 0;
    static uint32_t previous_attributes = ~uint32_t{};
    static const char* previous_status = nullptr;
    const auto relevant = pad.buttons & RerollButtons;
    if (relevant != previous_buttons || pad.attributes != previous_attributes || pad.status != previous_status) {
        previous_buttons = relevant;
        previous_attributes = pad.attributes;
        previous_status = pad.status;
        char message[160];
        std::snprintf(message, sizeof(message),
                      "Reroll trace: %s, chord bits=0x%llx, attrs=0x%x.",
                      pad.status, static_cast<unsigned long long>(relevant), pad.attributes);
        api->log(api, 2, message);
    }
}

Address stat_pane_name(unsigned row) {
    return read<Address>(address(StatPanes + row * StatPaneStride));
}

void animate(Ctx* c, Address function, Address pane, Address clip, float frames) {
    const V128 saved = c->v[0];
    c->v[0].f[0] = frames;
    call(c, function, pane, address(clip), 0);
    c->v[0] = saved;
}

uint16_t refresh_stat_panes(Ctx* c, Scratch& scratch, Address root, Address widget) {
    uint16_t entering_rows = 0;
    scratch.number_name = {guest_pointer(scratch.number_pane), sizeof(scratch.number_pane) - 1};
    for (unsigned index = 0; index < StatRows; ++index) {
        const Address stat = widget + 0x34 + index * sizeof(int32_t);
        const int32_t current = read<int32_t>(stat);
        const int32_t previous = read<int32_t>(stat + 0x28);
        const int32_t limit = read<int32_t>(stat + 0x50);
        call_result(c, FindPane, &scratch.row, root, stat_pane_name(index));
        if (scratch.row.pane) {
            const int32_t gain = current - previous;
            call_result(c, FindChildPane, &scratch.number, scratch.row.pane,
                        guest_pointer(&scratch.number_name));
            if (scratch.number.pane) {
                call(c, SetStatDisplay, scratch.number.pane, current, previous, limit, 0, current);
            }
            release(c, scratch.number);

            const Address gain_text = call(c, FindPaneRaw, scratch.row.pane,
                                           guest_pointer(scratch.gain_pane));
            if (gain_text) {
                call(c, SetText, gain_text,
                     guest_pointer(gain > 0 ? scratch.gain_format : scratch.blank), 1,
                     gain > 0 ? gain : 0);
            }

            // Cancel both prior arrow phases so every reroll starts a new
            // entrance and a stat that lost its gain hides its arrow.
            call(c, StopAnimation, scratch.row.pane, address(ArrowEnter), 1);
            call(c, StopAnimation, scratch.row.pane, address(ArrowIdle), 1);
            if (gain > 0) {
                call(c, StopAnimation, scratch.row.pane, address(ArrowOff), 1);
                animate(c, PlayAnimation, scratch.row.pane, ArrowEnter, 1.0f);
                entering_rows |= static_cast<uint16_t>(1u << index);
            } else {
                animate(c, PlayAnimation, scratch.row.pane, ArrowOff, 1.0f);
            }
        }
        release(c, scratch.row);
    }
    return entering_rows;
}

void reroll(Ctx* c, Scratch& scratch, Address sequence, Address unit) {
    const Address widget = sequence + WidgetInSequence;
    // The live widget owns this reference. SetUpWidget retains its incoming
    // reference before releasing the existing one, so it can reuse this pane.
    scratch.status = read<PaneRef>(widget);
    if (!readable(scratch.status.pane, sizeof(Address))) {
        api->log(api, 1, "Reroll skipped because the level-up status window was unavailable.");
        return;
    }

    // Restore the unit's pre-roll stats but keep the current RNG state. The
    // game's LevelUp advances it again and uses the usual growth rules.
    scratch.before = captured.stats;
    write(unit + BonusesInUnit, captured.bonuses);
    write(unit + HealthInUnit, captured.health);
    call(c, LevelUp, unit, captured.level_argument);
    call_result(c, ReadStats, &scratch.after, unit, 0);
    call_result(c, CompareStats, &scratch.comparison, unit, guest_pointer(&scratch.before));
    call(c, SetUpWidget, widget, unit, guest_pointer(&scratch.status), guest_pointer(&scratch.before),
         guest_pointer(&scratch.after), guest_pointer(&scratch.comparison), 0, 0);
    const uint16_t entering_rows = refresh_stat_panes(c, scratch, scratch.status.pane, widget);
    arrows = {sequence, entering_rows, Clock::now()};
    char message[192];
    std::snprintf(message, sizeof(message),
                  "Rerolled level-up stats (HP %+d, Str %+d, Mag %+d, Dex %+d, Spd %+d).",
                  scratch.after[0] - scratch.before[0], scratch.after[1] - scratch.before[1],
                  scratch.after[2] - scratch.before[2], scratch.after[3] - scratch.before[3],
                  scratch.after[4] - scratch.before[4]);
    api->log(api, 2, message);
}

bool sequence_is_active(Address sequence) {
    if (!sequence || !readable(address(ActiveProcs), 0x28)) {
        return false;
    }
    const Address procs = address(ActiveProcs);
    const auto count = read<uint64_t>(procs + ProcListCount);
    if (count > 2048) {
        return false;
    }
    Address node = read<Address>(procs + ProcListHead);
    for (uint64_t current = 0; current < count && readable(node, 0x20); ++current) {
        if (read<Address>(node + ProcNodeObject) == sequence) {
            return true;
        }
        node = read<Address>(node);
    }
    return false;
}

bool ready_for_reroll(Address sequence, Address unit) {
    return valid_sequence(sequence) && read<Address>(sequence + UnitInSequence) == unit
        && api->is_mapped(unit, 0x200) && read<uint8_t>(unit + LevelInUnit) == captured.level
        && read<int32_t>(sequence + WidgetInSequence + WidgetState) == WaitingForPlayer;
}

void advance_arrows(Ctx* c) {
    if (!arrows.entering_rows) {
        return;
    }
    if (arrows.sequence != captured.sequence || !sequence_is_active(arrows.sequence)
        || !ready_for_reroll(arrows.sequence, captured.unit)) {
        arrows = {};
        return;
    }
    GuestScratch guest{c};
    if (!guest.scratch) {
        arrows = {};
        return;
    }
    const Address widget = arrows.sequence + WidgetInSequence;
    const Address root = read<PaneRef>(widget).pane;
    if (!readable(root, sizeof(Address))) {
        arrows = {};
        return;
    }

    const auto now = Clock::now();
    using AnimationFrames = std::chrono::duration<float, std::ratio<1, 60>>;
    const float frames = std::clamp(AnimationFrames(now - arrows.last_frame).count(), 0.0f, 4.0f);
    arrows.last_frame = now;

    auto& row = guest.scratch->row;
    for (unsigned index = 0; index < StatRows; ++index) {
        const auto bit = static_cast<uint16_t>(1u << index);
        if (!(arrows.entering_rows & bit)) {
            continue;
        }
        call_result(c, FindPane, &row, root, stat_pane_name(index));
        if (row.pane && (call(c, IsAnimationPlaying, row.pane, address(ArrowEnter), 1) & 1)) {
            animate(c, AdvanceAnimation, row.pane, ArrowEnter, frames);
        } else {
            if (row.pane) {
                animate(c, PlayAnimation, row.pane, ArrowIdle, 1.0f);
            }
            arrows.entering_rows &= static_cast<uint16_t>(~bit);
        }
        release(c, row);
    }
}

void update(Ctx* c, Address, void*) {
    // The game's animation update can stop once the result waits for input.
    // Keep this hook for readiness; the frame callback handles later presses.
    if (!reported_ready && c->x[19] == captured.sequence
        && ready_for_reroll(captured.sequence, captured.unit)) {
        reported_ready = true;
        api->log(api, 2, "Reroll trace: level-up results are ready for input.");
    }
}

void on_input_frame(Ctx* c, void*) {
    advance_arrows(c);
    const auto pad = sample_controller();
    trace_input(pad);
    const bool pad_held = (pad.buttons & RerollButtons) == RerollButtons;
    const bool keyboard_held = keyboard_chord();
    const bool held = pad_held || keyboard_held;
    const bool pressed = held && !combo_held;
    combo_held = held;
    if (!pressed) {
        return;
    }
    const Address sequence = captured.sequence;
    const Address unit = captured.unit;
    if (!sequence_is_active(sequence) || !ready_for_reroll(sequence, unit)) {
        return;
    }
    api->log(api, 2, pad_held ? "Reroll trace: accepted controller chord on the frame callback."
                             : "Reroll trace: accepted F8 on the frame callback.");
    GuestScratch guest{c};
    if (!guest.scratch) {
        api->log(api, 1, "Reroll skipped because the guest stack had no space for results.");
        return;
    }
    reroll(c, *guest.scratch, sequence, unit);
}

bool instruction_matches(Address offset, uint32_t instruction) {
    const Address pointer = address(offset);
    return api->is_mapped(pointer, sizeof(instruction)) && read<uint32_t>(pointer) == instruction;
}
}  // namespace

extern "C" __declspec(dllexport) int nxmod_init(const NxModApi* host, const char*) {
    // The loader only needs the v1 API through is_function. Later headers
    // append fields that an older, already-built game does not supply.
    constexpr size_t required_api_size =
        offsetof(NxModApi, is_function) + sizeof(NxModApi::is_function);
    if (!host || host->version < 1 || host->size < required_api_size) {
        return 1;
    }
    if (!host->game_id || std::strcmp(host->game_id, "fefw") != 0) {
        return 1;
    }
    api = host;
    if (!instruction_matches(CaptureSite, 0x97bd9e62)
        || !instruction_matches(UpdateSite, 0xb943b268)) {
        api->log(api, 1, "Level-Up Reroll declined an unsupported game build.");
        return 1;
    }
    for (const Address function : {LevelUp, ReadStats, CompareStats, SetUpWidget, FindPane,
                                  FindChildPane, FindPaneRaw, ReleasePane, SetStatDisplay,
                                  SetText, PlayAnimation, StopAnimation, IsAnimationPlaying,
                                  AdvanceAnimation}) {
        if (!api->is_function(address(function))) {
            api->log(api, 1, "Level-Up Reroll needs a game function missing from this build.");
            return 1;
        }
    }
    if (!api->hook_inline(address(CaptureSite), capture, nullptr)
        || !api->hook_inline(address(UpdateSite), update, nullptr)) {
        api->log(api, 1, "Rebuild the game to enable the Level-Up Reroll hook sites.");
        return 1;
    }
    api->on_frame(on_input_frame, nullptr);
    api->log(api, 2, "Level-Up Reroll enabled with frame input (L2 + R1 / ZL + R, or F8).");
    return 0;
}
