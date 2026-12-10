#include "../terrain_route.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace {
using namespace kakarot;
using namespace kakarot::native;

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

constexpr ObjectRef world{1, 0x10000, 1, 2, 3};
constexpr ObjectRef pawn{2, 0x20000, 1, 2, 4};
constexpr WorldPoint goal{800, 0, 110};

class TerrainFixture final : public TerrainSource {
public:
    TerrainSample state{{0, 0, 110}, TerrainMovement::Ground, 40, 100, 45, 0.7, 10, 1};
    bool available{true};
    bool no_floor{};
    bool wall{};
    bool aircraft_cannot_enter_floor{};
    bool uneven_floor_at_player{};
    double floor_contact_offset{};
    double slope{};
    unsigned samples{};
    unsigned traces{};
    unsigned releases{};
    bool visible_action{true};
    std::optional<WorldPoint> approach;
    std::optional<TerrainMotion> moving;

    std::optional<TerrainSample> sample(const ObjectRef&, const ObjectRef&) override
    {
        ++samples;
        return available ? std::optional{state} : std::nullopt;
    }
    TerrainHit trace(TerrainProbe kind, const TerrainSample& sample, WorldPoint from, WorldPoint to) override
    {
        ++traces;
        const auto surface = [&](double x) { return slope ? x * slope : x >= 40 ? 30.0 : 0.0; };
        const double surface_normal = 1 / std::hypot(1.0, slope);
        if (kind == TerrainProbe::Line) {
            if (uneven_floor_at_player && from.x == state.position.x && from.y == state.position.y)
                return {TerrainHitStatus::Clear};
            const double floor = surface(from.x);
            if (no_floor || from.z < floor || to.z > floor) return {TerrainHitStatus::Clear};
            return {TerrainHitStatus::Hit, {from.x, from.y + floor_contact_offset, floor},
                    {-slope * surface_normal, 0, surface_normal}, from.z - floor};
        }
        if (slope) {
            // The lower sphere is clear only when its perpendicular distance
            // from the plane is at least its radius.
            const auto overlaps = [&](WorldPoint position) {
                return (position.z - surface(position.x) - (sample.half_height - sample.radius)) *
                    surface_normal < sample.radius - 0.01;
            };
            if (overlaps(from) || overlaps(to)) return {TerrainHitStatus::Blocked};
        }
        if (aircraft_cannot_enter_floor && to.z < (to.x >= 40 ? 30 : 0) + sample.half_height + 1)
            return {TerrainHitStatus::Blocked};
        if (wall && (from.x < 50) != (to.x < 50)) {
            const double y = from.y + (to.y - from.y) * (50 - from.x) / (to.x - from.x);
            if (std::abs(y) < 100) return {TerrainHitStatus::Blocked};
        }
        return {TerrainHitStatus::Clear};
    }
    std::string_view reason() const override { return available ? "" : "fixture unavailable"; }
    std::optional<WorldPoint> walking_waypoint(const TerrainSample&, WorldPoint) override { return approach; }
    std::optional<double> actor_radius(const ObjectRef&) override { return 40; }
    bool interaction_visible(const ObjectRef&, WorldPoint from, WorldPoint to) override
    {
        if (wall && (from.x < 50) != (to.x < 50)) {
            const auto y = std::lerp(from.y, to.y, (50 - from.x) / (to.x - from.x));
            if (std::abs(y) < 100) return false;
        }
        return visible_action;
    }
    void release() override { ++releases; }
    std::optional<TerrainMotion> motion(const ObjectRef&) override { return moving; }
};

void bounded_ground_support()
{
    TerrainFixture source;
    source.floor_contact_offset = 0.024;
    TerrainRoute route(source, 3);
    const TerrainRequest request{true, world, pawn, 42, goal};
    auto first = route.update(request);
    require(first.status == TerrainStatus::Planning && !first.waypoint && first.queries == 3,
            "the route reported a waypoint before finishing its grounded capsule checks");

    TerrainResult result;
    for (unsigned i = 0; i < 12; ++i) {
        const auto before = source.traces;
        result = route.update(request);
        require(result.queries == source.traces - before && result.queries <= 3,
                "a resumed edge exceeded the native query budget");
        if (result.status == TerrainStatus::Route) break;
    }
    require(result.status == TerrainStatus::Route && result.waypoint && !result.around &&
            result.waypoint->x == 80 && result.waypoint->z == 140,
            "the planner flattened the supported step or starved its partial trace");

    source.state.position = *result.waypoint;
    const auto advance = route.update(request);
    require(advance.status == TerrainStatus::Advance && !advance.waypoint,
            "a completed local prefix skipped its silent handoff");
}

