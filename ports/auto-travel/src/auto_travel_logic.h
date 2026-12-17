/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace auto_travel {

struct AutoTravelConfig {
    bool enabled = true;
    bool auto_end_turn = true;
    bool stop_before_enemy = true;
    bool stop_before_miasma = true;
    bool stop_at_closed_gate = true;
    bool stop_at_events = true;
    bool confirm_distant_in_select_move = false;
    int max_turns = 50;
};

struct SpotNode {
    uint64_t id = 0;
    uint8_t state = 0;       /* +176: 3 = unlocked / visible on world map */
    uint8_t flags112 = 0;    /* +112: bit 0 = blocked / disabled */
    uint8_t flags113 = 0;    /* +113: sea / special link flag */
    uint8_t flags114 = 0;    /* +114: sea / special link subflag */
    uint8_t kind = 0;        /* Spot::GetKind(): 4 = Gate, 0xe = active facility attachment */
    bool gate_passable = true;
    bool has_enemy = false;
    bool has_attachment = false; /* Informational only (Farm/Animal/Recruit/etc. — passable) */
    bool has_hazard = false;     /* Reserved for verified world-map hazards */
    bool needs_confirm = false;  /* True on objective/confirm spots such as MID_NextSelect_Main */
    std::vector<uint64_t> neighbors;
};

enum class StopReason {
    None = 0,
    Arrived,
    UserCancelled,
    CombatOrDanger,
    EventOrTalk,
    OtherCorpsNeedOrders,
    ClosedGateBlocked,
    EnemyOnPath,
    HazardOnPath,
    DestinationUnreachable,
    RouteBlockedMidJourney,
    LeftWorldMap,
    TurnLimitReached,
    NotHeroTroop,
    StateInvalid
};

inline const char* StopReasonToString(StopReason reason) {
    switch (reason) {
        case StopReason::None: return "None";
        case StopReason::Arrived: return "Arrived at destination";
        case StopReason::UserCancelled: return "Cancelled by player";
        case StopReason::CombatOrDanger: return "Stopped for combat or danger alert";
        case StopReason::EventOrTalk: return "Stopped for event, talk, or confirmation";
        case StopReason::OtherCorpsNeedOrders: return "Another player corps still needs orders";
        case StopReason::ClosedGateBlocked: return "Stopped at closed gate";
        case StopReason::EnemyOnPath: return "Stopped before enemy unit";
        case StopReason::HazardOnPath: return "Stopped before miasma or spot hazard";
        case StopReason::DestinationUnreachable: return "Destination is unreachable";
        case StopReason::RouteBlockedMidJourney: return "Route became blocked mid-journey";
        case StopReason::LeftWorldMap: return "Left world map";
        case StopReason::TurnLimitReached: return "Safety turn limit reached";
        case StopReason::NotHeroTroop: return "Active troop cannot auto-travel";
        case StopReason::StateInvalid: return "World map state unavailable";
    }
    return "Unknown";
}

constexpr size_t kMaxSpotGraphNodes = 2048;

inline bool IsSpotOpenAndUnblocked(const SpotNode& node) {
    /* Matches SpotMgr::0x1357e20 lines 31406-31411: state == 3 && (flags112 & 1) == 0. */
    return node.id != 0 && node.state == 3 && (node.flags112 & 1u) == 0;
}

inline bool CanTraverseSeaLink(const SpotNode& cur, const SpotNode& next, uint16_t flags) {
    if ((flags & 0x2u) != 0) {
        if (cur.flags113 != 1 || next.flags113 != 1) {
            return false;
        }
        if (cur.flags114 != 1 && (next.flags114 & 1u) != 0) {
            return false;
        }
    }
    return true;
}

/* Unweighted BFS matching SpotMgr::0x1357e20 (flags: 0x01 / 0x11 / 0x51).
 * First prefers routes whose intermediate spots avoid enemies, verified hazards,
 * and intermediate confirm spots; if no safe detour exists, falls back to the
 * shortest physically open route so PlanTurnSlice advances safely up to any obstacle. */
inline std::vector<uint64_t> FindShortestRoute(
    const std::unordered_map<uint64_t, SpotNode>& nodes,
    uint64_t start_id,
    uint64_t dest_id,
    const AutoTravelConfig& config,
    uint16_t path_flags = 0x11u,
    uint64_t required_first_step = 0) {
    if (start_id == 0 || dest_id == 0 || start_id == dest_id) {
        return {};
    }
    if (nodes.empty() || nodes.size() > kMaxSpotGraphNodes) {
        return {};
    }
    auto start_it = nodes.find(start_id);
    auto dest_it = nodes.find(dest_id);
    if (start_it == nodes.end() || dest_it == nodes.end()) {
        return {};
    }
    if (!IsSpotOpenAndUnblocked(dest_it->second)) {
        return {};
    }

    auto run_bfs = [&](bool avoid_soft_hazards) -> std::vector<uint64_t> {
        std::deque<uint64_t> queue;
        std::unordered_map<uint64_t, uint64_t> parent;
        parent.reserve(std::min<size_t>(nodes.size(), 256));
        queue.push_back(start_id);
        parent[start_id] = 0;

        bool found = false;
        while (!queue.empty()) {
            uint64_t cur_id = queue.front();
            queue.pop_front();
            if (cur_id == dest_id) {
                found = true;
                break;
            }
            auto cur_it = nodes.find(cur_id);
            if (cur_it == nodes.end()) {
                continue;
            }
            const SpotNode& cur = cur_it->second;
            const bool restrict_first_step =
                (cur_id == start_id) && ((path_flags & 0x40u) != 0) && (required_first_step != 0);
            for (uint64_t nb_id : cur.neighbors) {
                if (nb_id == 0 || parent.find(nb_id) != parent.end()) {
                    continue;
                }
                if (restrict_first_step && nb_id != required_first_step) {
                    continue;
                }
                auto nb_it = nodes.find(nb_id);
                if (nb_it == nodes.end()) {
                    continue;
                }
                const SpotNode& nb = nb_it->second;
                if (!IsSpotOpenAndUnblocked(nb)) {
                    continue;
                }
                if (!CanTraverseSeaLink(cur, nb, path_flags)) {
                    continue;
                }
                const bool is_dest = (nb_id == dest_id);
                /* Closed gates cannot be passed through (matches 0x1357e20 lines 31469-31483). */
                if (!is_dest && (path_flags & 0x10u) != 0 && nb.kind == 4 && !nb.gate_passable) {
                    continue;
                }
                if (avoid_soft_hazards && !is_dest) {
                    if (config.stop_before_enemy && nb.has_enemy) {
                        continue;
                    }
                    if (config.stop_before_miasma && nb.has_hazard) {
                        continue;
                    }
                    if (config.stop_at_events && nb.needs_confirm) {
                        continue;
                    }
                }
                parent[nb_id] = cur_id;
                queue.push_back(nb_id);
                if (is_dest) {
                    found = true;
                    break;
                }
            }
            if (found) {
                break;
            }
        }

        if (!found) {
            return {};
        }

        std::vector<uint64_t> reversed;
        uint64_t trace = dest_id;
        size_t guard = 0;
        while (trace != 0 && trace != start_id) {
            reversed.push_back(trace);
            auto p_it = parent.find(trace);
            if (p_it == parent.end() || ++guard > nodes.size()) {
                return {};
            }
            trace = p_it->second;
        }
        if (trace != start_id || reversed.empty()) {
            return {};
        }
        std::reverse(reversed.begin(), reversed.end());
        return reversed;
    };

    if (config.stop_before_enemy || config.stop_before_miasma || config.stop_at_events) {
        std::vector<uint64_t> safe = run_bfs(true);
        if (!safe.empty()) {
            return safe;
        }
    }
    return run_bfs(false);
}

struct TurnSlicePlan {
    std::vector<uint64_t> steps;
    bool reaches_destination = false;
    StopReason stop_after_slice = StopReason::None;
    int estimated_total_turns = 0;
};

inline int ClampMoveLimit(int move_limit) {
    if (move_limit < 1) {
        return 1;
    }
    if (move_limit > 16) {
        return 16;
    }
    return move_limit;
}

inline int EstimateTurnCount(size_t total_steps, int move_limit, bool turn_based_mode) {
    if (total_steps == 0) {
        return 0;
    }
    if (!turn_based_mode) {
        return 1;
    }
    const int eff = ClampMoveLimit(move_limit);
    return static_cast<int>((total_steps + static_cast<size_t>(eff) - 1) / static_cast<size_t>(eff));
}

inline TurnSlicePlan PlanTurnSlice(
    const std::vector<uint64_t>& full_route,
    const std::unordered_map<uint64_t, SpotNode>& nodes,
    int move_limit,
    bool turn_based_mode,
    const AutoTravelConfig& config,
    uint16_t path_flags = 0x11u) {
    TurnSlicePlan plan;
    if (full_route.empty()) {
        plan.stop_after_slice = StopReason::DestinationUnreachable;
        return plan;
    }

    const int eff_limit = turn_based_mode
        ? ClampMoveLimit(move_limit)
        : static_cast<int>(full_route.size());
    const size_t cap = std::min<size_t>(full_route.size(), static_cast<size_t>(eff_limit));
    plan.estimated_total_turns = EstimateTurnCount(full_route.size(), eff_limit, turn_based_mode);

    for (size_t i = 0; i < cap; ++i) {
        const uint64_t sid = full_route[i];
        const bool is_dest = (i + 1 == full_route.size());
        auto it = nodes.find(sid);
        if (it == nodes.end() || !IsSpotOpenAndUnblocked(it->second)) {
            plan.stop_after_slice = StopReason::RouteBlockedMidJourney;
            return plan;
        }
        const SpotNode& node = it->second;

        if (config.stop_before_enemy && node.has_enemy) {
            plan.stop_after_slice = StopReason::EnemyOnPath;
            return plan;
        }
        if (config.stop_at_closed_gate && !is_dest && (path_flags & 0x10u) != 0 &&
            node.kind == 4 && !node.gate_passable) {
            plan.stop_after_slice = StopReason::ClosedGateBlocked;
            return plan;
        }
        if (config.stop_before_miasma && node.has_hazard) {
            plan.stop_after_slice = StopReason::HazardOnPath;
            return plan;
        }
        if (config.stop_at_events && !is_dest && node.needs_confirm) {
            plan.stop_after_slice = StopReason::EventOrTalk;
            return plan;
        }

        plan.steps.push_back(sid);
    }

    if (plan.steps.size() == full_route.size()) {
        plan.reaches_destination = true;
    }
    return plan;
}

enum class TravelState {
    Idle = 0,
    Traveling,
    AwaitingMoveCompletion,
    AwaitingNextTurn
};

enum class FreeCursorAction {
    None = 0,
    DispatchNextSlice,
    RequestTurnEnd,
    Stop
};

struct FreeCursorDecision {
    FreeCursorAction action = FreeCursorAction::None;
    StopReason stop_reason = StopReason::None;
};

class AutoTravelController {
public:
    TravelState state() const { return state_; }
    bool IsActive() const { return state_ != TravelState::Idle; }

    uint64_t dest_spot() const { return dest_spot_; }
    int32_t troop_id() const { return troop_id_; }
    uint64_t current_slice_end() const { return current_slice_end_; }
    StopReason stop_after_slice() const { return stop_after_slice_; }
    StopReason last_stop_reason() const { return last_stop_reason_; }
    int turns_elapsed() const { return turns_elapsed_; }
    int estimated_turns() const { return estimated_turns_; }
    size_t initial_steps() const { return initial_steps_; }
    size_t remaining_steps() const { return remaining_steps_; }

    void Start(
        uint64_t dest_spot,
        int32_t troop_id,
        uint64_t start_spot,
        size_t total_steps,
        int est_turns) {
        dest_spot_ = dest_spot;
        troop_id_ = troop_id;
        last_dispatched_from_spot_ = 0;
        previous_spot_ = start_spot;
        current_slice_end_ = 0;
        stop_after_slice_ = StopReason::None;
        last_stop_reason_ = StopReason::None;
        turns_elapsed_ = 0;
        estimated_turns_ = est_turns;
        initial_steps_ = total_steps;
        remaining_steps_ = total_steps;
        has_dispatched_any_ = false;
        state_ = TravelState::Traveling;
    }

    void OnMoveDispatched(
        uint64_t from_spot,
        uint64_t last_step_spot,
        size_t rem_steps,
        int est_turns,
        StopReason stop_after_slice) {
        last_dispatched_from_spot_ = from_spot;
        previous_spot_ = from_spot;
        current_slice_end_ = last_step_spot;
        remaining_steps_ = rem_steps;
        estimated_turns_ = est_turns;
        stop_after_slice_ = stop_after_slice;
        has_dispatched_any_ = true;
        state_ = TravelState::AwaitingMoveCompletion;
    }

    void MarkAwaitingNextTurn() {
        if (state_ == TravelState::AwaitingMoveCompletion) {
            state_ = TravelState::AwaitingNextTurn;
        }
    }

    void Cancel(StopReason reason) {
        last_stop_reason_ = reason;
        ResetActiveState();
    }

    FreeCursorDecision OnFreeCursorReady(
        uint64_t current_spot,
        bool troop_already_moved,
        int other_unmoved_player_troops,
        const AutoTravelConfig& config) {
        if (!IsActive()) {
            return {FreeCursorAction::None, StopReason::None};
        }
        if (current_spot == 0) {
            Cancel(StopReason::StateInvalid);
            return {FreeCursorAction::Stop, StopReason::StateInvalid};
        }
        if (current_spot == dest_spot_) {
            Cancel(StopReason::Arrived);
            return {FreeCursorAction::Stop, StopReason::Arrived};
        }
        if (stop_after_slice_ != StopReason::None) {
            const StopReason reason = stop_after_slice_;
            Cancel(reason);
            return {FreeCursorAction::Stop, reason};
        }
        if (troop_already_moved) {
            if (other_unmoved_player_troops > 0) {
                Cancel(StopReason::OtherCorpsNeedOrders);
                return {FreeCursorAction::Stop, StopReason::OtherCorpsNeedOrders};
            }
            if (!config.auto_end_turn) {
                /* Wait in AwaitingNextTurn so the player can inspect menus or manually end turn,
                 * after which Auto-Travel resumes automatically on the next player phase. */
                state_ = TravelState::AwaitingNextTurn;
                return {FreeCursorAction::None, StopReason::None};
            }
            state_ = TravelState::AwaitingNextTurn;
            return {FreeCursorAction::RequestTurnEnd, StopReason::None};
        }

        /* Fresh turn for the traveling troop. */
        if (has_dispatched_any_ && current_spot == last_dispatched_from_spot_) {
            Cancel(StopReason::RouteBlockedMidJourney);
            return {FreeCursorAction::Stop, StopReason::RouteBlockedMidJourney};
        }
        if (turns_elapsed_ >= config.max_turns) {
            Cancel(StopReason::TurnLimitReached);
            return {FreeCursorAction::Stop, StopReason::TurnLimitReached};
        }
        ++turns_elapsed_;
        state_ = TravelState::Traveling;
        return {FreeCursorAction::DispatchNextSlice, StopReason::None};
    }

private:
    void ResetActiveState() {
        state_ = TravelState::Idle;
        dest_spot_ = 0;
        troop_id_ = -1;
        last_dispatched_from_spot_ = 0;
        previous_spot_ = 0;
        current_slice_end_ = 0;
        stop_after_slice_ = StopReason::None;
        turns_elapsed_ = 0;
        estimated_turns_ = 0;
        initial_steps_ = 0;
        remaining_steps_ = 0;
        has_dispatched_any_ = false;
    }

    TravelState state_ = TravelState::Idle;
    uint64_t dest_spot_ = 0;
    int32_t troop_id_ = -1;
    uint64_t last_dispatched_from_spot_ = 0;
    uint64_t previous_spot_ = 0;
    uint64_t current_slice_end_ = 0;
    StopReason stop_after_slice_ = StopReason::None;
    StopReason last_stop_reason_ = StopReason::None;
    int turns_elapsed_ = 0;
    int estimated_turns_ = 0;
    size_t initial_steps_ = 0;
    size_t remaining_steps_ = 0;
    bool has_dispatched_any_ = false;
};

struct GameDateTime {
    int16_t year = 0;
    int16_t month = 0;
    int16_t day = 0;
    int16_t hour = 0;
    int16_t minute = 0;
    int16_t second = 0;
};

inline int DaysInMonth(int year, int month) {
    switch (month) {
        case 1:
        case 3:
        case 5:
        case 7:
        case 8:
        case 10:
        case 12:
            return 31;
        case 4:
        case 6:
        case 9:
        case 11:
            return 30;
        case 2: {
            const bool is_leap = (year % 4 == 0) && ((year % 100 != 0) || (year % 400 == 0));
            return is_leap ? 29 : 28;
        }
        default:
            return 0;
    }
}

inline bool IsValidDateTime(const GameDateTime& dt) {
    if (dt.year <= 0 || dt.month < 1 || dt.month > 12) {
        return false;
    }
    const int max_days = DaysInMonth(dt.year, dt.month);
    if (dt.day < 1 || dt.day > max_days) {
        return false;
    }
    return dt.hour >= 0 && dt.hour < 24;
}

inline int CompareDateTime(const GameDateTime& a, const GameDateTime& b) {
    if (a.year != b.year) return a.year < b.year ? -1 : 1;
    if (a.month != b.month) return a.month < b.month ? -1 : 1;
    if (a.day != b.day) return a.day < b.day ? -1 : 1;
    if (a.hour != b.hour) return a.hour < b.hour ? -1 : 1;
    return 0;
}

inline const char* HourToTimeframeName(int hour) {
    const int h = ((hour % 24) + 24) % 24;
    if (h < 6) return "Midnight";
    if (h < 12) return "Morning";
    if (h < 18) return "Daytime";
    return "Evening";
}

inline GameDateTime StepOneTurnDateTime(GameDateTime dt) {
    if (!IsValidDateTime(dt)) {
        return GameDateTime{};
    }
    dt.minute = 0;
    dt.second = 0;
    const int h = ((dt.hour % 24) + 24) % 24;
    const int next_hour = (h / 6) * 6 + 6;
    if (next_hour >= 24) {
        dt.hour = 0;
        dt.day = static_cast<int16_t>(dt.day + 1);
        if (dt.day > DaysInMonth(dt.year, dt.month)) {
            dt.day = 1;
            dt.month = static_cast<int16_t>(dt.month + 1);
            if (dt.month > 12) {
                dt.month = 1;
                dt.year = static_cast<int16_t>(dt.year + 1);
            }
        }
    } else {
        dt.hour = static_cast<int16_t>(next_hour);
    }
    return dt;
}

struct JourneyEstimate {
    int steps = 0;
    int move_limit = 0;
    int turns = 0;
    int turn_ends = 0;
    int total_hours = 0;
    int days = 0;
    int hours_remainder = 0;
    bool has_current_time = false;
    GameDateTime start_time{};
    GameDateTime arrival_time{};
    bool has_deadline = false;
    GameDateTime deadline_time{};
    bool exceeds_deadline = false;
};

inline JourneyEstimate EstimateJourney(size_t route_steps,
                                       int move_limit,
                                       const GameDateTime* current_dt = nullptr,
                                       const GameDateTime* deadline_dt = nullptr) {
    JourneyEstimate est;
    est.steps = static_cast<int>(route_steps);
    est.move_limit = move_limit;
    if (est.steps <= 0 || move_limit <= 0) {
        return est;
    }

    est.turns = (est.steps + move_limit - 1) / move_limit;
    est.turn_ends = (est.turns > 0) ? (est.turns - 1) : 0;
    est.total_hours = est.turn_ends * 6;
    est.days = est.total_hours / 24;
    est.hours_remainder = est.total_hours % 24;

    if (current_dt != nullptr && IsValidDateTime(*current_dt)) {
        est.has_current_time = true;
        est.start_time = *current_dt;
        GameDateTime cur = *current_dt;
        for (int i = 0; i < est.turn_ends; ++i) {
            cur = StepOneTurnDateTime(cur);
        }
        est.arrival_time = cur;

        if (deadline_dt != nullptr && IsValidDateTime(*deadline_dt)) {
            est.has_deadline = true;
            est.deadline_time = *deadline_dt;
            est.exceeds_deadline = (CompareDateTime(est.arrival_time, est.deadline_time) >= 0);
        }
    }
    return est;
}

inline std::string FormatTravelConfirmMessage(const JourneyEstimate& est,
                                            const char* destination_name = nullptr) {
    char buf[512]{};
    char header[160]{};
    if (destination_name != nullptr && destination_name[0] != '\0') {
        std::snprintf(header, sizeof(header), "Travel to %s?", destination_name);
    } else {
        std::snprintf(header, sizeof(header), "Auto-travel to selected destination?");
    }

    char duration[128]{};
    if (est.turn_ends <= 0) {
        std::snprintf(duration, sizeof(duration), "0 hours (arrives this turn)");
    } else if (est.days > 0 && est.hours_remainder > 0) {
        std::snprintf(duration, sizeof(duration), "%d %s, %d %s (%d turn %s)",
                      est.days, est.days == 1 ? "day" : "days",
                      est.hours_remainder, est.hours_remainder == 1 ? "hour" : "hours",
                      est.turn_ends, est.turn_ends == 1 ? "end" : "ends");
    } else if (est.days > 0) {
        std::snprintf(duration, sizeof(duration), "%d %s (%d turn %s)",
                      est.days, est.days == 1 ? "day" : "days",
                      est.turn_ends, est.turn_ends == 1 ? "end" : "ends");
    } else {
        std::snprintf(duration, sizeof(duration), "%d %s (%d turn %s)",
                      est.hours_remainder, est.hours_remainder == 1 ? "hour" : "hours",
                      est.turn_ends, est.turn_ends == 1 ? "end" : "ends");
    }

    char arrival[128]{};
    if (est.has_current_time) {
        std::snprintf(arrival, sizeof(arrival), "\nArrival: %d/%d %s",
                      est.arrival_time.month, est.arrival_time.day,
                      HourToTimeframeName(est.arrival_time.hour));
    }

    char warning[128]{};
    if (est.has_deadline && est.exceeds_deadline) {
        std::snprintf(warning, sizeof(warning), "\nWarning: Objective deadline (%d/%d %s) may pass!",
                      est.deadline_time.month, est.deadline_time.day,
                      HourToTimeframeName(est.deadline_time.hour));
    }

    std::snprintf(buf, sizeof(buf),
                  "%s\nDistance: %d %s | Turns: %d\nTime: %s%s%s",
                  header,
                  est.steps, est.steps == 1 ? "area" : "areas",
                  est.turns,
                  duration,
                  arrival,
                  warning);
    return std::string(buf);
}

}  // namespace auto_travel
