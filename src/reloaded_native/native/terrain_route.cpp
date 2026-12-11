#include "terrain_route.h"

#include "orb_detours.h"
#include "orb_observation.h"
#include "world_visibility_ray.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <unordered_map>
#include <utility>

namespace kakarot::native {
namespace {

// Values are centimeters, except the dimensionless surface normal.
constexpr double terrain_epsilon = 0.01;
// PhysX reports world-space contacts in floats. At map-scale coordinates
// a vertical trace can return a contact a few hundredths of a centimeter off axis.
constexpr double floor_hit_tolerance = 0.25;
constexpr double grid_epsilon = 0.0001;
constexpr double grid_step = 200;
constexpr double search_radius = 3000;
constexpr double survey_step = 300;
constexpr double survey_radius = 4800;
constexpr double edge_limit = 400;
constexpr double flight_edge_limit = 1600;
constexpr double walking_prefix_progress = 600;
constexpr double dimension_limit = 2000;
constexpr double interaction_motion = 25;
constexpr double interaction_stop_tolerance = 20;
constexpr std::size_t max_nodes = 256;
constexpr unsigned max_traces = 16;
// In game the budget is wall time. 1.5 ms / 16 traces per 100 ms poll made a replan take
// seconds (4 s measured, 2026-12-05); 3 ms / 48 traces keeps a poll well under a frame.
constexpr unsigned live_max_traces = 48;
// A running player rarely crosses a 1-2 m waypoint within a capsule radius of its leg: with that
// corridor the waypoint fell behind and the beacon flipped front/back for a minute (2026-12-05
// drive). Crossing the waypoint's plane within 1.5 m of the leg counts as passing it; the next
// leg is still collision-checked from the player's real position.
constexpr double ground_pass_lateral = 150;
constexpr double retry_movement = 300;
// A coarse survey only checks floor at its 3 m nodes, so on cliffs it keeps offering legs the live
// check rejects. Forgetting the rejection after 40 cm re-offered the same survey every few steps
// (10-20 s planning loops, 2026-12-05); the local search covers the next 10 m instead.
constexpr double survey_rejection_radius = 1000;
// A local search that explored every reachable node without a path proves the player is boxed in
// (a riverbank under cliffs): searching again from the same spot costs ~17 s and fails the same way,
// and the retry window kept the planner busy 90% of the time (2026-12-05); a 20 s hold still left it
// planning half the time. Hold the straight-line fallback, with no time limit, until the player has
// moved this far, takes off or lands (movement change), or the target changes.
constexpr double exhausted_retry_movement = 1000;
// Stuck: input acceleration above this (cm/s^2; idle reads exactly 0, a held stick ~1e6) while the
// character moves slower than 25 cm/s, for 1.5 s.
constexpr double stuck_min_acceleration = 100;
constexpr double stuck_max_speed = 25;
constexpr auto stuck_after = std::chrono::milliseconds(1500);
constexpr auto live_trace_budget = std::chrono::microseconds(3000);
constexpr unsigned max_support_samples = 512;
// Buildings. The 2 m search grid steps over doorways, and a search that only accepts points nearer
// the goal never leaves a house whose door is on the far side (Kame House, 2026-12-10: no
// ATDoorVolume there, so no exit to guide to either). Under a roof, with the goal in the open, the
// route first looks for the nearest open sky on a grid of one capsule radius.
constexpr double exit_radius = 1500;
constexpr double exit_min_step = 30, exit_max_step = 60;
constexpr std::size_t exit_max_nodes = 1500;
constexpr double roof_reach = 1500;
// Farther than this the goal is not in the same house.
constexpr double indoor_goal_range = 2500;
// No way out found from here: the covered place is larger than a house (a cave, a ship).
constexpr double exit_retry_movement = 3000;
// Once outside, a goal across the house must not lead back in through the same door.
constexpr double exit_memory_radius = 2500;
// A jump or a short drop (the edge of a porch) has no movement mode a route can be checked in.
// It ends within a second, so keep the last checked leg instead of dropping the route.
constexpr auto airborne_grace = std::chrono::milliseconds(1500);
constexpr auto no_node = std::numeric_limits<std::size_t>::max();

bool same(WorldPoint a, WorldPoint b, double epsilon = terrain_epsilon)
{
    return std::abs(a.x - b.x) <= epsilon && std::abs(a.y - b.y) <= epsilon &&
           std::abs(a.z - b.z) <= epsilon;
}

bool identical(WorldPoint a, WorldPoint b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

bool valid(const TerrainSample& value)
{
    return finite(value.position) && value.generation != 0 &&
        std::isfinite(value.radius) && value.radius > 0 && value.radius <= dimension_limit &&
        std::isfinite(value.half_height) && value.half_height >= value.radius &&
        value.half_height <= dimension_limit &&
        std::isfinite(value.step_height) && value.step_height >= 0 &&
        value.step_height <= value.half_height * 2 &&
        std::isfinite(value.walkable_floor_z) && value.walkable_floor_z > 0 && value.walkable_floor_z <= 1 &&
        (value.movement == TerrainMovement::Flying ||
         (value.movement == TerrainMovement::Ground && std::isfinite(value.floor_clearance) &&
          value.floor_clearance >= 0 && value.floor_clearance <= value.step_height));
}

bool same_geometry(const TerrainSample& a, const TerrainSample& b)
{
    return a.generation == b.generation && a.movement == b.movement &&
        a.radius == b.radius && a.half_height == b.half_height &&
        a.step_height == b.step_height && a.walkable_floor_z == b.walkable_floor_z;
}

bool at_goal(const TerrainSample& sample, WorldPoint point, WorldPoint goal)
{
    if (sample.movement == TerrainMovement::Flying) return same(point, goal, grid_epsilon);
    return ground_distance(point, goal) <= grid_epsilon &&
           std::abs(point.z - goal.z) <= sample.half_height + sample.floor_clearance + sample.step_height;
}

struct InteractionStops {
    ObjectRef actor;
    WorldPoint center;
    std::array<WorldPoint, 9> points;
    std::size_t count{};

    std::span<const WorldPoint> candidates() const { return {points.data(), count}; }
};

InteractionStops interaction_stops(TerrainSource& source, const TerrainSample& sample,
                                   const TerrainRequest& request)
{
    InteractionStops stops{request.interaction_actor, *request.goal};
    const auto center = stops.center;
    const auto radius = sample.radius + source.actor_radius(stops.actor).value_or(0) + 8.0;
    if (request.interaction_stand) {
        const auto point = *request.interaction_stand;
        const auto range = ground_distance(center, point);
        if (finite(point) && range >= radius && range <= 220 &&
            std::abs(point.z - center.z) <= sample.half_height + sample.step_height)
            stops.points[stops.count++] = point;
    }
    const auto angle = std::atan2(sample.position.y - center.y, sample.position.x - center.x);
    constexpr int turns[]{0, 1, -1, 2, -2, 3, -3, 4};
    for (const auto turn : turns) {
        const auto direction = angle + turn * std::numbers::pi / 4;
        stops.points[stops.count++] = {center.x + radius * std::cos(direction),
                                      center.y + radius * std::sin(direction), center.z};
    }
    return stops;
}

enum class EdgeStatus { Clear, Blocked, Unknown, Pending };
enum class EdgeLane { Baseline, Detour };

struct Edge {
    EdgeStatus status{EdgeStatus::Unknown};
    WorldPoint point;
    std::string_view reason;
};

struct GroundWork {
    WorldPoint start, end, previous, next;
    unsigned divisions{}, index{};
    std::array<WorldPoint, 4> legs;
    unsigned leg{}, leg_count{};
};

struct GroundSurvey {
    WorldPoint start, end;
    std::optional<WorldPoint> support;
};

class Collision {
public:
    Collision(TerrainSource& source, unsigned limit, bool live_budget = false)
        : source_(source), limit_(std::min(limit, live_budget ? live_max_traces : max_traces)),
          live_budget_(live_budget) {}

    void begin()
    {
        used_ = 0;
        if (live_budget_) deadline_ = std::chrono::steady_clock::now() + live_trace_budget;
    }
    void clear() { work_ = {}; survey_.reset(); }
    void clear_detour() { work_[1].reset(); }
    unsigned used() const { return used_; }

    std::optional<bool> interaction_visible(const InteractionStops& stops, WorldPoint position)
    {
        if (exhausted()) return {};
        ++used_;
        return source_.interaction_visible(stops.actor, position, stops.center);
    }
    bool exhausted() const
    {
        return used_ >= limit_ || (live_budget_ && used_ >= 2 && std::chrono::steady_clock::now() >= deadline_);
    }

    WorldPoint flying_approach(const TerrainSample& sample, WorldPoint goal)
    {
        if (distance(sample.position, goal) > flight_edge_limit) return goal;
        const auto floor = trace(TerrainProbe::Line, sample, {goal.x, goal.y, goal.z + sample.step_height},
                                 {goal.x, goal.y, goal.z - sample.half_height});
        if (!floor || floor->status != TerrainHitStatus::Hit ||
            floor->normal.z < sample.walkable_floor_z || floor->normal.z > 1 + grid_epsilon ||
            ground_distance(floor->point, goal) > floor_hit_tolerance ||
            floor->point.z > goal.z + sample.step_height || floor->point.z < goal.z - sample.half_height) return goal;
        // A pickup is drawn at its actor origin. Aim the player's capsule
        // above that same floor and still sweep all the way to the approach.
        goal.z = std::max(goal.z, floor->point.z + sample.half_height + 3.0);
        return goal;
    }

    // Whether something solid hangs over the point; none while the trace budget is spent.
    std::optional<bool> roofed(const TerrainSample& sample, WorldPoint point)
    {
        const auto hit = trace(TerrainProbe::Line, sample, point, {point.x, point.y, point.z + roof_reach});
        if (!hit) return {};
        return hit->status == TerrainHitStatus::Hit;
    }

    OrbAdmission pickup(const OrbPlacement& orb, const TerrainSample& sample, std::uint64_t world)
    {
        // Keep a grounded line and its overlap check in the same update.
        if (sample.movement == TerrainMovement::Ground && limit_ - used_ < 2)
            return {OrbAdmissionStatus::Deferred};
        return admit_orb(orb, sample, world, [&](TerrainProbe kind, WorldPoint a, WorldPoint b) {
            return trace(kind, sample, a, b);
        });
    }

    Edge edge(const TerrainSample& sample, WorldPoint start, WorldPoint end,
              EdgeLane lane = EdgeLane::Baseline)
    {
        const auto limit = sample.movement == TerrainMovement::Flying ? flight_edge_limit : edge_limit;
        if (!finite(start) || !finite(end) || distance(start, end) > limit + grid_epsilon)
            return {EdgeStatus::Unknown, {}, "outside local edge horizon"};
        if (sample.movement == TerrainMovement::Flying) {
            const auto hit = trace(TerrainProbe::Capsule, sample, start, end);
            if (!hit) return {EdgeStatus::Pending};
            if (hit->status == TerrainHitStatus::Clear) return {EdgeStatus::Clear, end};
            return collision_failure(*hit);
        }
        auto& partial = work_[lane == EdgeLane::Detour ? 1 : 0];
        if (!partial || !identical(partial->start, start) || !identical(partial->end, end)) {
            partial.reset();
            const double required = std::ceil(distance(start, end) / sample.radius);
            if (required > max_support_samples)
                return {EdgeStatus::Unknown, {}, "capsule too small for bounded ground samples"};
            partial.emplace();
            partial->start = start;
            partial->end = end;
            partial->previous = start;
            partial->divisions = std::max(1u, static_cast<unsigned>(required));
            // The native capsule or the preceding checked edge already
            // establishes this starting pose. Begin with the first new floor.
            partial->index = 1;
        }
        auto& work = *partial;
        while (work.index <= work.divisions) {
            if (!work.leg_count) {
                const auto support = floor(sample, work);
                if (support.status == EdgeStatus::Pending) return support;
                if (support.status != EdgeStatus::Clear) {
                    partial.reset();
                    return support;
                }
                work.next = support.point;
                work.legs[0] = work.previous;
                if (std::abs(work.previous.z - work.next.z) <= terrain_epsilon) {
                    work.legs[1] = work.next;
                    work.leg_count = 2;
                } else {
                    const double high = std::max(work.previous.z, work.next.z) + terrain_epsilon;
                    work.legs[1] = {work.previous.x, work.previous.y, high};
                    work.legs[2] = {work.next.x, work.next.y, high};
                    work.legs[3] = work.next;
                    work.leg_count = 4;
                }
                work.leg = 1;
            }
            for (; work.leg < work.leg_count; ++work.leg) {
                const auto hit = trace(TerrainProbe::Capsule, sample, work.legs[work.leg - 1],
                                       work.legs[work.leg]);
                if (!hit) return {EdgeStatus::Pending};
                if (hit->status != TerrainHitStatus::Clear) {
                    partial.reset();
                    return collision_failure(*hit);
                }
            }
            work.previous = work.next;
            ++work.index;
            work.leg_count = 0;
        }
        const auto end_point = work.previous;
        partial.reset();
        return {EdgeStatus::Clear, end_point};
    }

    Edge survey_ground(const TerrainSample& sample, WorldPoint start, WorldPoint end)
    {
        if (!survey_ || !identical(survey_->start, start) || !identical(survey_->end, end))
            survey_ = GroundSurvey{start, end};
        const auto pitch = std::sqrt(1 / (sample.walkable_floor_z * sample.walkable_floor_z) - 1);
        const auto reach = sample.step_height + ground_distance(start, end) * pitch;
        if (!survey_->support) {
            const auto support = floor(sample, {start, end, start, {}, 1, 1}, reach);
            if (support.status != EdgeStatus::Clear) return support;
            survey_->support = support.point;
        }
        const auto to = *survey_->support;
        const auto hit = trace(TerrainProbe::Capsule, sample, start, to);
        if (!hit) return {EdgeStatus::Pending};
        survey_.reset();
        // An inclined sweep can meet the walkable ground at a crest. These
        // nodes are only search candidates. The live edge checks every cue.
        if (hit->status == TerrainHitStatus::Clear ||
            (hit->status == TerrainHitStatus::Hit && hit->normal.z >= sample.walkable_floor_z &&
             hit->point.z <= std::lerp(start.z, to.z, hit->distance_cm / distance(start, to)) -
                (sample.half_height - sample.radius))) return {EdgeStatus::Clear, to};
        return collision_failure(*hit);
    }

private:
    std::optional<TerrainHit> trace(TerrainProbe kind, const TerrainSample& sample,
                                   WorldPoint start, WorldPoint end)
    {
        if (exhausted()) return std::nullopt;
        ++used_;
        auto result = source_.trace(kind, sample, start, end);
        if (result.status == TerrainHitStatus::Hit &&
            (!finite(result.point) || !finite(result.normal) ||
             !std::isfinite(result.distance_cm) || result.distance_cm < 0))
            return TerrainHit{};
        return result;
    }

    static Edge collision_failure(const TerrainHit& hit)
    {
        if (hit.status == TerrainHitStatus::Blocked) return {EdgeStatus::Blocked, {}, "initial penetration"};
        if (hit.status == TerrainHitStatus::Hit) return {EdgeStatus::Blocked, {}, "capsule clearance"};
        return {EdgeStatus::Unknown, {}, "collision trace unavailable"};
    }

    Edge floor(const TerrainSample& sample, const GroundWork& work, double reach = -1)
    {
        const double fraction = static_cast<double>(work.index) / work.divisions;
        const double x = std::lerp(work.start.x, work.end.x, fraction);
        const double y = std::lerp(work.start.y, work.end.y, fraction);
        const double foot = work.previous.z - sample.half_height - sample.floor_clearance;
        if (reach < 0) reach = sample.step_height + terrain_epsilon;
        const auto hit = trace(TerrainProbe::Line, sample, {x, y, foot + reach}, {x, y, foot - reach});
        if (!hit) return {EdgeStatus::Pending};
        if (hit->status == TerrainHitStatus::Clear)
            return {EdgeStatus::Blocked, {}, "no floor support"};
        if (hit->status != TerrainHitStatus::Hit) return collision_failure(*hit);
        if (ground_distance(hit->point, {x, y, 0}) > floor_hit_tolerance ||
            std::abs(hit->point.z - foot) > reach)
            return {EdgeStatus::Blocked, {}, "step exceeds movement limit"};
        if (hit->normal.z < sample.walkable_floor_z || hit->normal.z > 1 + grid_epsilon)
            return {EdgeStatus::Blocked, {}, "unwalkable floor slope"};
        // Keep the lower sphere its radius away from the support plane.
        // A vertical line locates the plane below its center, which puts the
        // side of the sphere inside a slope if used as the capsule bottom.
        const double slope_lift = sample.radius * (1 / std::min(1.0, hit->normal.z) - 1);
        const double center = hit->point.z + sample.half_height + sample.floor_clearance + slope_lift;
        if (std::abs(center - work.previous.z) > reach)
            return {EdgeStatus::Blocked, {}, "step exceeds movement limit"};
        return {EdgeStatus::Clear, {x, y, center}};
    }

    TerrainSource& source_;
    unsigned limit_{};
    unsigned used_{};
    bool live_budget_{};
    GuidanceTime deadline_{};
    std::array<std::optional<GroundWork>, 2> work_;
    std::optional<GroundSurvey> survey_;
};

struct Grid {
    int x{}, y{}, z{};
    bool operator==(const Grid&) const = default;
};

struct GridHash {
    std::size_t operator()(Grid cell) const noexcept
    {
        // All search cells stay in a radius of 15 grid steps from the origin.
        return static_cast<std::size_t>((cell.x + 16) * 1089 + (cell.y + 16) * 33 + cell.z + 16);
    }
};

struct Node {
    Grid cell;
    WorldPoint point;
    double cost{}, remaining{};
    std::size_t parent{no_node};
    bool closed{};
    bool open_sky{};
};

struct Target {
    Grid cell;
    WorldPoint point;
    bool goal{};
};

enum class SearchStatus { Pending, Complete, Local, Unavailable };

class Search {
public:
    Search(WorldPoint origin, WorldPoint goal, TerrainMovement movement,
           std::optional<InteractionStops> interaction = {}, bool survey = false,
           bool avoid_roof = false, double exit_step = 0)
        : origin_(origin), goal_(goal), movement_(movement),
          survey_(survey), avoid_roof_(avoid_roof), exit_step_(exit_step),
          outside_(exit_step > 0 || distance(origin, goal) > radius() + grid_epsilon),
          interaction_(std::move(interaction))
    {
        nodes_.reserve(node_limit());
        nodes_.push_back({{}, origin, 0, distance(origin, goal)});
        best_.emplace(Grid{}, 0);
    }

    WorldPoint origin() const { return origin_; }
    bool surveying() const { return survey_; }
    // Looking for the nearest open sky instead of the goal.
    bool leaving() const { return exit_step_ > 0; }

    SearchStatus step(Collision& collision, const TerrainSample& sample, std::vector<WorldPoint>& path,
                      EdgeLane lane = EdgeLane::Baseline)
    {
        while (!collision.exhausted()) {
            if (nodes_.size() >= node_limit()) return finish(path, true);
            if (current_ == no_node || next_ == targets_.size()) {
                current_ = open_node();
                if (current_ == no_node) return finish(path, false);
                nodes_[current_].closed = true;
                make_targets(nodes_[current_]);
                next_ = 0;
                if (targets_.empty()) continue;
            }
            const auto& node = nodes_[current_];
            const auto& target = targets_[next_];
            const auto known = target.goal ? best_.end() : best_.find(target.cell);
            if (known != best_.end()) {
                const auto& prior = nodes_[known->second];
                if (prior.closed || prior.cost <= node.cost + distance(node.point, target.point) + grid_epsilon) {
                    ++next_;
                    continue;
                }
            }
            const auto edge = stop_check_ ? *stop_check_ : survey_ && !target.goal ?
                collision.survey_ground(sample, node.point, target.point)
                : collision.edge(sample, node.point, target.point, lane);
            if (edge.status == EdgeStatus::Pending) return SearchStatus::Pending;
            if (interaction_ && target.goal && edge.status == EdgeStatus::Clear &&
                matches(sample, target, edge.point)) {
                const auto visible = collision.interaction_visible(*interaction_, edge.point);
                if (!visible) {
                    stop_check_ = edge;
                    return SearchStatus::Pending;
                }
                stop_check_.reset();
                if (!*visible) {
                    ++next_;
                    continue;
                }
            }
            bool open_sky = false;
            if ((leaving() || avoid_roof_) && !target.goal && edge.status == EdgeStatus::Clear &&
                matches(sample, target, edge.point)) {
                const auto roofed = collision.roofed(sample, edge.point);
                if (!roofed) {
                    stop_check_ = edge;
                    return SearchStatus::Pending;
                }
                stop_check_.reset();
                if (avoid_roof_ && *roofed) {
                    ++next_;
                    continue;
                }
                open_sky = !*roofed;
            }
            ++next_;
            if (edge.status != EdgeStatus::Clear || !matches(sample, target, edge.point)) continue;
            const double cost = node.cost + distance(node.point, edge.point);
            if (known != best_.end() && nodes_[known->second].cost <= cost + grid_epsilon) continue;

            const auto index = nodes_.size();
            const double remaining = distance(edge.point, goal_);
            nodes_.push_back({target.cell, edge.point, cost, remaining, current_, false, open_sky});
            if (leaving()) {
                // Two nodes in a row: one clear line can be a gap in the roof.
                if (open_sky && nodes_[current_].open_sky) {
                    path = reconstruct(index);
                    return SearchStatus::Complete;
                }
                best_.insert_or_assign(target.cell, index);
                continue;
            }
            if (target.goal || (!interaction_ && at_goal(sample, edge.point, goal_))) {
                path = reconstruct(index);
                return SearchStatus::Complete;
            }
            if (target.goal) continue;
            best_.insert_or_assign(target.cell, index);
            if (frontier_ == no_node || closer(index, frontier_)) frontier_ = index;
            // A distant walk can start on a useful checked prefix while the
            // destination is still outside this search's local horizon.
            if (outside_ && movement_ == TerrainMovement::Ground &&
                nodes_.front().remaining - nodes_[frontier_].remaining >= walking_prefix_progress)
                return finish(path, false);
        }
        return SearchStatus::Pending;
    }

private:
    bool closer(std::size_t a, std::size_t b) const
    {
        const auto& first = nodes_[a];
        const auto& second = nodes_[b];
        if (std::abs(first.remaining - second.remaining) > grid_epsilon)
            return first.remaining < second.remaining;
        if (std::abs(first.cost - second.cost) > grid_epsilon) return first.cost < second.cost;
        return a < b;
    }

    std::size_t open_node() const
    {
        std::size_t winner = no_node;
        for (std::size_t i = 0; i < nodes_.size(); ++i) {
            const auto& node = nodes_[i];
            const auto representative = best_.find(node.cell);
            if (node.closed || representative == best_.end() || representative->second != i) continue;
            if (winner == no_node) {
                winner = i;
                continue;
            }
            const auto& current = nodes_[winner];
            const auto weight = leaving() ? 0.0 : survey_ ? 1.35 : 1.0;
            const auto total = node.cost + weight * node.remaining;
            const auto best = current.cost + weight * current.remaining;
            if (total < best - grid_epsilon ||
                (std::abs(total - best) <= grid_epsilon && closer(i, winner))) winner = i;
        }
        return winner;
    }

    void make_targets(const Node& node)
    {
        targets_.clear();
        const double diagonal = grid_step * (movement_ == TerrainMovement::Flying ? std::sqrt(3.0) : std::sqrt(2.0));
        const auto add_goal = [&](WorldPoint point) {
            if (distance(node.point, point) <= diagonal + grid_epsilon &&
                !same(node.point, point, grid_epsilon))
                targets_.push_back({{}, point, true});
        };
        if (!outside_) {
            if (interaction_) {
                for (const auto point : interaction_->candidates()) add_goal(point);
            } else {
                add_goal(goal_);
            }
        }
        const auto add = [&](Grid delta) {
            const auto spacing = leaving() ? exit_step_ : survey_ ? survey_step : grid_step;
            const WorldPoint point{node.point.x + delta.x * spacing, node.point.y + delta.y * spacing,
                                   node.point.z + delta.z * spacing};
            if (distance(origin_, point) > radius() + grid_epsilon) return;
            const Grid key{node.cell.x + delta.x, node.cell.y + delta.y, node.cell.z + delta.z};
            targets_.push_back({key, point});
        };
        if (movement_ == TerrainMovement::Ground) {
            constexpr Grid directions[]{{1, 0}, {-1, 0}, {0, 1}, {0, -1},
                                        {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
            // The way out is walked on a fine grid: four neighbors reach everything, at half the cost.
            for (const auto delta : std::span(directions).first(leaving() ? 4 : 8)) add(delta);
        } else {
            for (int z = -1; z <= 1; ++z)
                for (int y = -1; y <= 1; ++y)
                    for (int x = -1; x <= 1; ++x)
                        if (x || y || z) add({x, y, z});
        }
    }

    bool matches(const TerrainSample& sample, const Target& target, WorldPoint point) const
    {
        if (!finite(point) || distance(origin_, point) > radius() + grid_epsilon) return false;
        if (target.goal) return at_goal(sample, point, target.point);
        if (movement_ == TerrainMovement::Flying) return same(point, target.point, grid_epsilon);
        return std::abs(point.x - target.point.x) <= grid_epsilon &&
               std::abs(point.y - target.point.y) <= grid_epsilon;
    }

    std::vector<WorldPoint> reconstruct(std::size_t node) const
    {
        std::vector<WorldPoint> path;
        while (node != no_node) {
            path.push_back(nodes_[node].point);
            node = nodes_[node].parent;
        }
        std::ranges::reverse(path);
        return path;
    }

    SearchStatus finish(std::vector<WorldPoint>& path, bool limit) const
    {
        if (leaving() || frontier_ == no_node || (!outside_ && !limit) ||
            nodes_[frontier_].remaining >= nodes_.front().remaining - grid_epsilon)
            return SearchStatus::Unavailable;
        path = reconstruct(frontier_);
        return SearchStatus::Local;
    }

    double radius() const { return leaving() ? exit_radius : survey_ ? survey_radius : search_radius; }
    std::size_t node_limit() const { return leaving() ? exit_max_nodes : max_nodes; }

    WorldPoint origin_, goal_;
    TerrainMovement movement_;
    bool survey_{};
    bool avoid_roof_{};
    double exit_step_{};
    bool outside_{};
    std::optional<InteractionStops> interaction_;
    std::optional<Edge> stop_check_;
    std::vector<Node> nodes_;
    std::unordered_map<Grid, std::size_t, GridHash> best_;
    std::size_t current_{no_node}, next_{}, frontier_{no_node};
    std::vector<Target> targets_;
};

struct Segment {
    WorldPoint start, end;
};

std::optional<Segment> forward_edge(const TerrainSample& sample, WorldPoint goal)
{
    const auto start = sample.position;
    if (sample.movement == TerrainMovement::Ground) goal.z = start.z;
    const auto length = distance(start, goal);
    if (length <= grid_epsilon) return std::nullopt;
    const auto span = sample.movement == TerrainMovement::Ground ? std::min(grid_step, 2 * sample.radius) : flight_edge_limit;
    const auto t = std::min(span, length) / length;
    return Segment{start, {std::lerp(start.x, goal.x, t), std::lerp(start.y, goal.y, t),
                           std::lerp(start.z, goal.z, t)}};
}

bool passed_ground_waypoint(const TerrainSample& sample, WorldPoint from, WorldPoint waypoint)
{
    const auto leg_x = waypoint.x - from.x;
    const auto leg_y = waypoint.y - from.y;
    const auto length = std::hypot(leg_x, leg_y);
    if (length <= grid_epsilon) return false;
    const auto x = sample.position.x - waypoint.x;
    const auto y = sample.position.y - waypoint.y;
    const auto ahead = (x * leg_x + y * leg_y) / length;
    return ahead > 0 && ahead <= edge_limit &&
        std::abs(x * leg_y - y * leg_x) <= std::max(sample.radius, ground_pass_lateral) * length &&
        std::abs(sample.position.z - waypoint.z) <= std::max(sample.step_height, sample.half_height);
}

bool going_around(WorldPoint from, WorldPoint next, WorldPoint goal)
{
    const WorldPoint u{next.x - from.x, next.y - from.y, next.z - from.z};
    const WorldPoint v{goal.x - from.x, goal.y - from.y, goal.z - from.z};
    const WorldPoint cross{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    return cross.x * cross.x + cross.y * cross.y + cross.z * cross.z > 1'000'000;
}

constexpr std::string_view library_type = "/Script/Engine.KismetSystemLibrary";
constexpr std::string_view primitive_type = "/Script/Engine.PrimitiveComponent";
constexpr std::string_view capsule_type = "/Script/Engine.CapsuleComponent";
constexpr std::string_view movement_type = "/Script/Engine.CharacterMovementComponent";
constexpr std::string_view actor_type = "/Script/Engine.Actor";

enum class ParameterRole { Input, Output, Return };

struct Parameter {
    std::string_view name, kind;
    std::uint32_t offset, size;
    std::string_view type;
    ParameterRole role{ParameterRole::Input};
};

// Reflected parameters for the verified Original thunks. HD keeps the same
// inputs and 0x88 hit size, but aligns the hit and the remaining fields four
// bytes earlier. The hit's own fields also have a different layout.
constexpr Parameter capsule_parameters[]{
    {"WorldContextObject", "ObjectProperty", 0, 8},
    {"Start", "StructProperty", 8, 12, "Vector"},
    {"End", "StructProperty", 20, 12, "Vector"},
    {"Radius", "FloatProperty", 32, 4},
    {"HalfHeight", "FloatProperty", 36, 4},
    {"ProfileName", "NameProperty", 40, 8},
    {"bTraceComplex", "BoolProperty", 48, 1},
    {"ActorsToIgnore", "ArrayProperty", 56, 16},
    {"DrawDebugType", "ByteProperty", 72, 1},
    {"OutHit", "StructProperty", 80, 0x88, "HitResult", ParameterRole::Output},
    {"bIgnoreSelf", "BoolProperty", 216, 1},
    {"TraceColor", "StructProperty", 220, 16, "LinearColor"},
    {"TraceHitColor", "StructProperty", 236, 16, "LinearColor"},
    {"DrawTime", "FloatProperty", 252, 4},
    {"ReturnValue", "BoolProperty", 256, 1, {}, ParameterRole::Return},
};

constexpr Parameter line_parameters[]{
    {"WorldContextObject", "ObjectProperty", 0, 8},
    {"Start", "StructProperty", 8, 12, "Vector"},
    {"End", "StructProperty", 20, 12, "Vector"},
    {"ProfileName", "NameProperty", 32, 8},
    {"bTraceComplex", "BoolProperty", 40, 1},
    {"ActorsToIgnore", "ArrayProperty", 48, 16},
    {"DrawDebugType", "ByteProperty", 64, 1},
    {"OutHit", "StructProperty", 72, 0x88, "HitResult", ParameterRole::Output},
    {"bIgnoreSelf", "BoolProperty", 208, 1},
    {"TraceColor", "StructProperty", 212, 16, "LinearColor"},
    {"TraceHitColor", "StructProperty", 228, 16, "LinearColor"},
    {"DrawTime", "FloatProperty", 244, 4},
    {"ReturnValue", "BoolProperty", 248, 1, {}, ParameterRole::Return},
};

constexpr Parameter enabled_parameters[]{{"ReturnValue", "ByteProperty", 0, 1, {}, ParameterRole::Return}};
constexpr Parameter profile_parameters[]{{"ReturnValue", "NameProperty", 0, 8, {}, ParameterRole::Return}};
constexpr Parameter float_parameters[]{{"ReturnValue", "FloatProperty", 0, 4, {}, ParameterRole::Return}};
constexpr Parameter location_parameters[]{{"ReturnValue", "StructProperty", 0, 12, "Vector", ParameterRole::Return}};

struct HitLayout {
    std::uint32_t flags, time, distance, point, normal;
};

struct CollisionLayout {
    HitLayout hit;
    std::uint32_t trace_tail_shift;
    std::uint32_t movement_mode, step_height, floor_normal, floor, floor_size, floor_hit;
    std::uint32_t capsule_member, movement_member, profile_stride;
};

constexpr CollisionLayout original_layout{
    {0, 0x08, 0x0c, 0x1c, 0x34}, 0,
    0x1b8, 0x1a4, 0x1b4, 0x328, 0x98, 0x10, 0x3a8, 0x3a0, 0x60
};
constexpr CollisionLayout hd_layout{
    {0x5d, 0x04, 0x08, 0x18, 0x30}, 4,
    0x180, 0x16c, 0x17c, 0x310, 0x94, 0x0c, 0x2a8, 0x2a0, 0x48
};

ObjectRef property_object(Unreal421& engine, const ObjectRef& owner, std::string_view name,
                          std::optional<std::uint32_t> offset = {})
{
    if (!engine.live(owner)) return {};
    const auto field = engine.field(engine.capture(owner.type), name);
    if (!field || field->kind != "ObjectProperty" ||
        field->size != sizeof(std::uintptr_t) || field->dimension != 1 ||
        (offset && field->offset != *offset)) return {};
    return engine.capture(read<std::uintptr_t>(owner.address + field->offset).value_or(0));
}

bool exact_field(Unreal421& engine, const ObjectRef& type, std::string_view name,
                 std::string_view kind, std::uint32_t offset, std::uint32_t size)
{
    const auto field = engine.field(type, name);
    return field && field->kind == kind && field->offset == offset &&
           field->size == size && field->dimension == 1;
}

std::optional<std::uint8_t> bool_field_mask(Unreal421& engine, const Field& field)
{
    if (field.kind != "BoolProperty" || field.size != 1 || engine.bool_byte_offset(field) != 0) return {};
    const auto mask = engine.bool_mask(field);
    return mask ? std::optional{mask} : std::nullopt;
}

bool prefix_matches(std::uintptr_t address, std::string_view expected)
{
    std::array<std::uint8_t, 32> actual{};
    if (expected.size() % 2 || expected.size() / 2 > actual.size() ||
        !guarded_copy(actual.data(), address, expected.size() / 2)) return false;
    const auto nibble = [](char ch) { return ch <= '9' ? ch - '0' : ch - 'A' + 10; };
    for (std::size_t i = 0; i < expected.size() / 2; ++i) {
        if (actual[i] != nibble(expected[2 * i]) * 16 + nibble(expected[2 * i + 1])) return false;
    }
    return true;
}

struct TraceRegistration {
    std::uint32_t table, name, exec;
};

bool registered_trace(std::uintptr_t base, TraceRegistration trace)
{
    using Entry = std::array<std::uintptr_t, 2>;
    return read<Entry>(base + trace.table) == Entry{base + trace.name, base + trace.exec};
}

bool trace_build(std::uintptr_t base, bool hd)
{
    if (!base || read<std::uint16_t>(base) != 0x5a4d || read<std::uint32_t>(base + 0x3c) != 504u ||
        read<std::uint32_t>(base + 504) != 0x4550u || read<std::uint16_t>(base + 508) != 0x8664 ||
        read<std::uint32_t>(base + 512) != (hd ? 1764348916u : 1764349407u) ||
        read<std::uint16_t>(base + 528) != 0x20b ||
        read<std::uint32_t>(base + 584) != (hd ? 128696320u : 107003904u)) return false;
    if (!hd) {
        // Original is encrypted on disk. Retain the observed in-memory
        // collision-thunk sentinels and check the two ByProfile registrations.
        return registered_trace(base, {0x4df7ff0, 0x4dedb60, 0x31f1cd0}) &&
            registered_trace(base, {0x4df88c0, 0x4def140, 0x31faa30}) &&
            prefix_matches(base + 0x31f1860, "48895C24085556574154415541564157488DAC2450FFFFFF4881ECB001000033") &&
            prefix_matches(base + 0x31fa630, "48895C24085556574154415541564157488DAC2470FFFFFF4881EC9001000033");
    }
    // The HD exec thunks call the ByProfile bodies at these exact addresses.
    return registered_trace(base, {0x5ebc770, 0x5ebab80, 0x45942f0}) &&
        registered_trace(base, {0x5ebd0e0, 0x5ebbb28, 0x459dc70}) &&
        prefix_matches(base + 0x45942f0, "48895C24085556574154415541564157488DAC2450FFFFFF4881ECB001000033") &&
        prefix_matches(base + 0x459dc70, "48895C24085556574154415541564157488DAC2460FFFFFF4881ECA001000033") &&
        prefix_matches(base + 0x40ede90, "40535556574154415641574881ECE00000000F29B424D0000000488B05F7DDB6") &&
        prefix_matches(base + 0x4103c20, "48895C242055565741544155415641574881ECB0000000488B056A80B5024833");
}

struct Binding {
    ObjectRef owner;
    ObjectRef function;
    std::uint8_t ignore_self_mask{};
    std::uint8_t return_mask{};
    std::uint8_t blocking_mask{};
    std::uint8_t penetration_mask{};
    std::uint32_t hit_offset{}, ignore_offset{}, return_offset{};
};

std::optional<Binding> bind_terrain_function(Unreal421& engine, std::string_view owner_name,
    std::string_view fn_name, std::span<const Parameter> parameters, const CollisionLayout* trace = nullptr)
{
    const auto owner = engine.find(owner_name);
    const auto descriptor = engine.field(owner, fn_name);
    if (!descriptor || descriptor->kind != "Function") return {};
    const auto function = descriptor->descriptor.object;
    const auto header = engine.inspect(function);
    constexpr std::uint32_t native = 0x400;
    constexpr std::uint32_t static_flag = 0x2000;
    const auto flags = engine.function_flags(function);
    if (!header || header->outer != owner.address || !flags || !(*flags & native) ||
        static_cast<bool>(*flags & static_flag) != (trace != nullptr) || engine.kind_of(function) != "Function") return {};
    const auto size = engine.parameter_size(function);
    const auto original_hit = std::ranges::find(parameters, "OutHit", &Parameter::name);
    const auto shift = trace ? trace->trace_tail_shift : 0;
    if (trace && original_hit == parameters.end()) return {};
    const auto bytes = parameters.back().offset + parameters.back().size - shift;
    if (!size || *size < bytes || *size > (trace ? ((bytes + 7) & ~7u) : bytes)) return {};

    constexpr std::uint64_t const_parameter = 0x2;
    constexpr std::uint64_t input_parameter = 0x80;
    constexpr std::uint64_t output_parameter = 0x100;
    constexpr std::uint64_t return_parameter = 0x400;
    std::uint32_t matched = 0;
    Binding result{owner, function};
    for (const auto& field : engine.fields(function)) {
        if (!(field.flags & input_parameter)) continue;
        const auto name_id = engine.field_name(field.descriptor);
        if (!name_id) return {};
        const auto name = engine.name(*name_id);
        const auto param = std::ranges::find(parameters, name, &Parameter::name);
        if (param == parameters.end()) return {};
        const auto offset = param->offset - (trace && param->offset >= original_hit->offset ? shift : 0);
        const auto output = (field.flags & output_parameter) && !(field.flags & const_parameter);
        if (field.kind != param->kind || field.offset != offset || field.size != param->size || field.dimension != 1 ||
            static_cast<bool>(field.flags & return_parameter) != (param->role == ParameterRole::Return) ||
            (param->role != ParameterRole::Return && output != (param->role == ParameterRole::Output))) return {};
        const std::uint32_t bit = 1u << static_cast<unsigned>(param - parameters.begin());
        if (matched & bit) return {};
        matched |= bit;

        const auto type = param->type.empty() ? ObjectRef{} : engine.capture(engine.property_type(field));
        if (!param->type.empty() && engine.name_of(type) != param->type) return {};
        if (name == "ActorsToIgnore") {
            const auto inner = engine.inner_property(field);
            if (!inner || inner->kind != "ObjectProperty" || inner->size != 8 || inner->dimension != 1 ||
                engine.path_of(engine.capture(engine.property_type(*inner))) != actor_type)
                return {};
        } else if (field.kind == "BoolProperty") {
            const auto mask = bool_field_mask(engine, field);
            if (!mask) return {};
            if (name == "bIgnoreSelf") {
                result.ignore_self_mask = *mask;
                result.ignore_offset = field.offset;
            }
            if (name == "ReturnValue") {
                result.return_mask = *mask;
                result.return_offset = field.offset;
            }
        } else if (name == "OutHit") {
            if (!trace) return {};
            const auto& offsets = trace->hit;
            const auto blocking = engine.field(type, "bBlockingHit");
            const auto penetrating = engine.field(type, "bStartPenetrating");
            if (!blocking || !penetrating || blocking->offset != offsets.flags || penetrating->offset != offsets.flags ||
                !exact_field(engine, type, "Time", "FloatProperty", offsets.time, 4) ||
                !exact_field(engine, type, "Distance", "FloatProperty", offsets.distance, 4) ||
                !exact_field(engine, type, "ImpactPoint", "StructProperty", offsets.point, 12) ||
                !exact_field(engine, type, "ImpactNormal", "StructProperty", offsets.normal, 12)) return {};
            const auto first = bool_field_mask(engine, *blocking);
            const auto second = bool_field_mask(engine, *penetrating);
            if (!first || !second || (*first & *second) ||
                (engine.hd() && (*first != 1 || *second != 2))) return {};
            result.blocking_mask = *first;
            result.penetration_mask = *second;
            result.hit_offset = field.offset;
        }
    }
    return matched == ((1u << parameters.size()) - 1) ? std::optional{result} : std::nullopt;
}

template<typename T, std::size_t N>
void pack(std::array<std::byte, N>& storage, std::size_t offset, const T& value)
{
    std::memcpy(storage.data() + offset, &value, sizeof(value));
}

template<typename T, std::size_t N>
T unpack(const std::array<std::byte, N>& storage, std::size_t offset)
{
    T value{};
    std::memcpy(&value, storage.data() + offset, sizeof(value));
    return value;
}

using Vector = std::array<float, 3>;
using TracePacket = std::array<std::byte, 272>;

WorldPoint point(Vector value)
{
    return {value[0], value[1], value[2]};
}

std::optional<Vector> vector(WorldPoint value)
{
    constexpr auto limit = std::numeric_limits<float>::max();
    if (!finite(value) || std::abs(value.x) > limit || std::abs(value.y) > limit ||
        std::abs(value.z) > limit) return {};
    return Vector{static_cast<float>(value.x), static_cast<float>(value.y), static_cast<float>(value.z)};
}

TerrainHit collision_hit(const TracePacket& parameters, const Binding& binding,
                         const HitLayout& offsets, double length)
{
    const auto hit = binding.hit_offset;
    const auto flags = unpack<std::uint8_t>(parameters, hit + offsets.flags);
    if (!(unpack<std::uint8_t>(parameters, binding.return_offset) & binding.return_mask)) {
        if (flags & (binding.blocking_mask | binding.penetration_mask)) return {};
        return {TerrainHitStatus::Clear};
    }
    if (!(flags & binding.blocking_mask)) return {};
    const auto time = unpack<float>(parameters, hit + offsets.time);
    if ((flags & binding.penetration_mask) || time == 0) return {TerrainHitStatus::Blocked};
    const auto impact = point(unpack<Vector>(parameters, hit + offsets.point));
    const auto normal = point(unpack<Vector>(parameters, hit + offsets.normal));
    const auto range = unpack<float>(parameters, hit + offsets.distance);
    if (!std::isfinite(time) || time < 0 || time > 1 || !finite(impact) || !finite(normal) ||
        !std::isfinite(range) || range < 0 || range > length + 1.0) return {};
    return {TerrainHitStatus::Hit, impact, normal, range};
}

class OriginalTerrain final : public TerrainSource {
public:
    explicit OriginalTerrain(Unreal421& engine)
        : engine_(engine), layout_(engine.hd() ? hd_layout : original_layout), visibility_(engine) {}

    std::optional<TerrainSample> sample(const ObjectRef& world, const ObjectRef& pawn) override
    {
        if (faulted_) return unavailable("native collision call interrupted");
        if (!build_checked_) build_checked_ = trace_build(engine_.base(), engine_.hd());
        if (!*build_checked_) return unavailable("native collision executable identity or code prefix mismatch");
        if (!engine_.live(pawn) || !engine_.live(world) || engine_.current_world() != world ||
            engine_.world_for(pawn) != world) return unavailable("live route world or player unavailable");
        if (!ready()) return unavailable("native collision reflection or hit layout mismatch");

        const auto capsule = property_object(engine_, pawn, "CapsuleComponent", layout_.capsule_member);
        const auto movement = property_object(engine_, pawn, "CharacterMovement", layout_.movement_member);
        if (!capsule || capsule != property_object(engine_, pawn, "RootComponent") ||
            !engine_.is_a(capsule, capsule_.owner) || !engine_.is_a(movement, movement_class_) ||
            engine_.world_for(capsule) != world || engine_.world_for(movement) != world)
            return unavailable("character capsule is not the movement root");

        const auto state = exact_field(engine_, movement_class_, "MovementMode", "ByteProperty", layout_.movement_mode, 1)
            ? read<std::uint8_t>(movement.address + layout_.movement_mode) : std::nullopt;
        if (!state || (*state != 1 && *state != 2 && *state != 5))
            return unavailable("current movement mode is unavailable for terrain routing");
        const auto colliding = getter<std::uint8_t>(enabled_, capsule);
        if (!colliding) return unavailable("capsule collision state unreadable");
        if (*colliding != 1 && *colliding != 3)
            return unavailable("capsule collision queries are disabled");

        const auto profile = getter<NameId>(profile_, capsule);
        const bool same_capture = world == world_ && pawn == pawn_ && capsule == capsule_owner_ &&
            profile && profile->index == profile_name_.index && profile->number == profile_name_.number;
        if (!profile || (!same_capture && !configured_profile(*profile)))
            return unavailable("live capsule collision profile is not configured");
        const auto radius = getter<float>(capsule_, capsule);
        const auto height = getter<float>(height_, capsule);
        const auto position = getter<Vector>(location_, pawn);
        const auto step = movement_float(movement, "MaxStepHeight", layout_.step_height);
        const auto normal = movement_float(movement, "WalkableFloorZ", layout_.floor_normal);
        const bool flying = *state == 5;
        const auto floor = flying ? std::optional<float>{0.0f} : floor_clearance(movement);
        if (!radius || !height || !position || !step || !normal || !floor)
            return unavailable("capsule dimensions, movement floor, or clearance unavailable");
        if (!same_capture) ++generation_;
        if (world != world_) area04_ = engine_.name_of(world) == "Area04_P";
        world_ = world;
        pawn_ = pawn;
        capsule_owner_ = capsule;
        profile_name_ = *profile;
        reason_ = {};
        return TerrainSample{point(*position), flying ? TerrainMovement::Flying : TerrainMovement::Ground,
                             *radius, *height, *step, *normal, *floor, generation_};
    }

    TerrainHit trace(TerrainProbe probe, const TerrainSample& snapshot,
                     WorldPoint start, WorldPoint end) override
    {
        if (faulted_ || !valid(snapshot) || snapshot.generation != generation_ ||
            !world_ || engine_.current_world() != world_ || !engine_.live(pawn_) ||
            !engine_.live(capsule_owner_) || !engine_.live(library_)) return {};
        const bool capsule = probe == TerrainProbe::Capsule;
        const auto& callable = capsule ? sweep_ : line_;
        if (!engine_.live(callable.function) || !callable.blocking_mask || !callable.return_mask ||
            !callable.ignore_self_mask) return {};
        const auto from = vector(start);
        const auto to = vector(end);
        if (!from || !to) return {};

        alignas(16) TracePacket parameters{};
        pack(parameters, 0, pawn_.address);
        pack(parameters, 8, *from);
        pack(parameters, 20, *to);
        if (capsule) {
            pack(parameters, 32, static_cast<float>(snapshot.radius));
            pack(parameters, 36, static_cast<float>(snapshot.half_height));
        }
        const unsigned shift = capsule ? 8 : 0;
        pack(parameters, 32 + shift, profile_name_);
        const auto ignore = callable.ignore_self_mask == 0xff ? std::uint8_t{1} : callable.ignore_self_mask;
        pack(parameters, callable.ignore_offset, ignore);
        if (!call(library_, callable.function, parameters.data())) return {};
        return collision_hit(parameters, callable, layout_.hit, distance(start, end));
    }

    std::optional<WorldPoint> walking_waypoint(const TerrainSample& sample, WorldPoint goal) override
    {
        // Both editions place the Survival Skills marker at Dino_AreaPoint.
        // The low ground north of the boulders is continuous with the route
        // on the eastern side. Every steering step still uses live collision.
        constexpr WorldPoint hunt_marker{60952, 81956, -12423.48};
        constexpr WorldPoint approach{56850, 87050, -12911.875};
        const auto p = sample.position;
        if (!area04_ || distance(goal, hunt_marker) > 1 || p.x < 50200 || p.x >= 56900 ||
            p.y < 85200 || p.y > 89700 || p.z < -13700 || p.z > -12200 ||
            ground_distance(p, approach) <= 100) return {};
        return approach;
    }

    std::optional<double> actor_radius(const ObjectRef& actor) override
    {
        if (engine_.world_for(actor) != world_) return {};
        const auto capsule = property_object(engine_, actor, "CapsuleComponent");
        if (!engine_.is_a(capsule, capsule_.owner) || engine_.world_for(capsule) != world_) return {};
        const auto radius = getter<float>(capsule_, capsule);
        if (!radius || !std::isfinite(*radius) || *radius <= 0 || *radius > dimension_limit) return {};
        return *radius;
    }

    bool interaction_visible(const ObjectRef& actor, WorldPoint from, WorldPoint to) override
    {
        const auto ray = visibility_.trace(actor, from, to, pawn_);
        return ray && !ray->blocking;
    }

    std::string_view reason() const override { return reason_; }

    std::optional<TerrainMotion> motion(const ObjectRef& pawn) override
    {
        if (faulted_ || !ready() || !engine_.live(pawn)) return {};
        const auto movement = property_object(engine_, pawn, "CharacterMovement", layout_.movement_member);
        if (!engine_.is_a(movement, movement_class_)) return {};
        const auto length = [&](std::string_view name) -> std::optional<double> {
            const auto field = engine_.field(movement_class_, name);
            if (!field || field->kind != "StructProperty" || field->size != 12 || field->dimension != 1) return {};
            const auto x = read<float>(movement.address + field->offset);
            const auto y = read<float>(movement.address + field->offset + 4);
            const auto z = read<float>(movement.address + field->offset + 8);
            if (!x || !y || !z || !std::isfinite(*x) || !std::isfinite(*y) || !std::isfinite(*z)) return {};
            return std::sqrt(double(*x) * *x + double(*y) * *y + double(*z) * *z);
        };
        const auto acceleration = length("Acceleration");
        const auto speed = length("Velocity");
        if (!acceleration || !speed) return {};
        return TerrainMotion{*acceleration, *speed};
    }

    void release() override
    {
        world_ = pawn_ = capsule_owner_ = {};
        profile_name_ = {};
    }

private:
    bool ready()
    {
        if (engine_.live(library_) && engine_.live(movement_class_) &&
            engine_.live(enabled_.owner) && engine_.live(capsule_.owner) &&
            engine_.live(sweep_.function) && engine_.live(line_.function) &&
            engine_.live(enabled_.function) && engine_.live(profile_.function) &&
            engine_.live(capsule_.function) && engine_.live(height_.function) &&
            engine_.live(location_.function)) return true;
        const auto sweep = bind_terrain_function(engine_, library_type, "CapsuleTraceSingleByProfile", capsule_parameters, &layout_);
        const auto line = bind_terrain_function(engine_, library_type, "LineTraceSingleByProfile", line_parameters, &layout_);
        const auto enabled = bind_terrain_function(engine_, primitive_type, "GetCollisionEnabled", enabled_parameters);
        const auto profile = bind_terrain_function(engine_, primitive_type, "GetCollisionProfileName", profile_parameters);
        const auto capsule = bind_terrain_function(engine_, capsule_type, "GetScaledCapsuleRadius", float_parameters);
        const auto height = bind_terrain_function(engine_, capsule_type, "GetScaledCapsuleHalfHeight", float_parameters);
        const auto location = bind_terrain_function(engine_, actor_type, "K2_GetActorLocation", location_parameters);
        const auto library = engine_.find("/Script/Engine.Default__KismetSystemLibrary");
        const auto movement = engine_.find(movement_type);
        if (!sweep || !line || !enabled || !profile || !capsule || !height || !location ||
            !engine_.is_a(library, sweep->owner) || !engine_.live(movement)) return false;
        sweep_ = *sweep;
        line_ = *line;
        enabled_ = *enabled;
        profile_ = *profile;
        capsule_ = *capsule;
        height_ = *height;
        location_ = *location;
        library_ = library;
        movement_class_ = movement;
        return true;
    }

    bool call(const ObjectRef& target, const ObjectRef& function, void* parameters)
    {
        if (faulted_) return false;
        faulted_ = true;
        if (!engine_.call(target, function, parameters)) return false;
        faulted_ = false;
        return true;
    }

    template<typename T>
    std::optional<T> getter(const Binding& binding, const ObjectRef& owner)
    {
        if (!engine_.is_a(owner, binding.owner)) return {};
        alignas(16) T value{};
        if (!call(owner, binding.function, &value)) return {};
        return value;
    }

    std::optional<TerrainSample> unavailable(std::string_view reason)
    {
        release();
        reason_ = reason;
        return {};
    }

    std::optional<float> movement_float(const ObjectRef& movement, std::string_view name, std::uint32_t offset)
    {
        if (!exact_field(engine_, movement_class_, name, "FloatProperty", offset, 4)) return {};
        return read<float>(movement.address + offset);
    }

    std::optional<float> floor_clearance(const ObjectRef& movement)
    {
        const auto field = engine_.field(movement_class_, "CurrentFloor");
        if (!field || field->kind != "StructProperty" || field->size != layout_.floor_size ||
            field->offset != layout_.floor || field->dimension != 1) return {};
        const auto type = engine_.capture(engine_.property_type(*field));
        if (engine_.name_of(type) != "FindFloorResult" ||
            !exact_field(engine_, type, "HitResult", "StructProperty", layout_.floor_hit, 0x88)) return {};
        const auto addr = movement.address + field->offset;
        const auto flags = read<std::uint8_t>(addr);
        if (!flags) return {};
        const auto flag = [&](std::string_view name) -> std::optional<bool> {
            const auto field = engine_.field(type, name);
            if (!field || field->offset != 0 || field->dimension != 1) return {};
            const auto mask = bool_field_mask(engine_, *field);
            return mask ? std::optional{static_cast<bool>(*flags & *mask)} : std::nullopt;
        };
        const auto line = flag("bLineTrace");
        if (flag("bBlockingHit") != true || flag("bWalkableFloor") != true || !line) return {};
        const auto name = *line ? "LineDist" : "FloorDist";
        const unsigned offset = *line ? 8 : 4;
        if (!exact_field(engine_, type, name, "FloatProperty", offset, 4)) return {};
        return read<float>(addr + offset);
    }

    bool configured_profile(NameId profile)
    {
        const auto name = engine_.name(profile);
        if (name.empty() || name == "None" || name == "Custom") return false;
        const auto config = engine_.find("/Script/Engine.Default__CollisionProfile");
        if (!engine_.live(config)) return false;
        const auto profiles = engine_.field(engine_.capture(config.type), "Profiles");
        if (!profiles || profiles->kind != "ArrayProperty" ||
            profiles->size != sizeof(UnrealArray) || profiles->dimension != 1) return false;
        const auto inner = engine_.inner_property(*profiles);
        if (!inner || inner->kind != "StructProperty" || inner->size != layout_.profile_stride || inner->dimension != 1)
            return false;
        const auto type = engine_.capture(engine_.property_type(*inner));
        if (engine_.name_of(type) != "CollisionResponseTemplate" ||
            !exact_field(engine_, type, "Name", "NameProperty", 0, sizeof(NameId))) return false;
        const auto array = read<UnrealArray>(config.address + profiles->offset);
        if (!array || !array->data || array->count <= 0 || array->count > 128 ||
            array->capacity < array->count) return false;
        for (std::int32_t i = 0; i < array->count; ++i) {
            const auto candidate = read<NameId>(array->data + std::uintptr_t(i) * inner->size);
            if (candidate && candidate->index == profile.index && candidate->number == profile.number) return true;
        }
        return false;
    }

    Unreal421& engine_;
    const CollisionLayout& layout_;
    NativeVisibilityRay visibility_;
    bool area04_{};
    std::optional<bool> build_checked_;
    bool faulted_{};
    std::string_view reason_;
    ObjectRef world_, pawn_, capsule_owner_, library_, movement_class_;
    NameId profile_name_{};
    std::uint64_t generation_{};
    Binding sweep_, line_, enabled_, profile_, capsule_, height_, location_;
};

struct CheckedOrb {
    OrbPlacement placement;
    OrbAdmission result;
};

struct CheckedLeg {
    OrbLegRequest request;
    OrbLegStatus status{};
    std::vector<WorldPoint> points;
};

class OrbWork {
public:
    explicit OrbWork(Unreal421& engine) : observation_(engine) {}

    void begin_trip(std::uint64_t world, std::uint64_t target, double length)
    {
        ledger_.begin_trip(world, target, length);
    }

    void discard_legs()
    {
        anchor_.reset();
        request_.reset();
        search_.reset();
        legs_.clear();
    }

    void discard_route()
    {
        discard_legs();
        ledger_.finish();
        baseline.clear();
        excursion.reset();
    }

    void reset_observation()
    {
        observation_.reset();
        allowed_.clear();
        candidates_.clear();
    }

    bool wants_work(WorldPoint position, WorldPoint goal) const
    {
        return excursion || (ledger_.remaining_cm() > 0 && distance(position, goal) > 2000);
    }

    void synchronize(const ObjectRef& world, const ObjectRef& pawn, const TerrainSample& sample,
                     GuidanceTime now, Collision& collision, bool admit_new)
    {
        candidates_.clear();
        const auto observed = observation_.observe(world, pawn, sample, now);
        unavailable = observed.unavailable;
        if (!unavailable.empty()) {
            allowed_.clear();
            return;
        }
        if (sample.movement == TerrainMovement::Ground && !observed.placements.empty() &&
            std::ranges::none_of(observed.placements, [](const auto& orb) { return orb.pickup_radius.has_value(); }))
            unavailable = "visible ground orb pickup radius additions are unverified";

        std::vector<CheckedOrb> retained;
        retained.reserve(observed.placements.size());
        bool attempted = false;
        for (const auto& orb : observed.placements) {
            const auto old = std::ranges::find(allowed_, orb.id,
                [](const CheckedOrb& record) -> const std::string& { return record.placement.id; });
            OrbAdmission result{OrbAdmissionStatus::Deferred};
            if (old != allowed_.end() && old->placement.pickup_radius == orb.pickup_radius &&
                old->placement.generation == orb.generation && old->placement.world == orb.world &&
                same(old->placement.point, orb.point)) {
                result = old->result;
            } else if (admit_new && !attempted) {
                attempted = true;
                result = collision.pickup(orb, sample, world.generation);
            }
            if (result.status == OrbAdmissionStatus::Deferred) continue;
            if (result.status == OrbAdmissionStatus::Verified)
                candidates_.push_back({orb.id, result.point, orb.world, orb.generation, true, true, true});
            retained.push_back({orb, result});
        }
        allowed_ = std::move(retained);
    }

    bool still_visible(std::uint64_t generation) const
    {
        return ledger_.still_visible(candidates_, generation);
    }

    bool choose(const TerrainSample& sample, WorldPoint goal, std::span<const WorldPoint> forward,
                Collision& collision)
    {
        if (excursion || forward.empty() || candidates_.empty()) return false;
        if (!anchor_ || !same(*anchor_, forward.front(), grid_epsilon)) {
            discard_legs();
            collision.clear_detour();
            anchor_ = forward.front();
        }
        if (request_ && std::ranges::none_of(candidates_, [&](const auto& orb) {
                return same(orb.point, request_->origin, grid_epsilon) ||
                       same(orb.point, request_->destination, grid_epsilon);
            })) {
            request_.reset();
            search_.reset();
            collision.clear_detour();
        }
        if (search_) {
            std::vector<WorldPoint> resolved;
            const auto state = search_->step(collision, sample, resolved, EdgeLane::Detour);
            if (state == SearchStatus::Pending) return false;
            const auto result = state == SearchStatus::Complete ? OrbLegStatus::Complete : OrbLegStatus::Unavailable;
            store({*request_, result, std::move(resolved)});
            request_.reset();
            search_.reset();
        }
        std::vector<WorldPoint> current{sample.position};
        current.insert(current.end(), forward.begin(), forward.end());
        auto plan = ledger_.choose(sample.position, goal, current, candidates_, sample.generation,
            [this](const OrbLegRequest& request) {
                const auto record = std::ranges::find_if(legs_, [&](const auto& candidate) {
                    return same(candidate.request.origin, request.origin, grid_epsilon) &&
                           same(candidate.request.destination, request.destination, grid_epsilon);
                });
                return record == legs_.end()
                    ? OrbLegResult{} : OrbLegResult{record->status, record->points};
            });
        if (plan.excursion) {
            if (ledger_.commit(*plan.excursion)) {
                baseline = std::move(current);
                excursion = std::move(plan.excursion);
                return true;
            }
            ledger_.finish();
        } else if (plan.missing) {
            const auto edge = *plan.missing;
            if (same(edge.origin, edge.destination, grid_epsilon)) {
                store({edge, OrbLegStatus::Complete, {edge.origin}});
            } else {
                request_ = edge;
                search_.emplace(edge.origin, edge.destination, sample.movement);
            }
        }
        return false;
    }

    std::optional<OrbExcursion> excursion;
    std::vector<WorldPoint> baseline;
    std::string_view unavailable;

private:
    void store(CheckedLeg leg)
    {
        constexpr std::size_t max_cached_legs = 256;
        if (legs_.size() == max_cached_legs) legs_.erase(legs_.begin());
        legs_.push_back(std::move(leg));
    }

    OrbObservation observation_;
    OrbDetours ledger_;
    std::vector<CheckedOrb> allowed_;
    std::vector<OrbCandidate> candidates_;
    std::optional<WorldPoint> anchor_;
    std::optional<OrbLegRequest> request_;
    std::optional<Search> search_;
    std::vector<CheckedLeg> legs_;
};

}

struct TerrainRoute::Impl {
    Impl(TerrainSource& value, unsigned limit) : source(value), collision(value, limit) {}
    explicit Impl(Unreal421& engine)
        : owned_source(std::make_unique<OriginalTerrain>(engine)), source(*owned_source),
          collision(source, live_max_traces, true), orbs(std::make_unique<OrbWork>(engine)) {}

    std::optional<GuidanceTime> stuck_since;

    void clear_route()
    {
        checked_stop.reset();
        reached_stop.reset();
        collision.clear();
        frontier.reset();
        search.reset();
        retry_at.reset();
        path.clear();
        next = 0;
        bypass = surveyed_path = false;
        if (orbs) orbs->discard_route();
    }

    void reset()
    {
        clear_route();
        if (orbs) orbs->reset_observation();
        if (engaged) source.release();
        engaged = false;
        snapshot.reset();
        goal.reset();
        stops.reset();
        survey_rejected_at.reset();
        leaving = false;
        left_building.reset();
        exit_failed_at.reset();
        unsampled_since.reset();
        world = pawn = {};
        target = 0;
        status = TerrainStatus::Direct;
    }

    TerrainResult outcome(TerrainStatus result, std::string_view reason = {},
                          std::optional<WorldPoint> waypoint = {}, bool around = false,
                          OrbRouteEvent event = OrbRouteEvent::None, bool goal_leg_clear = false,
                          bool at_interaction_stop = false)
    {
        status = result;
        if (waypoint) last_waypoint = *waypoint;
        return {result, waypoint, collision.used(), around, reason, event,
                orbs ? orbs->unavailable : std::string_view{},
                snapshot ? std::optional(snapshot->movement) : std::nullopt, goal_leg_clear, at_interaction_stop,
                false, leaving && result == TerrainStatus::Route};
    }

    // Whether the player must get out of a building before heading for the goal: a roof overhead and
    // none over the goal. None while the trace budget is spent.
    std::optional<bool> must_leave(const TerrainSample& sample, WorldPoint destination)
    {
        if (sample.movement != TerrainMovement::Ground) return false;
        if (exit_failed_at && distance(sample.position, *exit_failed_at) <= exit_retry_movement) return false;
        const auto here = collision.roofed(sample, sample.position);
        if (!here || !*here) return here;
        if (ground_distance(sample.position, destination) > indoor_goal_range) return true;
        const auto there = collision.roofed(sample, destination);
        if (!there) return {};
        return !*there;
    }

    // Just out of a building: its inside is not on the way.
    bool staying_out(WorldPoint position) const
    {
        return !leaving && left_building && distance(position, *left_building) <= exit_memory_radius;
    }

    void look_for_exit(const TerrainSample& sample, WorldPoint destination)
    {
        leaving = true;
        frontier.reset();
        checked_stop.reset();
        search.emplace(sample.position, destination, sample.movement, std::optional<InteractionStops>{}, false,
                       false, std::clamp(sample.radius, exit_min_step, exit_max_step));
    }

    // Pushing (acceleration from input) while the character stays put. Speed, not position: a
    // player sliding along a wall is moving and is not stuck.
    bool stuck(const TerrainRequest& request)
    {
        const auto motion = request.enabled && request.pawn ? source.motion(request.pawn) : std::nullopt;
        if (!motion || motion->acceleration < stuck_min_acceleration || motion->speed > stuck_max_speed) {
            stuck_since.reset();
            return false;
        }
        if (!stuck_since) stuck_since = request.now;
        return request.now - *stuck_since >= stuck_after;
    }

    TerrainResult update(const TerrainRequest& request)
    {
        collision.begin();
        if (orbs) orbs->unavailable = {};
        auto* orb_work = request.orb_detours ? orbs.get() : nullptr;
        if (!request.enabled || !request.world || !request.pawn || !request.target ||
            !request.goal || !finite(*request.goal)) {
            reset();
            return outcome(TerrainStatus::Direct);
        }
        if (world != request.world || pawn != request.pawn) {
            reset();
            world = request.world;
            pawn = request.pawn;
        }
        engaged = true;
        auto state = source.sample(world, pawn);
        if (!state || !valid(*state)) {
            if (!unsampled_since) unsampled_since = request.now;
            if (status == TerrainStatus::Route && !path.empty() && target == request.target &&
                snapshot && snapshot->movement == TerrainMovement::Ground &&
                request.now - *unsampled_since < airborne_grace)
                return outcome(TerrainStatus::Route, {}, last_waypoint);
            clear_route();
            snapshot.reset();
            const auto reason = source.reason();
            if (orb_work) {
                orb_work->reset_observation();
                orb_work->unavailable = reason.empty() ? "collision sample required for orb admission" : reason;
            }
            return outcome(TerrainStatus::Fallback,
                reason.empty() ? "unsupported movement or capsule state" : reason);
        }
        unsampled_since.reset();
        auto destination = request.ground_approach && state->movement == TerrainMovement::Flying ?
            collision.flying_approach(*state, *request.goal) : *request.goal;
        const auto walking_waypoint = state->movement == TerrainMovement::Ground && !request.interaction_actor ?
            source.walking_waypoint(*state, destination) : std::nullopt;
        if (walking_waypoint) destination = *walking_waypoint;
        const bool geometry_changed = !snapshot || !same_geometry(*snapshot, *state);
        if (request.interaction_actor && state->movement == TerrainMovement::Ground) {
            if (geometry_changed || target != request.target || !stops ||
                stops->actor != request.interaction_actor ||
                distance(stops->center, *request.goal) > interaction_motion) {
                stops = interaction_stops(source, *state, request);
                clear_route();
            }
            destination = stops->points.front();
        } else if (stops) {
            clear_route();
            stops.reset();
        }
        if (geometry_changed || target != request.target || !goal || !same(*goal, destination)) {
            clear_route();
            survey_rejected_at.reset();
        }
        if (geometry_changed && orb_work) orb_work->reset_observation();
        if (snapshot && same_geometry(*snapshot, *state) && state->movement == TerrainMovement::Ground)
            state->floor_clearance = snapshot->floor_clearance;
        snapshot = state;
        target = request.target;
        goal = destination;
        const auto position = state->position;
        if (survey_rejected_at && distance(position, *survey_rejected_at) > survey_rejection_radius)
            survey_rejected_at.reset();
        const auto at_stop = [&](WorldPoint point) {
            return stops && std::ranges::any_of(stops->candidates(), [&](WorldPoint candidate) {
                return at_goal(*state, point, candidate);
            });
        };
        const auto at_reached_stop = [&](WorldPoint point) {
            return distance(position, point) <= interaction_stop_tolerance;
        };
        // A failed check is retried after 1.2 s, or sooner once the player has really moved: retrying
        // every 40 cm made rough ground alternate "checking route" / "could not check" (2026-12-05).
        if (retry_at && request.now < *retry_at &&
            distance(position, retry_origin) < std::max(state->radius, retry_distance))
            return outcome(TerrainStatus::Fallback, retry_reason);
        const auto retry = [&](std::string_view reason, bool exhausted = false) {
            clear_route();
            retry_at = exhausted ? GuidanceTime::max() : request.now + std::chrono::milliseconds(1200);
            retry_origin = position;
            retry_distance = exhausted ? exhausted_retry_movement : retry_movement;
            retry_reason = reason;
            return outcome(TerrainStatus::Fallback, reason);
        };
        if (reached_stop && at_reached_stop(*reached_stop)) {
            if (collision.interaction_visible(*stops, position) == true)
                return outcome(TerrainStatus::Advance, {}, {}, false, OrbRouteEvent::None, true, true);
            clear_route();
        }
        if (orb_work) orb_work->begin_trip(world.generation, target, distance(position, *goal));
        if ((search && distance(search->origin(), position) > search_radius) ||
            (frontier && distance(frontier->start, position) > search_radius)) clear_route();

        if (orb_work && orb_work->excursion) {
            orb_work->synchronize(world, pawn, *state, request.now, collision, false);
            if (!orb_work->still_visible(state->generation)) {
                clear_route();
                return outcome(TerrainStatus::Planning, {}, {}, false, OrbRouteEvent::Rejoin);
            }
        }

        bool fresh = false;
        if (leaving && !search && path.empty()) {
            const auto inside = must_leave(*state, *request.goal);
            if (!inside) return outcome(TerrainStatus::Planning);
            if (*inside) {
                look_for_exit(*state, *goal);
            } else {
                leaving = false;
                left_building = position;
            }
        }
        if (!search && path.empty()) {
            if (!frontier) frontier = forward_edge(*state, *goal);
            if (!frontier) {
                if (stops && at_stop(position) && collision.interaction_visible(*stops, position) == true) {
                    reached_stop = position;
                    return outcome(TerrainStatus::Advance, {}, {}, false, OrbRouteEvent::None, true, true);
                }
                if (!stops && at_goal(*state, position, *goal))
                    return outcome(TerrainStatus::Advance, {}, {}, false, OrbRouteEvent::None, !walking_waypoint);
                if (!stops) return retry("destination lacks a local forward edge");
            }
            auto result = frontier ? (checked_stop ? *checked_stop :
                                       collision.edge(*state, frontier->start, frontier->end)) : Edge{};
            if (result.status == EdgeStatus::Pending) return outcome(TerrainStatus::Planning);
            if (result.status == EdgeStatus::Clear && at_stop(result.point)) {
                const auto visible = collision.interaction_visible(*stops, result.point);
                if (!visible) {
                    checked_stop = result;
                    return outcome(TerrainStatus::Planning);
                }
                checked_stop.reset();
                if (!*visible) result.status = EdgeStatus::Blocked;
            }
            const bool keep_out = staying_out(position);
            if (result.status == EdgeStatus::Clear && keep_out) {
                const auto roofed = collision.roofed(*state, result.point);
                if (!roofed) return outcome(TerrainStatus::Planning);
                if (*roofed) result.status = EdgeStatus::Blocked;
            }
            if (result.status == EdgeStatus::Clear) {
                path = {frontier->start, result.point};
                next = 1;
                fresh = identical(frontier->start, position);
            } else {
                const auto inside = keep_out ? std::optional(false) : must_leave(*state, *request.goal);
                if (!inside) return outcome(TerrainStatus::Planning);
                if (*inside) {
                    look_for_exit(*state, *goal);
                    return outcome(TerrainStatus::Planning, "under a roof, looking for the way out");
                }
                const bool survey = state->movement == TerrainMovement::Ground && !survey_rejected_at && !keep_out &&
                    ground_distance(position, *goal) >= walking_prefix_progress;
                search.emplace(position, *goal, state->movement, stops, survey, keep_out);
            }
            frontier.reset();
        }

        if (search) {
            const auto reply = search->step(collision, *state, path);
            if (reply == SearchStatus::Pending) return outcome(TerrainStatus::Planning);
            surveyed_path = search->surveying();
            const bool exiting = search->leaving();
            search.reset();
            if (exiting && (reply != SearchStatus::Complete || path.size() < 2)) {
                leaving = false;
                exit_failed_at = position;
                clear_route();
                return outcome(TerrainStatus::Planning, "no way out of the building found");
            }
            if (reply == SearchStatus::Unavailable || path.size() < 2) {
                if (!surveyed_path) return retry("local route unavailable", reply == SearchStatus::Unavailable);
                survey_rejected_at = position;
                clear_route();
                search.emplace(position, *goal, state->movement, stops);
                return outcome(TerrainStatus::Planning);
            }
            next = 1;
            bypass = true;
        }
        while (next < path.size()) {
            const bool terminal = at_stop(path[next]);
            const auto radius = terminal ? interaction_stop_tolerance : state->radius;
            const bool passed = !terminal && state->movement == TerrainMovement::Ground &&
                next > 0 && passed_ground_waypoint(*state, path[next - 1], path[next]);
            if (distance(position, path[next]) > radius && !passed) break;
            ++next;
        }
        OrbRouteEvent event = OrbRouteEvent::None;
        if (next >= path.size() && orb_work && orb_work->excursion) {
            path = std::move(orb_work->baseline);
            next = orb_work->excursion->rejoin + 1;
            orb_work->discard_route();
            collision.clear_detour();
            event = OrbRouteEvent::Rejoin;
        }
        if (next >= path.size()) {
            const bool landed_at_stop = !path.empty() && at_stop(path.back()) &&
                at_reached_stop(path.back()) && collision.interaction_visible(*stops, position) == true;
            if (landed_at_stop) {
                reached_stop = path.back();
                return outcome(TerrainStatus::Advance, {}, {}, false, event, true, true);
            }
            bool goal_leg_clear = at_goal(*state, position, *goal);
            if (!goal_leg_clear && !path.empty() && at_goal(*state, path.back(), *goal)) {
                const auto proof = collision.edge(*state, position, path.back());
                if (proof.status == EdgeStatus::Pending) return outcome(TerrainStatus::Planning, {}, {}, false, event);
                goal_leg_clear = proof.status == EdgeStatus::Clear && at_goal(*state, proof.point, *goal);
            }
            clear_route();
            return outcome(TerrainStatus::Advance, {}, {}, false, event, goal_leg_clear && !walking_waypoint);
        }
        auto point = path[next];
        if (surveyed_path) {
            const auto leg = forward_edge(*state, point);
            if (!leg) {
                survey_rejected_at = position;
                clear_route();
                return outcome(TerrainStatus::Planning);
            }
            point = leg->end;
        }
        // A player who strays past the edge horizon from the next leg (overshot it, flew past it)
        // is off the route, not facing a wall: plan again from here instead of falling back to a
        // straight line at the target for the retry window.
        const auto horizon = state->movement == TerrainMovement::Flying ? flight_edge_limit : edge_limit;
        if (!fresh && !surveyed_path && distance(position, point) > horizon) {
            clear_route();
            if (!leaving) search.emplace(position, *goal, state->movement, stops, false, staying_out(position));
            return outcome(TerrainStatus::Planning, "left the route", {}, false, event);
        }
        const auto edge = fresh ? Edge{EdgeStatus::Clear, point} : collision.edge(*state, position, point);
        if (edge.status == EdgeStatus::Pending) return outcome(TerrainStatus::Planning, {}, {}, false, event);
        if (edge.status != EdgeStatus::Clear) {
            if (surveyed_path) {
                survey_rejected_at = position;
                clear_route();
                search.emplace(position, *goal, state->movement, stops);
                return outcome(TerrainStatus::Planning, "surveyed leg failed live checks");
            }
            clear_route();
            return outcome(TerrainStatus::Fallback, edge.reason.empty() ? "next route leg changed" : edge.reason,
                           {}, false, event);
        }
        if (!surveyed_path && !same(edge.point, point, floor_hit_tolerance)) {
            clear_route();
            return outcome(TerrainStatus::Planning, "route floor changed", {}, false, event);
        }
        point = edge.point;
        // The way out is a staircase of short steps: aim as far along it as the floor is clear.
        if (leaving && next + 1 < path.size()) {
            const auto ahead = std::min(next + 3, path.size() - 1);
            if (distance(position, path[ahead]) <= edge_limit) {
                const auto skip = collision.edge(*state, position, path[ahead], EdgeLane::Detour);
                if (skip.status == EdgeStatus::Clear && same(skip.point, path[ahead], floor_hit_tolerance)) {
                    next = ahead;
                    point = skip.point;
                }
            }
        }
        if (orb_work && !leaving && !surveyed_path && !orb_work->excursion && event == OrbRouteEvent::None &&
            orb_work->wants_work(position, *goal)) {
            orb_work->synchronize(world, pawn, *state, request.now, collision, true);
            if (orb_work->choose(*state, *goal, std::span<const WorldPoint>(path).subspan(next), collision)) {
                path = orb_work->excursion->points;
                next = 1;
                return outcome(TerrainStatus::Planning, {}, {}, false, OrbRouteEvent::Detour);
            }
        }
        const bool on_detour = orb_work && orb_work->excursion;
        return outcome(TerrainStatus::Route, {}, point,
                       bypass && status != TerrainStatus::Route && !on_detour &&
                           going_around(position, point, *goal), event,
                       !on_detour && !walking_waypoint && at_goal(*state, point, *goal));
    }

    std::unique_ptr<TerrainSource> owned_source;
    TerrainSource& source;
    Collision collision;
    ObjectRef world, pawn;
    std::uint64_t target{};
    bool engaged{};
    TerrainStatus status{TerrainStatus::Direct};
    std::optional<TerrainSample> snapshot;
    std::optional<WorldPoint> goal;
    std::optional<InteractionStops> stops;
    std::optional<Edge> checked_stop;
    std::optional<WorldPoint> reached_stop;
    std::optional<Segment> frontier;
    std::optional<Search> search;
    std::optional<WorldPoint> survey_rejected_at;
    // Getting out of a building, the place it was left, and the place no way out was found from.
    bool leaving{};
    std::optional<WorldPoint> left_building, exit_failed_at;
    std::optional<GuidanceTime> unsampled_since;
    WorldPoint last_waypoint;
    std::optional<GuidanceTime> retry_at;
    WorldPoint retry_origin;
    double retry_distance{retry_movement};
    std::string_view retry_reason;
    std::vector<WorldPoint> path;
    std::size_t next{};
    bool bypass{}, surveyed_path{};
    std::unique_ptr<OrbWork> orbs;
};

TerrainRoute::TerrainRoute(TerrainSource& source, unsigned query_budget)
    : impl_(std::make_unique<Impl>(source, query_budget)) {}

TerrainRoute::TerrainRoute(Unreal421& engine)
    : impl_(std::make_unique<Impl>(engine)) {}

TerrainRoute::~TerrainRoute() = default;

TerrainResult TerrainRoute::update(const TerrainRequest& request)
{
    auto result = impl_->update(request);
    result.stuck = impl_->stuck(request);
    return result;
}

void TerrainRoute::reset()
{
    impl_->reset();
}

}
