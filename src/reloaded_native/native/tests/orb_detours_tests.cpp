#include "../orb_detours.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <utility>

namespace {
using namespace kakarot::native;

constexpr std::uint64_t world = 41, target = 42, generation = 7;
constexpr WorldPoint origin{0, 0, 0}, anchor{100, 0, 0}, goal{5000, 0, 0};
constexpr WorldPoint junction{800, 0, 0};
constexpr std::array baseline{origin, anchor, junction, goal};

void require(bool condition, const char* message)
{
    if (condition) return;
    std::cerr << message << '\n';
    std::exit(1);
}

bool same(WorldPoint a, WorldPoint b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

OrbCandidate visible(std::string id, WorldPoint point)
{
    return {std::move(id), point, world, generation, true, true, true};
}

struct RouteCache {
    struct Leg {
        OrbLegRequest request;
        OrbLegStatus status;
        std::vector<WorldPoint> points;
    };

    std::vector<Leg> legs;
    std::vector<OrbLegRequest> reads;

    void direct(WorldPoint start, WorldPoint end)
    {
        legs.push_back({{start, end}, OrbLegStatus::Complete, {start, end}});
    }

    OrbLegResult lookup(const OrbLegRequest& request)
    {
        reads.push_back(request);
        for (const auto& leg : legs) {
            if (same(request.origin, leg.request.origin) &&
                same(request.destination, leg.request.destination)) return {leg.status, leg.points};
        }
        return {};
    }
};

OrbPlan choose(OrbDetours& planner, RouteCache& cache, std::span<const OrbCandidate> candidates,
               std::span<const WorldPoint> route = baseline, WorldPoint end = goal)
{
    return planner.choose(route.front(), end, route, candidates, generation,
                          [&](const OrbLegRequest& request) { return cache.lookup(request); });
}

void budgets_and_trip_lifetime()
{
    OrbDetours planner;
    planner.begin_trip(world, target, 5000);
    require(planner.remaining_cm() == 500, "the trip allowance is ten percent in centimeters");
    planner.begin_trip(world, target, 80000);
    require(planner.remaining_cm() == 500, "replanning the same trip retains its original allowance");
    planner.begin_trip(world, target + 1, 80000);
    require(planner.remaining_cm() == 5000, "trip allowance is capped at fifty meters");
    planner.begin_trip(world + 1, target + 1, 4000);
    require(planner.remaining_cm() == 400, "a new world begins a new trip");
    planner.begin_trip(world, target, std::numeric_limits<double>::infinity());
    require(planner.remaining_cm() == 0, "invalid initial length cannot enable detour work");
    planner.begin_trip(0, target, 80000);
    require(planner.remaining_cm() == 0, "an unowned trip is inactive");
}

void visible_current_world_forward_candidates_only()
{
    OrbDetours planner;
    planner.begin_trip(world, target, 5000);
    auto hidden = visible("hidden", {500, 0, 0});
    auto collected = hidden;
    auto special = hidden;
    auto foreign = hidden;
    auto stale = hidden;
    auto missing_identity = hidden;
    auto unknown = hidden;
    hidden.visible = false;
    collected.available = false;
    special.ordinary = false;
    foreign.world++;
    stale.generation++;
    missing_identity.id.clear();
    unknown.point.z = std::numeric_limits<double>::quiet_NaN();
    const std::array candidates{hidden, collected, special, foreign, stale, missing_identity,
                                unknown, visible("behind", {-100, 0, 0})};
    RouteCache cache;
    const auto ignored = choose(planner, cache, candidates);
    require(!ignored.excursion && !ignored.missing && cache.reads.empty(),
            "invalid, hidden, stale and behind placements never request probes");

    std::vector<OrbCandidate> bounded(128, hidden);
    bounded.push_back(visible("past cap", {500, 0, 0}));
    require(!choose(planner, cache, bounded).missing && cache.reads.empty(),
            "inspection stops after the first 128 records");
    const std::array current{visible("visible", {500, 0, 0})};
    require(!choose(planner, cache, current, baseline, {2000, 0, 0}).missing && cache.reads.empty(),
            "the optional excursion is suppressed within twenty meters of the final goal");
}

void bounded_cache_requests_and_exact_legs()
{
    OrbDetours planner;
    planner.begin_trip(world, target, 5000);
    const WorldPoint orb{400, 40, 0};
    const std::array candidates{visible("a", orb), visible("a", {500, 0, 0})};
    RouteCache cache;
    const auto first = choose(planner, cache, candidates);
    require(!first.excursion && first.missing && cache.reads.size() == 1 &&
            same(first.missing->origin, anchor) && same(first.missing->destination, orb),
            "the first miss keeps the validated forward anchor and deduplicates a repeated placement");

    cache.direct(anchor, orb);
    cache.reads.clear();
    constexpr WorldPoint moved{30, 0, 0};
    constexpr std::array moved_baseline{moved, anchor, junction, goal};
    const auto second = choose(planner, cache, candidates, moved_baseline);
    require(!second.excursion && second.missing && cache.reads.size() == 2 &&
            same(second.missing->origin, orb) && same(second.missing->destination, junction),
            "a moving player reuses checked legs and asks only for a forward rejoin");

    cache.legs.push_back({{orb, junction}, OrbLegStatus::Complete, {orb, {800, 0, 1}}});
    const auto wrong_floor = choose(planner, cache, candidates, moved_baseline);
    require(!wrong_floor.excursion && !wrong_floor.missing,
            "a completed route must end at the exact expected point and height");
    cache.legs.back() = {{orb, junction}, OrbLegStatus::Unavailable, {orb, junction}};
    const auto partial = choose(planner, cache, candidates, moved_baseline);
    require(!partial.excursion && !partial.missing,
            "unavailable or partial route evidence cannot supply a steering point");
    cache.legs.back() = {{orb, junction}, OrbLegStatus::Complete, {orb, junction}};
    const auto final = choose(planner, cache, candidates, moved_baseline).excursion;
    require(final && final->rejoin == 2 && final->points.size() == 4 &&
            same(final->points.front(), moved) && same(final->points.back(), junction),
            "only two complete legs splice into the live origin and the verified baseline");
}

void budget_caps_and_active_cancellation()
{
    OrbDetours planner;
    planner.begin_trip(world, target, 5000);
    const WorldPoint orb{500, 500, 0};
    const std::array candidates{visible("placement", orb)};
    RouteCache cache;
    cache.direct(anchor, orb);
    cache.direct(orb, junction);
    require(!choose(planner, cache, candidates).excursion,
            "an excursion cannot spend more than the remaining trip budget");

    planner.begin_trip(world, target + 1, 80000);
    const WorldPoint far{500, 1800, 0};
    cache.direct(anchor, far);
    cache.direct(far, junction);
    const std::array far_candidates{visible("far", far)};
    require(!choose(planner, cache, far_candidates).excursion,
            "a large trip does not permit a single excursion over fifteen meters");

    const auto quote = choose(planner, cache, candidates).excursion;
    require(quote && quote->extra_cm > 500 && quote->extra_cm < 1500 &&
            planner.remaining_cm() == 5000 && planner.still_visible(candidates, generation),
            "a candidate may be planned before its allowance is charged");
    auto different = *quote;
    different.id = "different";
    require(!planner.commit(different), "a different placement cannot cash the quote");
    require(planner.commit(*quote), "the selected and fully routed excursion can be committed");
    const auto remaining = planner.remaining_cm();
    require(remaining == 5000 - quote->extra_cm && planner.commit(*quote) &&
            planner.remaining_cm() == remaining, "committing the same excursion charges exactly once");
    require(!choose(planner, cache, candidates).excursion, "active excursions own their route");

    auto hidden = candidates;
    hidden[0].visible = false;
    auto moved = candidates;
    moved[0].point.z += 1;
    require(!planner.still_visible(hidden, generation) &&
            !planner.still_visible(moved, generation) &&
            !planner.still_visible(candidates, generation + 1),
            "a hidden, moved or old-generation active anchor requires abandonment");
    planner.finish();
    planner.begin_trip(world, target + 1, 100000);
    require(planner.remaining_cm() == remaining && !planner.commit(*quote) &&
            !choose(planner, cache, candidates).excursion,
            "cancel retains spent allowance and cannot reopen the same attempted anchor");
    planner.begin_trip(world, target, 80000);
    const auto again = choose(planner, cache, candidates).excursion;
    require(again && !planner.commit(*quote), "a fresh trip quotes its own selection");
    planner.finish();
    const auto after_finish = choose(planner, cache, candidates).excursion;
    require(after_finish && !planner.commit(*again) && planner.remaining_cm() == 5000,
            "finishing an uncommitted plan preserves allowance and expires its copy");
}

void coverage_per_meter_and_cumulative_budget()
{
    OrbDetours planner;
    planner.begin_trip(world, target, 5000);
    RouteCache cache;
    const auto cheap = visible("cheap", {400, -160, 0});
    const auto pair = visible("pair", {400, 200, 0});
    const auto companion = visible("along leg", {250, 100, 0});
    cache.direct(anchor, cheap.point);
    cache.direct(cheap.point, junction);
    cache.direct(anchor, pair.point);
    cache.direct(pair.point, junction);
    const std::array coverage{cheap, pair, companion};
    const auto preferred = choose(planner, cache, coverage).excursion;
    require(preferred && preferred->id == "pair" && preferred->extra_cm > 100 &&
            preferred->orb_ids == std::vector<std::string>{"along leg", "pair"},
            "coverage per extra meter outranks the smallest individual cost");

    planner.begin_trip(world, target + 1, 8000);
    const auto first = visible("first", {400, 400, 0});
    const auto second = visible("second", {500, 450, 0});
    cache.direct(anchor, first.point);
    cache.direct(first.point, junction);
    cache.direct(anchor, second.point);
    cache.direct(second.point, junction);
    const std::array first_only{first}, second_only{second};
    const auto quote = choose(planner, cache, first_only).excursion;
    require(quote && planner.commit(*quote) && quote->extra_cm < 800,
            "a first excursion can spend part of the trip allowance");
    planner.finish();
    require(!choose(planner, cache, second_only).excursion && planner.remaining_cm() == 800 - quote->extra_cm,
            "a later excursion cannot exceed the trip's remaining allowance");
}

void projection_and_zero_cost_priority()
{
    OrbDetours planner;
    planner.begin_trip(world, target, 5000);
    RouteCache cache;
    const WorldPoint orb{200, 0, 0}, along{500, 0, 0}, high{450, 0, 10};
    const WorldPoint missing{700, 2, 0};
    const std::array candidates{visible("missing", missing), visible("2", orb),
                                visible("10", along), visible("high", high)};
    cache.direct(anchor, orb);
    cache.direct(orb, junction);
    cache.direct(anchor, along);
    cache.direct(along, junction);
    cache.direct(anchor, high);
    cache.direct(high, junction);
    const auto zero = choose(planner, cache, candidates);
    require(zero.excursion && !zero.missing && zero.excursion->id == "10" &&
            zero.excursion->extra_cm == 0 &&
            zero.excursion->orb_ids == std::vector<std::string>{"10", "2"},
            "cached zero-cost coverage wins and ranks ties by stable identity");
    planner.finish();

    constexpr std::array loop{origin, anchor, WorldPoint{200, 100, 0},
                              WorldPoint{100, 100, 0}, anchor, junction};
    cache.legs.push_back({{anchor, anchor}, OrbLegStatus::Complete, {anchor}});
    const std::array at_crossing{visible("crossing", anchor)};
    const auto crossing = choose(planner, cache, at_crossing, loop).excursion;
    require(crossing && crossing->rejoin == 4,
            "an overlapping baseline projects to its later forward occurrence");
}
}

int main()
{
    budgets_and_trip_lifetime();
    visible_current_world_forward_candidates_only();
    bounded_cache_requests_and_exact_legs();
    budget_caps_and_active_cancellation();
    coverage_per_meter_and_cumulative_budget();
    projection_and_zero_cost_priority();
}