void a_walkable_slope_supports_the_whole_capsule()
{
    TerrainFixture source;
    source.slope = 0.46;
    source.state.radius = 32;
    source.state.half_height = 60;
    source.state.floor_clearance = 2.15;
    source.state.position.z = 28 + 32 * std::hypot(1.0, source.slope) + 2.15;
    TerrainRoute route(source);
    const TerrainRequest request{true, world, pawn, 86, WorldPoint{2000, 0, 980}};
    TerrainResult result;
    for (unsigned i = 0; i < 24; ++i) {
        result = route.update(request);
        if (result.waypoint) break;
    }
    require(result.waypoint && result.waypoint->x == 64 && result.waypoint->y == 0 &&
            std::abs(result.waypoint->z - (source.state.position.z + source.slope * 64)) < 0.01,
            "a path on a walkable slope must clear the terrain under the capsule's rounded base");
}

void a_native_supported_pose_can_leave_an_uneven_edge()
{
    TerrainFixture source;
    source.uneven_floor_at_player = true;
    TerrainRoute route(source);
    const auto result = route.update({true, world, pawn, 87, goal});
    require(result.waypoint && result.waypoint->x == 80,
            "the first walking leg starts from native capsule support beside an uneven edge");
}

void reaching_a_walking_waypoint_does_not_arrive_at_the_objective()
{
    TerrainFixture source;
    source.approach = WorldPoint{0, 60, 110};
    TerrainRoute route(source);
    const TerrainRequest request{true, world, pawn, 88, goal};
    auto result = route.update(request);
    require(result.waypoint && result.waypoint->x == 0 && result.waypoint->y == 60 && !result.goal_leg_clear,
            "a checked approach waypoint takes precedence without claiming the objective");
    source.state.position = *result.waypoint;
    source.approach.reset();
    result = route.update(request);
    require(result.waypoint && result.waypoint->x > 0 && !result.goal_leg_clear,
            "leaving the approach waypoint rechecks the route to the actual objective");
}

void flying_detour_and_fallback()
{
    TerrainFixture source;
    source.wall = true;
    source.state.movement = TerrainMovement::Flying;
    TerrainRoute route(source);
    const TerrainRequest request{true, world, pawn, 79, goal};
    TerrainResult result;
    for (unsigned i = 0; i < 80; ++i) {
        const auto old = source.traces;
        result = route.update(request);
        require(result.queries == source.traces - old && result.queries <= 16,
                "the bypass search exceeded its configured trace budget");
        if (result.status == TerrainStatus::Route) break;
    }
    require(result.status == TerrainStatus::Route && result.waypoint &&
            std::abs(result.waypoint->y) >= 100 && result.around,
            "the route did not use a checked leg around a blocked direct segment");

    source.available = false;
    const auto traces = source.traces;
    result = route.update(request);
    require(result.status == TerrainStatus::Fallback && !result.waypoint &&
            result.reason == "fixture unavailable" && source.traces == traces,
            "an unsupported live sample retained its stale bypass waypoint");
}

void straying_from_the_route_plans_again()
{
    TerrainFixture source;
    source.wall = true;
    source.state.movement = TerrainMovement::Flying;
    TerrainRoute route(source);
    const TerrainRequest request{true, world, pawn, 79, goal};
    TerrainResult result;
    for (unsigned i = 0; i < 80 && result.status != TerrainStatus::Route; ++i) result = route.update(request);
    require(result.status == TerrainStatus::Route && result.waypoint, "the fixture must start on a bypass route");

    // Past the flight edge horizon from the next leg: off the route, not blocked.
    source.state.position = {-1800, 0, 110};
    result = route.update(request);
    require(result.status == TerrainStatus::Planning && result.reason == "left the route" && !result.waypoint,
            "straying from the route fell back to a straight line instead of planning again");
    for (unsigned i = 0; i < 80 && result.status == TerrainStatus::Planning; ++i) result = route.update(request);
    require(result.status == TerrainStatus::Route && result.waypoint,
            "the new plan from the player's position did not produce a checked leg");
}

