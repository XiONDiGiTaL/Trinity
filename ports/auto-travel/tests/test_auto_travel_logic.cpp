/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <unordered_map>
#include <vector>

#include "../src/auto_travel_logic.h"

namespace {

using namespace auto_travel;

SpotNode MakeOpenSpot(uint64_t id, std::vector<uint64_t> neighbors) {
    SpotNode s;
    s.id = id;
    s.state = 3;
    s.flags112 = 0;
    s.kind = 0;
    s.gate_passable = true;
    s.neighbors = std::move(neighbors);
    return s;
}

void ConnectUndirected(std::unordered_map<uint64_t, SpotNode>& graph, uint64_t a, uint64_t b) {
    graph[a].neighbors.push_back(b);
    graph[b].neighbors.push_back(a);
}

std::unordered_map<uint64_t, SpotNode> MakeLinearChain(int count) {
    std::unordered_map<uint64_t, SpotNode> g;
    for (int i = 1; i <= count; ++i) {
        g[static_cast<uint64_t>(i)] = MakeOpenSpot(static_cast<uint64_t>(i), {});
    }
    for (int i = 1; i < count; ++i) {
        ConnectUndirected(g, static_cast<uint64_t>(i), static_cast<uint64_t>(i + 1));
    }
    return g;
}

void TestShortestPathBranching() {
    std::unordered_map<uint64_t, SpotNode> g;
    for (uint64_t i = 1; i <= 7; ++i) {
        g[i] = MakeOpenSpot(i, {});
    }
    /* Longer branch: 1 - 2 - 3 - 4 - 7 (4 hops)
     * Shorter branch: 1 - 5 - 6 - 7 (3 hops) */
    ConnectUndirected(g, 1, 2);
    ConnectUndirected(g, 2, 3);
    ConnectUndirected(g, 3, 4);
    ConnectUndirected(g, 4, 7);
    ConnectUndirected(g, 1, 5);
    ConnectUndirected(g, 5, 6);
    ConnectUndirected(g, 6, 7);

    AutoTravelConfig cfg;
    auto route = FindShortestRoute(g, 1, 7, cfg);
    assert((route == std::vector<uint64_t>{5, 6, 7}));
    assert(FindShortestRoute(g, 1, 1, cfg).empty());
    assert(FindShortestRoute(g, 0, 7, cfg).empty());
    assert(FindShortestRoute(g, 1, 999, cfg).empty());
}

void TestLockedAndDisabledSpotsSkipped() {
    auto g = MakeLinearChain(5);
    /* Short path 1 -> 6 -> 5 where 6 is locked (state != 3) or blocked (flags112 & 1). */
    g[6] = MakeOpenSpot(6, {});
    g[6].state = 1;
    ConnectUndirected(g, 1, 6);
    ConnectUndirected(g, 6, 5);

    AutoTravelConfig cfg;
    auto route = FindShortestRoute(g, 1, 5, cfg);
    assert((route == std::vector<uint64_t>{2, 3, 4, 5}));

    /* Blocked via flags112 bit 0 even when state == 3. */
    g[6].state = 3;
    g[6].flags112 = 1;
    route = FindShortestRoute(g, 1, 5, cfg);
    assert((route == std::vector<uint64_t>{2, 3, 4, 5}));

    /* Destination locked -> unreachable. */
    g[5].state = 0;
    assert(FindShortestRoute(g, 1, 5, cfg).empty());
}

void TestSeaSpecialLinkRule() {
    std::unordered_map<uint64_t, SpotNode> g;
    g[1] = MakeOpenSpot(1, {});
    g[2] = MakeOpenSpot(2, {});
    g[3] = MakeOpenSpot(3, {});
    g[1].flags113 = 1;
    g[1].flags114 = 0;
    g[2].flags113 = 1;
    g[2].flags114 = 1; /* blocked when sea link check active and cur.flags114 != 1 */
    g[3].flags113 = 0; /* not sea node */
    ConnectUndirected(g, 1, 2);
    ConnectUndirected(g, 2, 3);

    AutoTravelConfig cfg;
    assert(FindShortestRoute(g, 1, 2, cfg, 0x53u).empty());
    assert((FindShortestRoute(g, 1, 2, cfg, 0x51u) == std::vector<uint64_t>{2}));

    g[1].flags114 = 1;
    g[3].flags113 = 1;
    g[3].flags114 = 1;
    assert((FindShortestRoute(g, 1, 3, cfg, 0x53u) == std::vector<uint64_t>{2, 3}));
}

void TestClosedAndOpenGates() {
    std::unordered_map<uint64_t, SpotNode> g;
    for (uint64_t i = 1; i <= 6; ++i) {
        g[i] = MakeOpenSpot(i, {});
    }
    /* Direct path 1 -> 2(gate) -> 3 -> 6, Detour 1 -> 4 -> 5 -> 6. */
    g[2].kind = 4;
    g[2].gate_passable = false;
    ConnectUndirected(g, 1, 2);
    ConnectUndirected(g, 2, 3);
    ConnectUndirected(g, 3, 6);
    ConnectUndirected(g, 1, 4);
    ConnectUndirected(g, 4, 5);
    ConnectUndirected(g, 5, 6);

    AutoTravelConfig cfg;
    /* Closed gate prevents traversing through 2, so takes detour 4 -> 5 -> 6. */
    auto route = FindShortestRoute(g, 1, 6, cfg);
    assert((route == std::vector<uint64_t>{4, 5, 6}));

    /* Open gate allows direct shorter path. */
    g[2].gate_passable = true;
    route = FindShortestRoute(g, 1, 6, cfg);
    assert((route == std::vector<uint64_t>{2, 3, 6}));

    /* With path_flags 0x01 (Gmap_関機能無効 / Part 3), closed gates are freely passable. */
    g[2].gate_passable = false;
    route = FindShortestRoute(g, 1, 6, cfg, 0x01u);
    assert((route == std::vector<uint64_t>{2, 3, 6}));
    auto slice_gate_disabled = PlanTurnSlice(route, g, 3, true, cfg, 0x01u);
    assert((slice_gate_disabled.steps == std::vector<uint64_t>{2, 3, 6}));
    assert(slice_gate_disabled.reaches_destination);
    assert(slice_gate_disabled.stop_after_slice == StopReason::None);

    /* With path_flags 0x11, targeting a closed gate itself (is_dest == true) is allowed
     * so the corps can march up to/onto the gate spot cleanly. */
    auto route_to_gate = FindShortestRoute(g, 4, 2, cfg, 0x11u);
    assert((route_to_gate == std::vector<uint64_t>{1, 2}));
    auto slice_to_gate = PlanTurnSlice(route_to_gate, g, 3, true, cfg, 0x11u);
    assert((slice_to_gate.steps == std::vector<uint64_t>{1, 2}));
    assert(slice_to_gate.reaches_destination);
    assert(slice_to_gate.stop_after_slice == StopReason::None);

    /* Passing THROUGH an intermediate closed gate stops cleanly right before it. */
    auto slice_through_gate = PlanTurnSlice({1, 2, 3}, g, 3, true, cfg, 0x11u);
    assert((slice_through_gate.steps == std::vector<uint64_t>{1}));
    assert(!slice_through_gate.reaches_destination);
    assert(slice_through_gate.stop_after_slice == StopReason::ClosedGateBlocked);

    /* With path_flags 0x51 (standing on a closed gate), restricts the first step to required_first_step. */
    auto restricted = FindShortestRoute(g, 1, 6, cfg, 0x51u, 4);
    assert((restricted == std::vector<uint64_t>{4, 5, 6}));
}

void TestEnemyDetourAndStopBeforeEnemy() {
    std::unordered_map<uint64_t, SpotNode> g;
    for (uint64_t i = 1; i <= 6; ++i) {
        g[i] = MakeOpenSpot(i, {});
    }
    /* Short path 1 -> 2(enemy) -> 3 -> 6; detour 1 -> 4 -> 5 -> 6. */
    g[2].has_enemy = true;
    ConnectUndirected(g, 1, 2);
    ConnectUndirected(g, 2, 3);
    ConnectUndirected(g, 3, 6);
    ConnectUndirected(g, 1, 4);
    ConnectUndirected(g, 4, 5);
    ConnectUndirected(g, 5, 6);

    AutoTravelConfig cfg;
    auto route = FindShortestRoute(g, 1, 6, cfg);
    assert((route == std::vector<uint64_t>{4, 5, 6}));

    /* No detour (block 5): falls back to shortest path up to enemy and stops before 2. */
    g[5].state = 0;
    route = FindShortestRoute(g, 1, 6, cfg);
    assert((route == std::vector<uint64_t>{2, 3, 6}));
    auto slice = PlanTurnSlice(route, g, 3, true, cfg);
    assert(slice.steps.empty());
    assert(slice.stop_after_slice == StopReason::EnemyOnPath);
}

void TestMiasmaHazardDetourAndStop() {
    auto g = MakeLinearChain(5);
    g[3].has_hazard = true;
    g[6] = MakeOpenSpot(6, {});
    g[7] = MakeOpenSpot(7, {});
    ConnectUndirected(g, 2, 6);
    ConnectUndirected(g, 6, 7);
    ConnectUndirected(g, 7, 4);

    AutoTravelConfig cfg;
    /* Prefers safe detour 2 -> 6 -> 7 -> 4 -> 5 over verified hazard spot 3. */
    auto route = FindShortestRoute(g, 1, 5, cfg);
    assert((route == std::vector<uint64_t>{2, 6, 7, 4, 5}));

    /* Remove detour: marches up to step 2 and stops before hazard at step 3. */
    g[6].state = 0;
    route = FindShortestRoute(g, 1, 5, cfg);
    assert((route == std::vector<uint64_t>{2, 3, 4, 5}));
    auto slice = PlanTurnSlice(route, g, 3, true, cfg);
    assert((slice.steps == std::vector<uint64_t>{2}));
    assert(!slice.reaches_destination);
    assert(slice.stop_after_slice == StopReason::HazardOnPath);
}

void TestFacilityAttachmentsPassableAndOpenKind0xD() {
    /* Bug #1 regression: normal world-map facility attachments (spot+280, kind == 0xe)
     * on intermediate or destination spots MUST be freely passable! */
    auto g = MakeLinearChain(7); /* 1 -> 2 -> 3 -> 4 -> 5 -> 6 -> 7 */
    g[2].has_attachment = true;
    g[2].kind = 0xeu;
    g[4].has_attachment = true;
    g[4].kind = 0xeu;
    g[7].has_attachment = true;
    g[7].kind = 0xeu;

    /* IsSpotOpenAndUnblocked accepts kind == 0xd when state == 3 && (flags112 & 1) == 0. */
    g[5].kind = 0xdu;
    assert(IsSpotOpenAndUnblocked(g[5]));

    AutoTravelConfig cfg;
    auto route = FindShortestRoute(g, 1, 7, cfg);
    assert((route == std::vector<uint64_t>{2, 3, 4, 5, 6, 7}));

    auto s1 = PlanTurnSlice(route, g, 3, true, cfg);
    assert((s1.steps == std::vector<uint64_t>{2, 3, 4}));
    assert(!s1.reaches_destination);
    assert(s1.stop_after_slice == StopReason::None);

    auto route2 = FindShortestRoute(g, 4, 7, cfg);
    assert((route2 == std::vector<uint64_t>{5, 6, 7}));
    auto s2 = PlanTurnSlice(route2, g, 3, true, cfg);
    assert((s2.steps == std::vector<uint64_t>{5, 6, 7}));
    assert(s2.reaches_destination);
    assert(s2.stop_after_slice == StopReason::None);
}

void TestTurnSlicingMoveLimitAndFreeRoam() {
    auto g = MakeLinearChain(8); /* 1 -> ... -> 8 (7 steps) */
    AutoTravelConfig cfg;
    auto route = FindShortestRoute(g, 1, 8, cfg);
    assert(route.size() == 7);

    /* Turn-based mode with move_limit = 3: takes first 3 steps [2, 3, 4], est = 3 turns. */
    auto s1 = PlanTurnSlice(route, g, 3, true, cfg);
    assert((s1.steps == std::vector<uint64_t>{2, 3, 4}));
    assert(!s1.reaches_destination);
    assert(s1.stop_after_slice == StopReason::None);
    assert(s1.estimated_total_turns == 3);

    /* Free roam mode (turn_based_mode = false): takes full route in 1 slice. */
    auto s_free = PlanTurnSlice(route, g, 3, false, cfg);
    assert(s_free.steps.size() == 7);
    assert(s_free.reaches_destination);
    assert(s_free.estimated_total_turns == 1);
}

void TestConfirmSpotBehaviorDestinationVsIntermediate() {
    /* Bug #1 regression: destination spot with needs_confirm (e.g. MID_NextSelect_Main)
     * MUST allow travel, while an intermediate needs_confirm spot prefers detour / stops before entering. */
    auto g = MakeLinearChain(4);
    g[4].needs_confirm = true;
    AutoTravelConfig cfg;

    auto route_to_main = FindShortestRoute(g, 1, 4, cfg);
    assert((route_to_main == std::vector<uint64_t>{2, 3, 4}));
    auto s_turn1 = PlanTurnSlice(route_to_main, g, 3, true, cfg);
    assert((s_turn1.steps == std::vector<uint64_t>{2, 3, 4}));
    assert(s_turn1.reaches_destination);
    assert(s_turn1.stop_after_slice == StopReason::None);

    /* Intermediate needs_confirm spot 3 (no detour) stops before entering 3. */
    g[4].needs_confirm = false;
    g[3].needs_confirm = true;
    auto route = FindShortestRoute(g, 1, 4, cfg);
    auto slice = PlanTurnSlice(route, g, 3, true, cfg);
    assert((slice.steps == std::vector<uint64_t>{2}));
    assert(slice.stop_after_slice == StopReason::EventOrTalk);

    /* Already standing at 2 (next step 3 needs confirm): stops immediately before entering. */
    auto route2 = FindShortestRoute(g, 2, 4, cfg);
    auto slice2 = PlanTurnSlice(route2, g, 3, true, cfg);
    assert(slice2.steps.empty());
    assert(slice2.stop_after_slice == StopReason::EventOrTalk);

    /* Intermediate needs_confirm spot 3 WITH detour 2 -> 5 -> 6 -> 4 takes safe bypass. */
    g[5] = MakeOpenSpot(5, {});
    g[6] = MakeOpenSpot(6, {});
    ConnectUndirected(g, 2, 5);
    ConnectUndirected(g, 5, 6);
    ConnectUndirected(g, 6, 4);
    auto detour = FindShortestRoute(g, 1, 4, cfg);
    assert((detour == std::vector<uint64_t>{2, 5, 6, 4}));
}

void TestControllerMultiTurnLifecycle() {
    auto g = MakeLinearChain(7); /* 6 steps: 2 turns at move=3 */
    AutoTravelConfig cfg;
    AutoTravelController ctrl;
    assert(!ctrl.IsActive());

    auto r1 = FindShortestRoute(g, 1, 7, cfg);
    auto s1 = PlanTurnSlice(r1, g, 3, true, cfg);
    ctrl.Start(7, 0, 1, r1.size(), s1.estimated_total_turns);
    assert(ctrl.IsActive());

    auto d1 = ctrl.OnFreeCursorReady(1, false, 0, cfg);
    assert(d1.action == FreeCursorAction::DispatchNextSlice);
    assert(ctrl.turns_elapsed() == 1);
    ctrl.OnMoveDispatched(1, s1.steps.back(), r1.size(), s1.estimated_total_turns, s1.stop_after_slice);

    /* Returned to FreeCursor mid-turn after moving: auto_end_turn requests turn end. */
    auto d2 = ctrl.OnFreeCursorReady(4, true, 0, cfg);
    assert(d2.action == FreeCursorAction::RequestTurnEnd);

    /* Next turn starts at spot 4 with troop unmoved. */
    auto d3 = ctrl.OnFreeCursorReady(4, false, 0, cfg);
    assert(d3.action == FreeCursorAction::DispatchNextSlice);
    assert(ctrl.turns_elapsed() == 2);
    auto r2 = FindShortestRoute(g, 4, 7, cfg);
    auto s2 = PlanTurnSlice(r2, g, 3, true, cfg);
    assert((s2.steps == std::vector<uint64_t>{5, 6, 7}));
    assert(s2.reaches_destination);
    ctrl.OnMoveDispatched(4, s2.steps.back(), r2.size(), s2.estimated_total_turns, s2.stop_after_slice);

    /* Arrived at spot 7 -> stops cleanly with Arrived. */
    auto d4 = ctrl.OnFreeCursorReady(7, true, 0, cfg);
    assert(d4.action == FreeCursorAction::Stop);
    assert(d4.stop_reason == StopReason::Arrived);
    assert(!ctrl.IsActive());
    assert(ctrl.last_stop_reason() == StopReason::Arrived);
}

void TestMultiCorpsSafetyAndManualTurnEndOption() {
    AutoTravelConfig cfg;
    AutoTravelController ctrl;
    ctrl.Start(10, 0, 1, 8, 3);
    ctrl.OnMoveDispatched(1, 4, 8, 3, StopReason::None);

    /* Another player corps hasn't acted yet -> stop safely instead of skipping their turn! */
    auto d = ctrl.OnFreeCursorReady(4, true, 1, cfg);
    assert(d.action == FreeCursorAction::Stop);
    assert(d.stop_reason == StopReason::OtherCorpsNeedOrders);
    assert(!ctrl.IsActive());

    /* With auto_end_turn == false and 0 other unmoved corps -> waits in AwaitingNextTurn without ending turn. */
    cfg.auto_end_turn = false;
    ctrl.Start(10, 0, 1, 8, 3);
    ctrl.OnMoveDispatched(1, 4, 8, 3, StopReason::None);
    auto d_wait = ctrl.OnFreeCursorReady(4, true, 0, cfg);
    assert(d_wait.action == FreeCursorAction::None);
    assert(ctrl.state() == TravelState::AwaitingNextTurn);

    /* After player manually ends turn, resumes on next turn! */
    auto d_resume = ctrl.OnFreeCursorReady(4, false, 0, cfg);
    assert(d_resume.action == FreeCursorAction::DispatchNextSlice);
}

void TestAntiStuckAndTurnLimitGuards() {
    AutoTravelConfig cfg;
    AutoTravelController ctrl;
    ctrl.Start(10, 0, 1, 8, 3);
    ctrl.OnMoveDispatched(1, 4, 8, 3, StopReason::None);

    /* If next turn starts and current_spot is STILL 1 (troop failed to move at all), stop cleanly. */
    auto d_stuck = ctrl.OnFreeCursorReady(1, false, 0, cfg);
    assert(d_stuck.action == FreeCursorAction::Stop);
    assert(d_stuck.stop_reason == StopReason::RouteBlockedMidJourney);
    assert(!ctrl.IsActive());

    /* max_turns safety cap. */
    cfg.max_turns = 2;
    ctrl.Start(20, 0, 1, 15, 5);
    assert(ctrl.OnFreeCursorReady(1, false, 0, cfg).action == FreeCursorAction::DispatchNextSlice);
    ctrl.OnMoveDispatched(1, 4, 12, 4, StopReason::None);
    assert(ctrl.OnFreeCursorReady(4, false, 0, cfg).action == FreeCursorAction::DispatchNextSlice);
    ctrl.OnMoveDispatched(4, 7, 9, 3, StopReason::None);
    auto d_cap = ctrl.OnFreeCursorReady(7, false, 0, cfg);
    assert(d_cap.action == FreeCursorAction::Stop);
    assert(d_cap.stop_reason == StopReason::TurnLimitReached);
    assert(!ctrl.IsActive());
}

void TestImmediateStopConditions() {
    AutoTravelController ctrl;
    ctrl.Start(10, 1, 2, 5, 2);
    ctrl.Cancel(StopReason::CombatOrDanger);
    assert(!ctrl.IsActive());
    assert(ctrl.last_stop_reason() == StopReason::CombatOrDanger);

    ctrl.Start(10, 1, 2, 5, 2);
    ctrl.Cancel(StopReason::EventOrTalk);
    assert(!ctrl.IsActive());
    assert(ctrl.last_stop_reason() == StopReason::EventOrTalk);

    ctrl.Start(10, 1, 2, 5, 2);
    ctrl.Cancel(StopReason::UserCancelled);
    assert(!ctrl.IsActive());
    assert(ctrl.last_stop_reason() == StopReason::UserCancelled);
}

void TestDateTimeTurnAdvanceAndRollover() {
    assert(std::string(HourToTimeframeName(0)) == "Midnight");
    assert(std::string(HourToTimeframeName(5)) == "Midnight");
    assert(std::string(HourToTimeframeName(6)) == "Morning");
    assert(std::string(HourToTimeframeName(12)) == "Daytime");
    assert(std::string(HourToTimeframeName(18)) == "Evening");

    /* Evening -> Midnight next day, including Feb 28 -> Mar 1 non-leap vs Feb 29 leap year. */
    GameDateTime non_leap{1179, 2, 28, 18, 0, 0};
    assert(IsValidDateTime(non_leap));
    GameDateTime r1 = StepOneTurnDateTime(non_leap);
    assert(r1.year == 1179 && r1.month == 3 && r1.day == 1 && r1.hour == 0);

    GameDateTime leap{1180, 2, 28, 18, 0, 0};
    GameDateTime r2 = StepOneTurnDateTime(leap);
    assert(r2.year == 1180 && r2.month == 2 && r2.day == 29 && r2.hour == 0);

    /* Dec 31 Evening -> Jan 1 next year Midnight. */
    GameDateTime nye{1179, 12, 31, 18, 0, 0};
    GameDateTime r3 = StepOneTurnDateTime(nye);
    assert(r3.year == 1180 && r3.month == 1 && r3.day == 1 && r3.hour == 0);

    /* Non-exact hour inside bucket snaps cleanly to next 6-hour timeframe start. */
    GameDateTime mid_morning{1179, 5, 10, 8, 30, 0};
    GameDateTime r4 = StepOneTurnDateTime(mid_morning);
    assert(r4.day == 10 && r4.hour == 12 && r4.minute == 0 && r4.second == 0);
}

void TestJourneyEstimateAndDeadlineWarning() {
    GameDateTime start{1179, 5, 10, 6, 0, 0};  /* 5/10 Morning */
    GameDateTime deadline{1179, 5, 11, 12, 0, 0}; /* 5/11 Daytime */

    /* 7 steps with move_limit=3 -> 3 turns, 2 turn ends = 12 hours -> 5/10 Evening (before deadline). */
    JourneyEstimate e1 = EstimateJourney(7, 3, &start, &deadline);
    assert(e1.turns == 3);
    assert(e1.turn_ends == 2);
    assert(e1.total_hours == 12);
    assert(e1.days == 0 && e1.hours_remainder == 12);
    assert(e1.has_current_time && e1.has_deadline);
    assert(e1.arrival_time.month == 5 && e1.arrival_time.day == 10 && e1.arrival_time.hour == 18);
    assert(!e1.exceeds_deadline);

    /* 15 steps with move_limit=3 -> 5 turns, 4 turn ends = 24 hours (1 day) -> 5/11 Morning (before 5/11 Daytime). */
    JourneyEstimate e2 = EstimateJourney(15, 3, &start, &deadline);
    assert(e2.turns == 5);
    assert(e2.turn_ends == 4);
    assert(e2.total_hours == 24);
    assert(e2.days == 1 && e2.hours_remainder == 0);
    assert(e2.arrival_time.month == 5 && e2.arrival_time.day == 11 && e2.arrival_time.hour == 6);
    assert(!e2.exceeds_deadline);

    /* 16 steps with move_limit=3 -> 6 turns, 5 turn ends = 30 hours -> 5/11 Daytime (reaches deadline). */
    JourneyEstimate e3 = EstimateJourney(16, 3, &start, &deadline);
    assert(e3.turns == 6);
    assert(e3.turn_ends == 5);
    assert(e3.total_hours == 30);
    assert(e3.days == 1 && e3.hours_remainder == 6);
    assert(e3.arrival_time.month == 5 && e3.arrival_time.day == 11 && e3.arrival_time.hour == 12);
    assert(e3.exceeds_deadline);

    /* Invalid zeroed DateTime omits arrival & deadline cleanly. */
    GameDateTime zero_dt{};
    JourneyEstimate e4 = EstimateJourney(8, 3, &zero_dt, &deadline);
    assert(e4.turns == 3 && e4.total_hours == 12);
    assert(!e4.has_current_time && !e4.has_deadline && !e4.exceeds_deadline);
}

void TestConfirmMessageFormatting() {
    GameDateTime start{1179, 5, 14, 6, 0, 0};
    GameDateTime deadline{1179, 5, 14, 18, 0, 0};

    JourneyEstimate e_normal = EstimateJourney(8, 3, &start, &deadline);
    std::string msg1 = FormatTravelConfirmMessage(e_normal, "Central Plaza");
    assert(msg1.find("Travel to Central Plaza?") != std::string::npos);
    assert(msg1.find("Distance: 8 areas | Turns: 3") != std::string::npos);
    assert(msg1.find("12 hours (2 turn ends)") != std::string::npos);
    assert(msg1.find("Arrival: 5/14 Evening") != std::string::npos);
    assert(msg1.find("Warning:") != std::string::npos); /* 5/14 Evening == deadline 5/14 Evening */

    JourneyEstimate e_multi = EstimateJourney(14, 3, &start, nullptr);
    std::string msg2 = FormatTravelConfirmMessage(e_multi, nullptr);
    assert(msg2.find("Auto-travel to selected destination?") != std::string::npos);
    assert(msg2.find("1 day (4 turn ends)") != std::string::npos);
    assert(msg2.find("Arrival: 5/15 Morning") != std::string::npos);
    assert(msg2.find("Warning:") == std::string::npos);
}

void TestThreeTurnProgressionWithFacilities() {
    /* 1 -> ... -> 9 (8 steps: Turn 1 -> 4, Turn 2 -> 7, Turn 3 -> 9). */
    auto g = MakeLinearChain(9);
    g[3].has_attachment = true;
    g[3].kind = 0xeu;
    g[6].has_attachment = true;
    g[6].kind = 0xeu;
    g[9].needs_confirm = true;

    AutoTravelConfig cfg;
    AutoTravelController ctrl;
    auto r1 = FindShortestRoute(g, 1, 9, cfg);
    auto s1 = PlanTurnSlice(r1, g, 3, true, cfg);
    assert((s1.steps == std::vector<uint64_t>{2, 3, 4}));
    assert(s1.estimated_total_turns == 3);

    ctrl.Start(9, 0, 1, r1.size(), s1.estimated_total_turns);
    assert(ctrl.OnFreeCursorReady(1, false, 0, cfg).action == FreeCursorAction::DispatchNextSlice);
    ctrl.OnMoveDispatched(1, 4, r1.size(), s1.estimated_total_turns, s1.stop_after_slice);
    ctrl.MarkAwaitingNextTurn();
    assert(ctrl.state() == TravelState::AwaitingNextTurn);

    /* Turn 2 from spot 4 -> 7. */
    assert(ctrl.OnFreeCursorReady(4, false, 0, cfg).action == FreeCursorAction::DispatchNextSlice);
    assert(ctrl.turns_elapsed() == 2);
    auto r2 = FindShortestRoute(g, 4, 9, cfg);
    auto s2 = PlanTurnSlice(r2, g, 3, true, cfg);
    assert((s2.steps == std::vector<uint64_t>{5, 6, 7}));
    ctrl.OnMoveDispatched(4, 7, r2.size(), s2.estimated_total_turns, s2.stop_after_slice);
    ctrl.MarkAwaitingNextTurn();

    /* Turn 3 from spot 7 -> 9 (destination with needs_confirm). */
    assert(ctrl.OnFreeCursorReady(7, false, 0, cfg).action == FreeCursorAction::DispatchNextSlice);
    assert(ctrl.turns_elapsed() == 3);
    auto r3 = FindShortestRoute(g, 7, 9, cfg);
    auto s3 = PlanTurnSlice(r3, g, 3, true, cfg);
    assert((s3.steps == std::vector<uint64_t>{8, 9}));
    assert(s3.reaches_destination);
    ctrl.OnMoveDispatched(7, 9, r3.size(), s3.estimated_total_turns, s3.stop_after_slice);

    auto end = ctrl.OnFreeCursorReady(9, true, 0, cfg);
    assert(end.action == FreeCursorAction::Stop);
    assert(end.stop_reason == StopReason::Arrived);
    assert(!ctrl.IsActive());
}

}  // namespace

int main() {
    TestShortestPathBranching();
    TestLockedAndDisabledSpotsSkipped();
    TestSeaSpecialLinkRule();
    TestClosedAndOpenGates();
    TestEnemyDetourAndStopBeforeEnemy();
    TestMiasmaHazardDetourAndStop();
    TestFacilityAttachmentsPassableAndOpenKind0xD();
    TestTurnSlicingMoveLimitAndFreeRoam();
    TestConfirmSpotBehaviorDestinationVsIntermediate();
    TestControllerMultiTurnLifecycle();
    TestMultiCorpsSafetyAndManualTurnEndOption();
    TestAntiStuckAndTurnLimitGuards();
    TestImmediateStopConditions();
    TestDateTimeTurnAdvanceAndRollover();
    TestJourneyEstimateAndDeadlineWarning();
    TestConfirmMessageFormatting();
    TestThreeTurnProgressionWithFacilities();
    std::printf("All Auto-Travel logic tests PASSED (17 / 17).\n");
    return 0;
}
