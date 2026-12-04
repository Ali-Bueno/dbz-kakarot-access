#include "orb_detours.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string_view>
#include <utility>

namespace kakarot::native {
namespace {

constexpr double trip_fraction = 0.10;
constexpr double trip_cap_cm = 5000;
constexpr double excursion_cap_cm = 1500;
constexpr double destination_cutoff_cm = 2000;
constexpr std::size_t candidate_limit = 128;
// r10 compares lengths and squared lengths in meters.
constexpr double epsilon = 0.0001;
constexpr double min_segment_cm = 0.1;
constexpr double parameter_epsilon = 0.000001;
constexpr double ratio_epsilon = 0.00000001;

WorldPoint delta(WorldPoint from, WorldPoint to) noexcept
{
    return {to.x - from.x, to.y - from.y, to.z - from.z};
}

double dot(WorldPoint a, WorldPoint b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

bool same_point(WorldPoint a, WorldPoint b) noexcept
{
    return distance(a, b) <= epsilon;
}

double projection(WorldPoint value, WorldPoint origin, WorldPoint direction, double length)
{
    const WorldPoint unit{direction.x / length, direction.y / length, direction.z / length};
    return dot(delta(origin, value), unit) / length;
}

WorldPoint along(WorldPoint origin, WorldPoint direction, double t) noexcept
{
    return {origin.x + direction.x * t, origin.y + direction.y * t, origin.z + direction.z * t};
}

std::optional<std::size_t> forward_rejoin(WorldPoint point, std::span<const WorldPoint> baseline,
                                          std::span<const double> cumulative)
{
    double closest = std::numeric_limits<double>::infinity();
    double progress = 0;
    for (std::size_t i = 1; i < baseline.size(); ++i) {
        const auto start = baseline[i - 1];
        const auto direction = delta(start, baseline[i]);
        const auto length = distance(start, baseline[i]);
        const double t = length > min_segment_cm
            ? std::clamp(projection(point, start, direction, length), 0.0, 1.0)
            : 0.0;
        const double gap = distance(point, along(start, direction, t));
        const double position = cumulative[i - 1] + length * t;
        if (gap < closest - epsilon || (std::abs(gap - closest) <= epsilon && position > progress)) {
            closest = gap;
            progress = position;
        }
    }
    if (!std::isfinite(closest)) return {};
    for (std::size_t i = 1; i < cumulative.size(); ++i) {
        if (cumulative[i] + epsilon >= progress) return i;
    }
    return cumulative.size() - 1;
}

bool point_on_path(WorldPoint point, std::span<const WorldPoint> path)
{
    for (std::size_t i = 1; i < path.size(); ++i) {
        const auto start = path[i - 1];
        const auto length = distance(start, path[i]);
        if (length <= min_segment_cm) {
            if (same_point(point, start)) return true;
            continue;
        }
        const auto direction = delta(start, path[i]);
        const auto t = projection(point, start, direction, length);
        if (t >= -parameter_epsilon && t <= 1 + parameter_epsilon &&
            same_point(point, along(start, direction, t))) return true;
    }
    return path.size() == 1 && same_point(point, path.front());
}

bool eligible(const OrbCandidate& orb, std::uint64_t world, std::uint64_t generation)
{
    return orb.world == world && orb.generation == generation && !orb.id.empty() &&
           orb.visible && orb.available && orb.ordinary && finite(orb.point);
}

std::optional<double> complete_length(const OrbLegResult& leg, const OrbLegRequest& request)
{
    const auto points = leg.points;
    if (leg.status != OrbLegStatus::Complete || points.empty() ||
        !same_point(points.front(), request.origin) || !same_point(points.back(), request.destination) ||
        !std::ranges::all_of(points, finite)) return {};

    double total = 0;
    for (std::size_t i = 1; i < points.size(); ++i) total += distance(points[i - 1], points[i]);
    if (!std::isfinite(total)) return {};
    return total;
}

bool preferable(const OrbExcursion& candidate, double travel, const OrbExcursion& best, double best_travel)
{
    const bool zero = candidate.extra_cm <= epsilon;
    const bool best_zero = best.extra_cm <= epsilon;
    if (zero != best_zero) return zero;
    if (!zero) {
        const double ratio = static_cast<double>(candidate.orb_ids.size()) / candidate.extra_cm;
        const double best_ratio = static_cast<double>(best.orb_ids.size()) / best.extra_cm;
        if (std::abs(ratio - best_ratio) > ratio_epsilon) return ratio > best_ratio;
    } else if (candidate.orb_ids.size() != best.orb_ids.size()) {
        return candidate.orb_ids.size() > best.orb_ids.size();
    }
    if (std::abs(travel - best_travel) > epsilon) return travel < best_travel;
    return candidate.id < best.id;
}

}

void OrbDetours::begin_trip(std::uint64_t world, std::uint64_t target, double initial_length_cm)
{
    if (world && target && world == world_ && target == target_) return;
    reset();
    if (!world || !target) return;
    world_ = world;
    target_ = target;
    if (std::isfinite(initial_length_cm) && initial_length_cm > 0) {
        budget_cm_ = std::min(initial_length_cm * trip_fraction, trip_cap_cm);
    }
}

void OrbDetours::reset() noexcept
{
    finish();
    done_.clear();
    world_ = target_ = 0;
    budget_cm_ = spent_cm_ = 0;
}

double OrbDetours::remaining_cm() const noexcept
{
    return std::max(0.0, budget_cm_ - spent_cm_);
}

OrbPlan OrbDetours::choose(WorldPoint origin, WorldPoint goal, std::span<const WorldPoint> baseline,
                           std::span<const OrbCandidate> candidates, std::uint64_t generation,
                           const Lookup& lookup)
{
    const auto allowance = remaining_cm();
    if (active_ || allowance <= 0 || !generation || !lookup || baseline.size() < 2 ||
        !finite(origin) || !finite(goal) || !same_point(baseline.front(), origin) ||
        distance(origin, goal) <= destination_cutoff_cm ||
        !std::ranges::all_of(baseline, finite)) return {};

    std::vector<double> cumulative(baseline.size());
    for (std::size_t i = 1; i < baseline.size(); ++i) {
        cumulative[i] = cumulative[i - 1] + distance(baseline[i - 1], baseline[i]);
    }
    if (!std::isfinite(cumulative.back())) return {};

    const auto forward = delta(origin, goal);
    std::vector<const OrbCandidate*> current;
    std::unordered_set<std::string_view> seen;
    for (const auto& orb : candidates.first(std::min(candidates.size(), candidate_limit))) {
        if (!eligible(orb, world_, generation) || done_.contains(orb.id)) continue;
        const double ahead = dot(delta(origin, orb.point), forward);
        if (std::isfinite(ahead) && ahead > 0 && seen.insert(orb.id).second) current.push_back(&orb);
    }

    OrbPlan plan;
    const double prefix = distance(origin, baseline[1]);
    double best_travel = 0;
    WorldPoint best_point;
    for (const auto* orb : current) {
        const auto rejoin = forward_rejoin(orb->point, baseline, cumulative);
        if (!rejoin) continue;
        const OrbLegRequest outbound{baseline[1], orb->point};
        const auto first = lookup(outbound);
        if (first.status == OrbLegStatus::Missing && !plan.missing) plan.missing = outbound;
        const auto first_length = complete_length(first, outbound);
        if (!first_length) continue;

        // Copy before the lookup can recycle the cache's stored points.
        std::vector<WorldPoint> path{origin};
        path.insert(path.end(), first.points.begin(), first.points.end());
        const OrbLegRequest inbound{orb->point, baseline[*rejoin]};
        const auto second = lookup(inbound);
        if (second.status == OrbLegStatus::Missing && !plan.missing) plan.missing = inbound;
        const auto second_length = complete_length(second, inbound);
        if (!second_length) continue;

        const double travel = prefix + *first_length + *second_length;
        if (!std::isfinite(travel)) continue;
        const double extra = std::max(0.0, travel - cumulative[*rejoin]);
        if (extra > excursion_cap_cm + epsilon || extra > allowance + epsilon) continue;
        path.insert(path.end(), second.points.begin() + 1, second.points.end());

        OrbExcursion option{orb->id, {}, std::move(path), *rejoin, extra, generation};
        for (const auto* available : current) {
            if (point_on_path(available->point, option.points)) option.orb_ids.push_back(available->id);
        }
        std::ranges::sort(option.orb_ids);
        if (!plan.excursion || preferable(option, travel, *plan.excursion, best_travel)) {
            best_travel = travel;
            best_point = orb->point;
            plan.excursion = std::move(option);
        }
    }
    if (plan.excursion) {
        auto& excursion = *plan.excursion;
        excursion.selection = ++selection_;
        active_ = Active{excursion.id, best_point, excursion.extra_cm, generation, excursion.selection};
        plan.missing.reset();
    }
    return plan;
}

bool OrbDetours::commit(const OrbExcursion& excursion)
{
    if (!active_ || excursion.selection != active_->selection || excursion.id != active_->id ||
        excursion.generation != active_->generation || excursion.extra_cm != active_->extra_cm) return false;
    if (active_->committed) return true;
    if (active_->extra_cm > remaining_cm() + epsilon) return false;
    done_.insert(active_->id);
    spent_cm_ += active_->extra_cm;
    active_->committed = true;
    return true;
}

bool OrbDetours::still_visible(std::span<const OrbCandidate> candidates, std::uint64_t generation) const
{
    if (!active_ || active_->generation != generation) return false;
    for (const auto& orb : candidates.first(std::min(candidates.size(), candidate_limit))) {
        if (eligible(orb, world_, generation) && active_->id == orb.id) {
            return same_point(orb.point, active_->point);
        }
    }
    return false;
}

void OrbDetours::finish() noexcept
{
    active_.reset();
}

}