void pushing_without_moving_reports_stuck()
{
    using namespace std::chrono_literals;
    TerrainFixture source;
    TerrainRoute route(source);
    TerrainRequest request{true, world, pawn, 42, goal};
    source.moving = TerrainMotion{1e6, 0};
    require(!route.update(request).stuck, "a single blocked frame is not yet stuck");
    request.now += 1000ms;
    require(!route.update(request).stuck, "a second of pushing is not yet stuck");
    request.now += 600ms;
    require(route.update(request).stuck, "pushing without moving for 1.5 s reports stuck");
    source.moving = TerrainMotion{1e6, 600};
    request.now += 100ms;
    require(!route.update(request).stuck, "moving again (even along a wall) clears stuck");
    source.moving = TerrainMotion{0, 0};
    request.now += 3000ms;
    require(!route.update(request).stuck, "standing still without input is never stuck");
}

void a_boxed_in_player_is_not_searched_again_on_the_spot()
{
    using namespace std::chrono_literals;
    TerrainFixture source;
    source.wall = true;
    source.no_floor = true;
    TerrainRoute route(source);
    TerrainRequest request{true, world, pawn, 42, goal};
    TerrainResult result;
    for (unsigned i = 0; i < 400 && result.reason != "local route unavailable"; ++i) result = route.update(request);
    require(result.status == TerrainStatus::Fallback && result.reason == "local route unavailable",
            "the fixture must exhaust the local search");

    // Pushing at the cliff, a few metres along it, seconds later: the same search would fail the
    // same way, so the straight line holds without planning again.
    const auto traces = source.traces;
    source.state.position = {-400, 0, 110};
    request.now += 60s;
    result = route.update(request);
    require(result.status == TerrainStatus::Fallback && source.traces == traces,
            "an exhausted search was repeated before the player had really moved");

    // Ten metres on, the area is new: plan again.
    source.state.position = {-1100, 0, 110};
    result = route.update(request);
    require(result.status == TerrainStatus::Planning || source.traces != traces,
            "moving well away from an exhausted search did not plan again");
}

void a_rejected_survey_is_not_offered_again_nearby()
{
    using namespace std::chrono_literals;
    TerrainFixture source;
    source.wall = true;
    TerrainRoute route(source);
    TerrainRequest request{true, world, pawn, 42, goal};
    TerrainResult result;
    for (unsigned i = 0; i < 200 && result.status != TerrainStatus::Route; ++i) result = route.update(request);
    require(result.status == TerrainStatus::Route, "the fixture must find a surveyed bypass");
    source.no_floor = true;
    for (unsigned i = 0; i < 20 && result.reason != "surveyed leg failed live checks"; ++i) result = route.update(request);
    require(result.reason == "surveyed leg failed live checks", "the live check must reject the surveyed leg");

    // The local search that replaces it finds a bypass, whose leg then fails a live check too.
    source.no_floor = false;
    for (unsigned i = 0; i < 200 && result.status != TerrainStatus::Route; ++i) result = route.update(request);
    require(result.status == TerrainStatus::Route, "the local search must find the bypass");
    source.no_floor = true;
    for (unsigned i = 0; i < 20 && result.status != TerrainStatus::Fallback; ++i) result = route.update(request);
    require(result.status == TerrainStatus::Fallback, "the local leg must fail without floor");

    // Half a metre on, after the retry wait: a new search starts. The coarse survey rejected half a
    // metre back must not be offered again (it looped the planner on cliffs).
    source.no_floor = false;
    source.state.position = {45, 0, 110};
    request.now += 2s;
    result = {};
    for (unsigned i = 0; i < 200 && result.status != TerrainStatus::Route; ++i) result = route.update(request);
    require(result.status == TerrainStatus::Route, "the local search must still find the bypass");
    source.no_floor = true;
    for (unsigned i = 0; i < 20 && result.status == TerrainStatus::Route; ++i) result = route.update(request);
    require(result.reason != "surveyed leg failed live checks",
            "a rejected survey was offered again a step away, looping the planner");
}

void closed_gate_exposes_direct_guidance()
{
    TerrainFixture source;
    TerrainRoute route(source);
    const TerrainRequest request{false, world, pawn, 42, goal};
    const auto result = route.update(request);
    require(result.status == TerrainStatus::Direct && !result.waypoint && !source.samples && !source.traces,
            "turning route guidance off touched native collision state");
}

