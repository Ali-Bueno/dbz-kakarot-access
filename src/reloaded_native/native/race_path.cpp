#include "race.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace kakarot::native {
namespace {

constexpr double checkpoint_tolerance = 1500.0;
constexpr double lookahead = 1500.0;
constexpr double reacquire_distance = 4000.0;
constexpr double launch_radius = 600.0;
constexpr double launch_notice_range = 4000.0;
constexpr double launched_height = 800.0;
constexpr double ledge_radius = 600.0;
constexpr double boost_radius = 1200.0;
constexpr double recover_distance = 3500.0;
constexpr double degrees = 180.0 / 3.14159265358979323846;
constexpr std::size_t window = 8;

// Coordinates and flags from the existing in-race Area03 terrain survey.
constexpr RacePathPoint leg_1[] = {
    {{-164000, 135600, 8362}},
    {{-167200, 140600, 2160}},
    {{-167400, 142200, 2025}},
    {{-168200, 143200, 1876}},
    {{-168400, 148800, 1856}},
    {{-171200, 151600, 1753}},
};

constexpr RacePathPoint leg_2[] = {
    {{-171200, 151600, 1753}},
    {{-176400, 151600, 1805}},
    {{-177600, 151000, 1929}},
    {{-183400, 150800, 2681}},
    {{-184400, 151800, 3055}},
    {{-185000, 154000, 3615}},
    {{-185800, 154800, 4032}, RacePointFlag::Launch},
    {{-187400, 156800, 8700}},
};

constexpr RacePathPoint leg_3[] = {
    {{-187100, 157200, 8700}},
    {{-186800, 159000, 8200}},
    {{-186600, 160000, 8400}},
    {{-186400, 160800, 8700}, RacePointFlag::Ledge},
    {{-185800, 161800, 9000}},
    {{-185600, 163000, 9200}},
    {{-185500, 164400, 9400}},
    {{-185500, 165600, 10000}},
    {{-185200, 166600, 10500}},
    {{-184800, 167600, 10600}},
    {{-184600, 168100, 10400}, RacePointFlag::Ledge},
    {{-184600, 169400, 11200}},
    {{-184600, 171000, 12300}},
    {{-184200, 173000, 12700}},
    {{-183800, 175000, 12500}},
    {{-183700, 177000, 12400}},
    {{-183700, 179000, 12100}},
    {{-183800, 181000, 12000}},
    {{-184000, 183000, 12100}},
    {{-184600, 184800, 11500}},
    {{-185100, 185800, 10500}},
    {{-185600, 187000, 10500}},
    {{-185600, 188400, 10400}},
    {{-185300, 189200, 10700}},
    {{-184800, 189800, 10800}},
    {{-184300, 190800, 10600}},
    {{-183600, 192000, 10800}},
    {{-182600, 194000, 10800}},
};

constexpr RacePathPoint leg_4[] = {
    {{-182600, 194000, 10904}},
    {{-184400, 196000, 10780}},
    {{-184400, 198200, 10898}},
    {{-186800, 200600, 10843}},
    {{-186800, 205400, 10443}},
    {{-187200, 205800, 10352}},
    {{-187200, 206600, 10413}},
    {{-187600, 207000, 10392}},
    {{-187600, 208400, 10140}},
    {{-187800, 208600, 10046}},
    {{-189000, 208600, 9897}},
    {{-190200, 209800, 9718}},
    {{-190000, 214400, 10056}},
    {{-188600, 215800, 10179}},
    {{-188200, 215800, 10194}},
    {{-186800, 216600, 10202}},
    {{-186200, 217200, 10205}},
    {{-186200, 218200, 9965}, RacePointFlag::Ledge},
    {{-186200, 220200, 5490}},
    {{-188200, 222200, 5549}},
    {{-188200, 222600, 5516}},
    {{-191400, 225800, 5536}},
    {{-191400, 229000, 5470}},
    {{-191600, 229400, 5442}},
    {{-202400, 240200, 7130}},
    {{-204200, 240200, 8044}},
    {{-204600, 240000, 8122}},
    {{-207600, 237000, 8091}},
    {{-208600, 235000, 8140}},
    {{-208600, 234600, 8347}},
    {{-209800, 233200, 8458}},
    {{-209800, 232400, 8488}},
    {{-210200, 232000, 8480}},
    {{-210200, 231200, 8475}},
    {{-211600, 228400, 8448}},
};

constexpr RacePathPoint leg_5[] = {
    {{-211600, 228200, 8450}},
    {{-214200, 226200, 8292}},
    {{-214800, 226200, 8302}},
    {{-215600, 227000, 8301}},
    {{-215800, 228400, 8295}},
    {{-216200, 228800, 8301}},
    {{-222200, 228600, 9161}},
    {{-223600, 227200, 9523}},
    {{-226200, 227200, 9194}},
    {{-226800, 226600, 9247}},
    {{-227200, 226600, 7704}},
    {{-229000, 224800, 7651}},
    {{-231000, 224800, 7423}},
    {{-232000, 224400, 7291}},
    {{-233400, 222800, 7118}},
    {{-233400, 216400, 7082}},
    {{-233800, 215200, 6849}},
    {{-233800, 208200, 6987}},
    {{-234800, 207200, 7312}},
    {{-234800, 205800, 7833}},
    {{-234000, 205000, 8146}},
    {{-234000, 201600, 8080}},
    {{-233400, 201000, 8173}},
    {{-233200, 197800, 8041}},
    {{-232600, 197200, 7988}},
    {{-229600, 196000, 8070}},
    {{-227800, 195000, 8036}},
};

constexpr RaceLeg area03_course[] = {
    {{-171143, 151614, 1708}, leg_1},
    {{-187344, 156807, 8690}, leg_2},
    {{-182532, 194051, 10895}, leg_3},
    {{-211581, 228361, 8486}, leg_4},
    {{-227446, 195114, 8013}, leg_5},
};

struct Projection {
    double distance{};
    double fraction{};
};

WorldPoint interpolate(WorldPoint first, WorldPoint second, double fraction) noexcept
{
    return {std::lerp(first.x, second.x, fraction), std::lerp(first.y, second.y, fraction),
            std::lerp(first.z, second.z, fraction)};
}

Projection project(WorldPoint from, WorldPoint to, WorldPoint player) noexcept
{
    const auto dx = to.x - from.x;
    const auto dy = to.y - from.y;
    const auto length_squared = dx * dx + dy * dy;
    const auto dot = (player.x - from.x) * dx + (player.y - from.y) * dy;
    const auto fraction = length_squared > 0 ? std::clamp(dot / length_squared, 0.0, 1.0) : 0.0;
    return {ground_distance(player, interpolate(from, to, fraction)), fraction};
}

}