void current_leg_is_revalidated()
{
    TerrainFixture source;
    TerrainRoute route(source);
    const TerrainRequest request{true, world, pawn, 42, goal};
    require(route.update(request).waypoint.has_value(), "the clear terrain did not produce its direct prefix");
    source.no_floor = true;
    const auto blocked = route.update(request);
    require(blocked.status == TerrainStatus::Fallback && !blocked.waypoint &&
            blocked.reason == "no floor support" && blocked.queries > 0,
            "removing floor support left the previous route waypoint in use");
}

void walking_past_a_short_waypoint_preserves_forward_progress()
{
    TerrainFixture source;
    TerrainRoute route(source);
    const TerrainRequest request{true, world, pawn, 42, goal};
    const auto first = route.update(request);
    require(first.waypoint && first.waypoint->x == 80, "the fixture must start with a short forward leg");
    source.state.position = {150, 0, 140};
    const auto passed = route.update(request);
    require(passed.status == TerrainStatus::Advance && !passed.waypoint,
            "walking straight through the checked leg must advance without a turn back");
    const auto next = route.update(request);
    require(next.waypoint && next.waypoint->x > source.state.position.x,
            "the next leg must be checked from the player's new position");
}

void running_past_a_waypoint_off_its_line_does_not_turn_back()
{
    TerrainFixture source;
    TerrainRoute route(source);
    const TerrainRequest request{true, world, pawn, 42, goal};
    const auto first = route.update(request);
    require(first.waypoint && first.waypoint->x == 80, "the fixture must start with a short forward leg");
    // A metre to the side of the leg and past the waypoint: a running player, not a stray.
    source.state.position = {150, 100, 140};
    const auto passed = route.update(request);
    require(passed.status == TerrainStatus::Advance && !passed.waypoint,
            "crossing the waypoint a metre off its leg must count as passing it, not turn the player back");
}

void grounded_approach_uses_the_correct_floor()
{
    TerrainFixture source;
    TerrainRoute route(source);
    TerrainRequest request{true, world, pawn, 42, WorldPoint{60, 0, 30}};
    auto result = route.update(request);
    require(result.status == TerrainStatus::Route && result.waypoint &&
            result.waypoint->z == 140 && result.goal_leg_clear && result.movement == TerrainMovement::Ground,
            "a supported short leg to a pickup proves arrival geometry at capsule height");
    request.goal->z = 500;
    result = route.update(request);
    require(result.waypoint && !result.goal_leg_clear,
            "the same map coordinates on a different floor do not prove the final approach");
}

void flying_approach_to_a_ground_pickup_stops_clear_of_the_floor()
{
    TerrainFixture source;
    source.state.position = {0, 0, 400};
    source.state.movement = TerrainMovement::Flying;
    source.aircraft_cannot_enter_floor = true;
    TerrainRoute route(source);
    const TerrainRequest request{.enabled = true, .world = world, .pawn = pawn, .target = 43,
                                  .goal = WorldPoint{60, 0, 30}, .ground_approach = true};
    const auto result = route.update(request);
    require(result.status == TerrainStatus::Route && result.waypoint && result.goal_leg_clear &&
            result.waypoint->x == 60 && result.waypoint->z > 131 && result.waypoint->z < 140,
            "an airborne approach targets capsule clearance above the pickup's own floor");
}

void an_npc_route_ends_beside_the_collision_body()
{
    TerrainFixture source;
    source.state.position = {225, 0, 140};
    TerrainRoute route(source);
    const TerrainRequest request{.enabled = true, .world = world, .pawn = pawn, .target = 82,
                                  .goal = WorldPoint{350, 0, 140}, .ground_approach = true,
                                  .interaction_actor = ObjectRef{3, 0x30000, 1, 2, 82}};
    auto result = route.update(request);
    require(result.waypoint && result.waypoint->x == 262 && result.movement == TerrainMovement::Ground &&
            !result.at_interaction_stop, "the last few steps lead beside the body even inside a capsule radius");
    source.state.position = *result.waypoint;
    result = route.update(request);
    require(result.at_interaction_stop && result.goal_leg_clear,
            "the verified reachable stop is distinct from a merely checked final waypoint");
    source.visible_action = false;
    result = route.update(request);
    require(!result.at_interaction_stop,
            "closing the sightline invalidates a previously reached interaction stop");
}