std::span<const RaceLeg> walking_robot_course() noexcept
{
    return area03_course;
}

void RacePath::reset() noexcept
{
    *this = {};
}

std::optional<RacePathAim> RacePath::aim(WorldPoint player, WorldPoint checkpoint,
                                       std::span<const RaceLeg> course) noexcept
{
    if (!finite(player) || !finite(checkpoint)) {
        reset();
        return std::nullopt;
    }
    const auto leg = std::find_if(course.begin(), course.end(), [checkpoint](const auto& candidate) {
        return ground_distance(candidate.checkpoint, checkpoint) <= checkpoint_tolerance &&
               std::abs(candidate.checkpoint.z - checkpoint.z) <= checkpoint_tolerance;
    });
    if (leg == course.end() || leg->points.size() < 2 || leg->points.size() > max_points ||
        !std::all_of(leg->points.begin(), leg->points.end(), [](const auto& point) { return finite(point.position); })) {
        reset();
        return std::nullopt;
    }
    const auto points = leg->points;
    if (leg_points_ != points.data()) {
        reset();
        leg_points_ = points.data();
    }

    const auto end = points.size() - 1;
    auto limit = end;
    bool waiting_to_launch{};
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (points[i].flag != RacePointFlag::Launch || launched_[i]) continue;
        const auto position = points[i].position;
        if (player.z > position.z + launched_height && ground_distance(player, position) <= 3.0 * launch_radius) {
            launched_[i] = true;
        } else {
            limit = i;
            waiting_to_launch = true;
            break;
        }
    }
    if (launched_[end]) return std::nullopt;

    const auto length = [points](std::size_t segment) {
        return ground_distance(points[segment].position, points[segment + 1].position);
    };
    if (limit == 0) {
        double remaining{};
        for (std::size_t i = 0; i < end; ++i) remaining += length(i);
        const auto gap = ground_distance(player, points[0].position);
        const auto next = points[1].position;
        return RacePathAim{points[0].position, remaining + gap, gap <= launch_notice_range, gap <= launch_radius,
                           false, points[0].position,
                           std::atan2(next.y - points[0].position.y, next.x - points[0].position.x) * degrees};
    }

    const auto last_usable_segment = limit - 1;
    const auto segment = std::min(segment_, last_usable_segment);
    auto best = segment;
    Projection closest{std::numeric_limits<double>::infinity(), 0.0};
    const auto scan = [&](std::size_t first, std::size_t last) {
        for (auto i = first; i <= last; ++i) {
            const auto hit = project(points[i].position, points[i + 1].position, player);
            if (hit.distance < closest.distance) {
                best = i;
                closest = hit;
            }
        }
    };
    scan(segment > 0 ? segment - 1 : 0, std::min(last_usable_segment, segment + window));
    if (closest.distance > reacquire_distance) scan(0, last_usable_segment);
    segment_ = best;

    auto left = lookahead;
    auto fraction = closest.fraction;
    WorldPoint aim_position{};
    for (auto i = best; i <= last_usable_segment; ++i) {
        const auto segment_length = length(i);
        const auto remaining = segment_length * (1.0 - fraction);
        const auto flag = points[i + 1].flag;
        const auto pause_at_ledge = (flag == RacePointFlag::Ledge || flag == RacePointFlag::Boost) && !ledges_[i + 1];
        if (remaining >= left || i == last_usable_segment || pause_at_ledge) {
            const auto point = segment_length > 0.0 ? std::min(1.0, fraction + left / segment_length) : 1.0;
            aim_position = interpolate(points[i].position, points[i + 1].position, point);
            break;
        }
        left -= remaining;
        fraction = 0.0;
    }

    double remaining = length(best) * (1.0 - closest.fraction);
    double distance_to_launch = remaining;
    for (auto i = best + 1; i < end; ++i) {
        remaining += length(i);
        if (i < limit) distance_to_launch = remaining;
    }
    if (!waiting_to_launch && remaining < lookahead) return std::nullopt;

    bool ledge_jump{};
    for (auto i = best > 0 ? best - 1 : 0; i <= std::min(end - 1, best + 2); ++i) {
        const auto flag = points[i].flag;
        if (ledges_[i] || (flag != RacePointFlag::Ledge && flag != RacePointFlag::Boost)) continue;
        const auto threshold = flag == RacePointFlag::Boost ? boost_radius : ledge_radius;
        if (ground_distance(points[i].position, player) <= threshold) {
            ledges_[i] = true;
            ledge_jump = true;
        }
    }

    WorldPoint ahead{};
    double ahead_yaw{};
    left = recover_distance;
    fraction = closest.fraction;
    for (auto i = best;; ++i) {
        const auto from = points[i].position;
        const auto to = points[i + 1].position;
        const auto segment_length = length(i);
        const auto rest = segment_length * (1.0 - fraction);
        if (rest >= left || i == last_usable_segment) {
            const auto point = segment_length > 0.0 ? std::min(1.0, fraction + left / segment_length) : 1.0;
            ahead = interpolate(from, to, point);
            ahead_yaw = std::atan2(to.y - from.y, to.x - from.x) * degrees;
            break;
        }
        left -= rest;
        fraction = 0.0;
    }

    const auto launch_here = waiting_to_launch && ground_distance(player, points[limit].position) <= launch_radius;
    return RacePathAim{aim_position, remaining, waiting_to_launch && distance_to_launch <= launch_notice_range,
                       launch_here, ledge_jump, ahead, ahead_yaw};
}

}