void walking_approach_uses_the_open_side_of_a_wall()
{
    TerrainFixture source;
    source.wall = true;
    TerrainRoute route(source);
    TerrainRequest request{.enabled = true, .world = world, .pawn = pawn, .target = 83,
                            .goal = WorldPoint{120, 0, 140}, .ground_approach = true,
                            .interaction_actor = ObjectRef{3, 0x30000, 1, 2, 83}};
    bool went_around{};
    for (unsigned i = 0; i < 300; ++i) {
        request.now += std::chrono::milliseconds(40);
        const auto result = route.update(request);
        require(result.queries <= 16, "walking around a wall exceeds the per-update trace budget");
        if (result.at_interaction_stop) {
            require(went_around && source.state.position.x > 50,
                    "the route must finish on the NPC's side of the wall");
            return;
        }
        if (!result.waypoint) continue;
        source.state.position = *result.waypoint;
        went_around |= std::abs(result.waypoint->y) >= 100;
    }
    require(false, "the walking route did not reach the interaction side");
}

void distant_walk_can_start_on_a_checked_prefix()
{
    TerrainFixture source;
    source.wall = true;
    TerrainRoute route(source);
    TerrainRequest request{true, world, pawn, 84, WorldPoint{20000, 0, 140}};
    for (unsigned i = 0; i < 80; ++i) {
        request.now += std::chrono::milliseconds(100);
        const auto result = route.update(request);
        require(result.queries <= 16, "the walking survey exceeds the live query budget");
        if (!result.waypoint) continue;
        require(ground_distance(source.state.position, *result.waypoint) <= 80.01 && !result.goal_leg_clear,
                "a coarse corridor must expose only the immediately checked walking step");
        source.state.position = *result.waypoint;
        if (source.state.position.x > 50) {
            require(std::abs(source.state.position.y) >= 100,
                    "a distant prefix must walk around the wall");
            return;
        }
    }
    require(false, "distant walking guidance must advance without exploring the entire local horizon");
}

// A house 6 m square around the origin, roofed, with one doorway on the side away from the goal.
class HouseFixture final : public TerrainSource {
public:
    TerrainSample state{{0, 0, 110}, TerrainMovement::Ground, 40, 100, 45, 0.7, 10, 1};
    bool door{true};
    bool available{true};

    static bool roofed(WorldPoint at) { return std::abs(at.x) < 340 && std::abs(at.y) < 340; }

    std::optional<TerrainSample> sample(const ObjectRef&, const ObjectRef&) override
    {
        return available ? std::optional{state} : std::nullopt;
    }
    TerrainHit trace(TerrainProbe kind, const TerrainSample& sample, WorldPoint from, WorldPoint to) override
    {
        if (kind == TerrainProbe::Line && to.z > from.z) {
            if (!roofed(from)) return {TerrainHitStatus::Clear};
            return {TerrainHitStatus::Hit, {from.x, from.y, 400}, {0, 0, -1}, 400 - from.z};
        }
        if (kind == TerrainProbe::Line)
            return {TerrainHitStatus::Hit, {from.x, from.y, 0}, {0, 0, 1}, from.z};
        const auto steps = std::max(1, static_cast<int>(distance(from, to) / 5));
        for (int i = 0; i <= steps; ++i) {
            const auto t = static_cast<double>(i) / steps;
            if (blocked(std::lerp(from.x, to.x, t), std::lerp(from.y, to.y, t), sample.radius))
                return {TerrainHitStatus::Hit, {from.x, from.y, 50}, {1, 0, 0}, t * distance(from, to)};
        }
        return {TerrainHitStatus::Clear};
    }
    std::string_view reason() const override { return available ? "" : "fixture unavailable"; }
    void release() override {}

private:
    bool blocked(double x, double y, double radius) const
    {
        const bool in_door = door && x < 0 && std::abs(y) < 90 - radius;
        const bool side = std::abs(std::abs(x) - 300) < radius && std::abs(y) < 300 + radius && !in_door;
        return side || (std::abs(std::abs(y) - 300) < radius && std::abs(x) < 300 + radius);
    }
};

void a_player_inside_a_house_is_led_out_of_its_door()
{
    using namespace std::chrono_literals;
    HouseFixture source;
    TerrainRoute route(source);
    TerrainRequest request{true, world, pawn, 42, WorldPoint{6000, 0, 110}};
    bool said{}, outside{}, through_the_door{};
    for (unsigned i = 0; i < 4000 && source.state.position.x < 700; ++i) {
        request.now += 100ms;
        const auto result = route.update(request);
        require(result.queries <= 16, "looking for the door exceeds the trace budget");
        if (!result.waypoint) continue;
        said |= result.leaving;
        // Walk one stride toward the waypoint, as a running player does between two polls.
        auto& at = source.state.position;
        const auto range = ground_distance(at, *result.waypoint);
        const auto stride = std::min(1.0, 60 / std::max(range, 1.0));
        at = {std::lerp(at.x, result.waypoint->x, stride), std::lerp(at.y, result.waypoint->y, stride), 110};
        through_the_door |= at.x < -300;
        if (outside) require(!HouseFixture::roofed(at), "once out, the route went back into the house");
        outside |= at.x < -380;
    }
    require(said, "the route never said it leads out of the house");
    require(through_the_door, "the route must leave by the only door");
    require(source.state.position.x >= 700, "once out, the route must go on to the target around the house");
}

void a_closed_house_is_given_up_once()
{
    using namespace std::chrono_literals;
    HouseFixture source;
    source.door = false;
    TerrainRoute route(source);
    TerrainRequest request{true, world, pawn, 42, WorldPoint{6000, 0, 110}};
    unsigned failures{};
    TerrainResult result;
    for (unsigned i = 0; i < 3000; ++i) {
        request.now += 100ms;
        result = route.update(request);
        failures += result.reason == "no way out of the building found";
        if (result.waypoint) source.state.position = *result.waypoint;
    }
    require(failures == 1, "a house without a way out must be searched once");
    require(result.status == TerrainStatus::Fallback, "the straight beacon must remain when there is no way out");
}

void a_target_in_the_same_house_stays_inside()
{
    using namespace std::chrono_literals;
    HouseFixture source;
    TerrainRoute route(source);
    TerrainRequest request{true, world, pawn, 42, WorldPoint{200, 200, 110}};
    for (unsigned i = 0; i < 200; ++i) {
        request.now += 100ms;
        const auto result = route.update(request);
        require(!result.leaving, "a target under the same roof must not send the player out");
        if (result.waypoint) source.state.position = *result.waypoint;
    }
    require(ground_distance(source.state.position, *request.goal) < 60, "the route must reach a target inside");
}

void a_jump_keeps_the_route()
{
    using namespace std::chrono_literals;
    TerrainFixture source;
    TerrainRoute route(source);
    TerrainRequest request{true, world, pawn, 42, goal};
    const auto before = route.update(request);
    require(before.status == TerrainStatus::Route && before.waypoint, "the fixture must have a route");
    source.available = false;
    request.now += 500ms;
    auto during = route.update(request);
    request.now += 1000ms;
    during = route.update(request);
    require(during.status == TerrainStatus::Route && during.waypoint &&
            distance(*during.waypoint, *before.waypoint) < 0.01, "a jump must not drop the route");
    request.now += 600ms;
    require(route.update(request).status == TerrainStatus::Fallback, "a lasting unknown state must fall back");
}

void unidentified_executables_do_not_invoke_collision()
{
    for (const auto edition : {Edition::Original, Edition::Hd}) {
        Unreal421 engine(0, edition);
        TerrainRoute route(engine);
        const auto result = route.update({true, world, pawn, 42, goal});
        require(result.status == TerrainStatus::Fallback && !result.waypoint && result.queries == 0 &&
                result.reason.find("executable identity") != std::string_view::npos,
                "an unidentified edition must stop before any native collision queries");
    }
}
}

int main()
{
    bounded_ground_support();
    a_walkable_slope_supports_the_whole_capsule();
    a_native_supported_pose_can_leave_an_uneven_edge();
    reaching_a_walking_waypoint_does_not_arrive_at_the_objective();
    flying_detour_and_fallback();
    straying_from_the_route_plans_again();
    pushing_without_moving_reports_stuck();
    a_boxed_in_player_is_not_searched_again_on_the_spot();
    a_rejected_survey_is_not_offered_again_nearby();
    closed_gate_exposes_direct_guidance();
    current_leg_is_revalidated();
    walking_past_a_short_waypoint_preserves_forward_progress();
    running_past_a_waypoint_off_its_line_does_not_turn_back();
    grounded_approach_uses_the_correct_floor();
    flying_approach_to_a_ground_pickup_stops_clear_of_the_floor();
    an_npc_route_ends_beside_the_collision_body();
    walking_approach_uses_the_open_side_of_a_wall();
    distant_walk_can_start_on_a_checked_prefix();
    a_player_inside_a_house_is_led_out_of_its_door();
    a_closed_house_is_given_up_once();
    a_target_in_the_same_house_stays_inside();
    a_jump_keeps_the_route();
    unidentified_executables_do_not_invoke_collision();
}
