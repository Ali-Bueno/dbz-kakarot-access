#include "race.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;

constexpr auto hud_grace = 1500ms;
constexpr double heading_near = 1000.0;
constexpr double teleport_length = 6000.0;
constexpr double detour_minimum = 3000.0;
constexpr double ring_reach = 20000.0;
constexpr double ring_hold = 4000.0;
constexpr double ring_range = 6000.0;
constexpr double ground_jump_min = 400.0;
constexpr double ground_jump_max = 2000.0;
constexpr std::size_t max_landmarks = 256;

using Milliseconds = std::chrono::duration<double, std::milli>;

bool due(GuidanceTime now, std::optional<GuidanceTime> before, double milliseconds) noexcept
{
    return !before || Milliseconds(now - *before).count() >= milliseconds;
}

bool valid_point(const std::optional<WorldPoint>& point) noexcept
{
    return point && finite(*point);
}

bool has_checkpoint(const std::optional<WorldPoint>& point) noexcept
{
    // The HUD getter returns the zero vector while the course is being loaded.
    return valid_point(point) && (point->x != 0 || point->y != 0 || point->z != 0);
}

bool contains(std::span<const std::uint64_t> ids, std::uint64_t id) noexcept
{
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

bool valid_ring(const RaceRing& ring) noexcept
{
    return ring.identity && finite(ring.position) && std::isfinite(ring.radius) && ring.radius > 0.0 &&
           std::isfinite(ring.half_height) && ring.half_height >= 0.0;
}

double lift(const RaceRing& ring) noexcept
{
    return ring.ground_height && std::isfinite(*ring.ground_height) ? ring.position.z - *ring.ground_height : 0.0;
}

bool floating_launch(const RaceRing& ring) noexcept
{
    const auto height = lift(ring);
    return height >= ground_jump_min && height <= ground_jump_max;
}

bool ring_passed(const RaceRing& ring, WorldPoint player, WorldPoint last) noexcept
{
    const auto dx = player.x - last.x;
    const auto dy = player.y - last.y;
    const auto length_squared = dx * dx + dy * dy;
    const auto dot = dx * (ring.position.x - last.x) + dy * (ring.position.y - last.y);
    const auto t = length_squared > 0.0 ? std::clamp(dot / length_squared, 0.0, 1.0) : 1.0;
    const WorldPoint approach{std::lerp(last.x, player.x, t), std::lerp(last.y, player.y, t),
                              std::lerp(last.z, player.z, t)};
    return ground_distance(approach, ring.position) <= ring.radius &&
           std::abs(approach.z - ring.position.z) <= ring.half_height + ground_jump_min;
}

bool on_way(WorldPoint player, WorldPoint point, WorldPoint checkpoint,
            double checkpoint_distance, double extra_allowed) noexcept
{
    const auto along = (point.x - player.x) * (checkpoint.x - player.x) +
                       (point.y - player.y) * (checkpoint.y - player.y);
    if (along <= 0 || along >= checkpoint_distance * checkpoint_distance) return false;
    const auto remaining = ground_distance(point, checkpoint);
    return remaining < checkpoint_distance &&
           ground_distance(player, point) + remaining - checkpoint_distance <= extra_allowed;
}

CueCadence ring_cadence(double distance) noexcept
{
    const auto t = std::clamp((distance - 500.0) / (ring_range - 500.0), 0.0, 1.0);
    return {static_cast<float>(1.0 - 0.4 * t), 150.0 + 450.0 * t};
}

CueCadence obstacle_cadence(double distance) noexcept
{
    const auto t = std::clamp((distance - 500.0) / 4000.0, 0.0, 1.0);
    return {static_cast<float>(1.0 - 0.4 * t), 100.0 + 400.0 * t};
}

std::optional<PlanarHeading> body_heading(const std::optional<RaceBody>& body, WorldPoint player) noexcept
{
    if (!body || !finite(body->position) || distance(body->position, player) > heading_near || !body->forward)
        return std::nullopt;
    const auto length = std::hypot(body->forward->x, body->forward->y);
    return std::isfinite(length) && length >= 0.000001 ? body->forward : std::nullopt;
}

void remove_leading_spaces(std::string_view& text) noexcept
{
    const auto first = text.find_first_not_of(" \t\r\n");
    text.remove_prefix(first == text.npos ? text.size() : first);
}

std::optional<unsigned> parse_unsigned(std::string_view& text) noexcept
{
    remove_leading_spaces(text);
    if (text.empty()) return std::nullopt;
    unsigned value{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{}) return std::nullopt;
    text.remove_prefix(static_cast<std::size_t>(parsed.ptr - text.data()));
    return value;
}

}

std::optional<RaceCount> race_checkpoint_count(std::string_view shown) noexcept
{
    const auto current = parse_unsigned(shown);
    remove_leading_spaces(shown);
    if (!current || !shown.starts_with('/')) return std::nullopt;
    shown.remove_prefix(1);
    const auto total = parse_unsigned(shown);
    remove_leading_spaces(shown);
    if (!total || !shown.empty()) return std::nullopt;
    return RaceCount{*current, *total};
}

std::optional<unsigned> race_timer_seconds(std::string_view shown) noexcept
{
    const auto minutes = parse_unsigned(shown);
    if (!minutes || !shown.starts_with('\'')) return std::nullopt;
    shown.remove_prefix(1);
    const auto seconds = parse_unsigned(shown);
    if (!seconds || *seconds >= 60 || *minutes > (std::numeric_limits<unsigned>::max() - *seconds) / 60)
        return std::nullopt;
    return *minutes * 60 + *seconds;
}

std::vector<RaceWaypoint> group_race_arrows(std::span<const RaceWaypoint> visible_arrows)
{
    struct ArrowGroup { RaceWaypoint way; unsigned size; };
    std::vector<ArrowGroup> groups;
    for (const auto& arrow : visible_arrows.first(std::min(visible_arrows.size(), max_landmarks))) {
        if (!arrow.identity || !finite(arrow.position)) continue;
        const auto group = std::find_if(groups.begin(), groups.end(), [arrow](const auto& candidate) {
            return ground_distance(candidate.way.position, arrow.position) <= 800.0;
        });
        if (group == groups.end()) {
            groups.push_back({arrow, 1});
        } else {
            const auto portion = 1.0 / ++group->size;
            auto& p = group->way.position;
            p = {std::lerp(p.x, arrow.position.x, portion), std::lerp(p.y, arrow.position.y, portion),
                 std::lerp(p.z, arrow.position.z, portion)};
        }
    }
    std::vector<RaceWaypoint> waypoints;
    waypoints.reserve(groups.size());
    for (const auto& group : groups) waypoints.push_back(group.way);
    return waypoints;
}

void RaceGuidance::reset() noexcept
{
    *this = {};
}

bool RaceGuidance::owns_audio(GuidanceTime now) const noexcept
{
    return seen_hud_ && now - *seen_hud_ < hud_grace;
}

const RaceRing* RaceGuidance::select_ring(const RaceObservation& input, WorldPoint player, WorldPoint checkpoint,
                                          std::optional<PlanarHeading> moving)
{
    const auto checkpoint_distance = ground_distance(player, checkpoint);
    const auto budget = std::max(detour_minimum, checkpoint_distance * 0.25);
    auto last = previous_position_.value_or(player);
    if (ground_distance(last, player) > teleport_length) last = player;
    const RaceRing* locked{};
    const RaceRing* best{};
    auto best_distance = ring_reach;
    for (const auto& ring : input.visible_rings.first(std::min(input.visible_rings.size(), max_landmarks))) {
        if (!valid_ring(ring) || contains(used_rings_, ring.identity)) continue;
        if (ring_passed(ring, player, last)) {
            if (used_rings_.size() < max_landmarks) used_rings_.push_back(ring.identity);
            continue;
        }
        if (lift(ring) > ground_jump_max || checkpoint_distance < 1.0) continue;
        const auto range = distance(player, ring.position);
        // A booster the racer is passing beside at speed is missed: steering
        // back for it costs a loop, which is more than the boost gives.
        if (moving && range <= ring_hold && relative_direction(player, ring.position, moving).forward < 0.2f) {
            if (used_rings_.size() < max_landmarks) used_rings_.push_back(ring.identity);
            continue;
        }
        if (ring.identity == locked_ring_ && range <= ring_hold) locked = &ring;
        const auto allowance = ring.identity == locked_ring_ ? 1.5 * budget : budget;
        if (range <= best_distance && (!best || range < best_distance) &&
            on_way(player, ring.position, checkpoint, checkpoint_distance, allowance)) {
            best = &ring;
            best_distance = range;
        }
    }
    if (locked) best = locked;
    locked_ring_ = best ? best->identity : 0;
    return best;
}

std::optional<RaceObstacle> RaceGuidance::closest_ring(std::span<const RaceRing> rings, WorldPoint player,
                                                       std::optional<PlanarHeading> heading) const
{
    std::optional<RaceObstacle> best;
    for (const auto& ring : rings.first(std::min(rings.size(), max_landmarks))) {
        if (!valid_ring(ring) || lift(ring) > ground_jump_max || contains(used_rings_, ring.identity)) continue;
        const auto range = distance(player, ring.position);
        if (range > ring_range || (best && range >= best->distance)) continue;
        const auto relative = relative_direction(player, ring.position, heading);
        if (relative.known && relative.forward >= 0.5f) best = RaceObstacle{relative.pan, range};
    }
    return best;
}

const RaceWaypoint* RaceGuidance::select_waypoint(std::span<const RaceWaypoint> waypoints, WorldPoint player,
                                                  WorldPoint checkpoint)
{
    const auto checkpoint_distance = ground_distance(player, checkpoint);
    if (checkpoint_distance < 1.0) return nullptr;
    const auto budget = std::max(detour_minimum, checkpoint_distance * 0.25);
    const RaceWaypoint* best{};
    auto best_distance = 12000.0;
    for (const auto& waypoint : waypoints.first(std::min(waypoints.size(), max_landmarks))) {
        if (!waypoint.identity || !finite(waypoint.position) || contains(passed_waypoints_, waypoint.identity)) continue;
        const auto range = ground_distance(player, waypoint.position);
        if (range <= 800.0) {
            if (passed_waypoints_.size() < max_landmarks) passed_waypoints_.push_back(waypoint.identity);
        } else if (range <= best_distance && (!best || range < best_distance) &&
                   on_way(player, waypoint.position, checkpoint, checkpoint_distance, budget)) {
            best = &waypoint;
            best_distance = range;
        }
    }
    return best;
}

RaceResponse RaceGuidance::update(const RaceObservation& input)
{
    RaceResponse out;
    const auto suspend = [&] {
        out.silence |= std::exchange(playing_, false);
        previous_position_.reset();
        motion_origin_.reset();
        movement_.reset();
        speed_.reset();
        immobile_at_.reset();
        obstacle_hits_ = 0;
    };
    if (input.transition || !input.rendered_hud) {
        out.owns_audio = !input.transition && owns_audio(input.now);
        suspend();
        if (!out.owns_audio) reset();
        return out;
    }
    if (seen_hud_ && !owns_audio(input.now)) {
        out.silence = playing_;
        reset();
    }
    seen_hud_ = input.now;
    out.owns_audio = true;
    if (input.muted) {
        suspend();
        return out;
    }

    const auto say = [&out](RaceNotice notice) {
        if (std::find(out.speech().begin(), out.speech().end(), notice) == out.speech().end())
            out.notices[out.notice_count++] = notice;
    };
    if (!input.visible_checkpoint.empty() && input.visible_checkpoint != checkpoint_text_) {
        say(checkpoint_text_.empty() ? RaceNotice::Checkpoint : RaceNotice::CheckpointChanged);
        checkpoint_text_ = input.visible_checkpoint;
    }
    if (input.visible_limit_seconds && due(input.now, timer_at_, 500.0)) {
        timer_at_ = input.now;
        const auto left = *input.visible_limit_seconds;
        if (left > 10) low_warned_ = false;
        if (left > 0 && left <= 10 && !low_warned_) {
            say(RaceNotice::LowTime);
            low_warned_ = true;
        }
    }

    auto observed_player = input.player;
    if (!valid_point(observed_player) && input.pawn && finite(input.pawn->position)) observed_player = input.pawn->position;
    if (!has_checkpoint(input.checkpoint) || !valid_point(observed_player)) {
        suspend();
        return out;
    }
    const auto checkpoint = *input.checkpoint;
    const auto player = *observed_player;
    const auto range = distance(player, checkpoint);
    if (!std::isfinite(range)) {
        suspend();
        return out;
    }
    out.checkpoint_distance_m = rounded_meters(range);

    if (!guidance_checkpoint_ || distance(*guidance_checkpoint_, checkpoint) > 100.0) {
        guidance_checkpoint_ = checkpoint;
        booster_said_ = stop_said_ = jump_said_ = false;
        brake_at_.reset();
        progress_best_.reset();
        progress_at_.reset();
    }
    if (!motion_origin_) motion_origin_ = player;
    const auto moved = ground_distance(*motion_origin_, player);
    if (moved >= 100.0) {
        if (moved <= teleport_length) {
            movement_ = PlanarHeading{(player.x - motion_origin_->x) / moved, (player.y - motion_origin_->y) / moved};
        } else {
            movement_.reset();
        }
        motion_origin_ = player;
    }
    const auto robot = body_heading(input.robot, player);
    auto heading = robot ? robot : body_heading(input.pawn, player);
    if (!heading) heading = movement_ ? movement_ : input.camera;

    const auto course = path_.aim(player, checkpoint, input.surveyed_course);
    if (course.has_value() != route_present_) {
        route_present_ = course.has_value();
        booster_said_ = stop_said_ = jump_said_ = false;
    }
    if (course && course->launch_ahead && !booster_said_) {
        booster_said_ = true;
        say(RaceNotice::Booster);
    }
    if (previous_position_ && position_at_ && input.now > *position_at_) {
        const auto step = ground_distance(*previous_position_, player);
        if (step <= teleport_length) {
            const auto seconds = std::chrono::duration<double>(input.now - *position_at_).count();
            speed_ = 0.5 * speed_.value_or(0.0) + 0.5 * step / seconds;
        } else {
            speed_.reset();
        }
    }
    bool stopping{};
    if (course && course->launch_here) {
        if (!stop_said_) {
            stop_said_ = true;
            say(RaceNotice::Stop);
        }
        stopping = !jump_said_;
        if (stopping && speed_ && *speed_ <= 300.0) {
            jump_said_ = true;
            say(RaceNotice::Jump);
        }
    } else {
        stop_said_ = jump_said_ = false;
    }
    if (course && course->ledge_jump) say(RaceNotice::Jump);

    // Recovery, as the game itself does for a racer who falls in the water:
    // a "jump" prompt that did not free the racer, or no progress along the
    // surveyed route for a while, puts the robot back on the route further on.
    // The course has rocks and cracks no survey models exactly, so finishing
    // must not depend on a perfect route. Only while the player is pushing the
    // stick: a racer who has let go is not trying to move.
    bool recover{};
    // Near the end of a leg the route hands over to the checkpoint itself, so
    // the robot can still be stuck under it: recovery covers the whole race.
    // Only on a surveyed leg: elsewhere there is no route to put the robot back on.
    const bool surveyed = input.robot &&
        std::any_of(input.surveyed_course.begin(), input.surveyed_course.end(), [checkpoint](const RaceLeg& leg) {
            return ground_distance(leg.checkpoint, checkpoint) <= 1500.0 && std::abs(leg.checkpoint.z - checkpoint.z) <= 1500.0;
        });
    const auto moved_at_least = immobile_origin_ ? ground_distance(*immobile_origin_, player) : 0.0;
    if (!immobile_at_ || moved_at_least > 150.0) {
        if (moved_at_least > 600.0) stuck_prompts_ = 0;
        immobile_origin_ = player;
        immobile_at_ = input.now;
    } else if (surveyed && input.stick_pushed && !stopping && stuck_prompts_ >= 1 &&
               input.now - *immobile_at_ >= 2000ms) {
        recover = true;
    } else if (robot && input.stick_pushed && !stopping && stuck_prompts_ < 3 &&
               input.now - *immobile_at_ >= 2000ms) {
        immobile_at_ = input.now;
        ++stuck_prompts_;
        say(RaceNotice::Jump);
    }

    if (surveyed) {
        const auto left = course ? course->remaining : range;
        if (!progress_at_ || !progress_best_ || left < *progress_best_ - 1000.0) {
            progress_best_ = left;
            progress_at_ = input.now;
        }
        // Standing still under a booster is the instruction there, not a lack of progress.
        const auto patience = course && (course->launch_ahead || course->launch_here) ? 25000ms : 8000ms;
        if (input.stick_pushed && input.now - *progress_at_ >= patience) recover = true;
    } else {
        progress_best_.reset();
        progress_at_.reset();
    }
    // A fall well below the route (off the rock arch) cannot be climbed back:
    // the robot jumps 15 m in open air and less against a wall.
    if (course && input.robot && player.z < course->point.z - 2000.0) {
        if (!below_at_) below_at_ = input.now;
        if (input.now - *below_at_ >= 1500ms) recover = true;
    } else {
        below_at_.reset();
    }
    if (recover && surveyed) {
        RaceRecovery recovery{course ? course->ahead : checkpoint, course ? course->ahead_yaw_degrees : 0.0};
        // That close to the end of the leg: onto the checkpoint itself, which counts it.
        if (!course || (course->remaining <= 3500.0 && !course->launch_ahead)) {
            recovery.position = {checkpoint.x, checkpoint.y, checkpoint.z - 100.0};
            recovery.yaw_degrees = std::atan2(checkpoint.y - player.y, checkpoint.x - player.x) * 180.0 / 3.14159265358979323846;
        }
        if (finite(recovery.position) && std::isfinite(recovery.yaw_degrees)) out.recover = recovery;
        stuck_prompts_ = 0;
        immobile_origin_ = player;
        immobile_at_ = progress_at_ = input.now;
        progress_best_.reset();
        below_at_.reset();
    }

    // Only the car is judged by its travel: the robot can turn on the spot.
    const auto moving = !course && speed_ && *speed_ >= 1500.0 ? heading : std::nullopt;
    const auto* boost = select_ring(input, player, checkpoint, moving);
    previous_position_ = player;
    position_at_ = input.now;
    const auto* main_boost = course ? nullptr : boost;
    const auto* waypoint = main_boost || course ? nullptr : select_waypoint(input.visible_waypoints, player, checkpoint);
    const auto main_id = main_boost ? main_boost->identity : 0;
    if (main_id != guided_ring_) {
        guided_ring_ = main_id;
        if (main_id) say(RaceNotice::Booster);
    }
    const auto under = main_boost && floating_launch(*main_boost) && player.z < main_boost->position.z &&
                       ground_distance(player, main_boost->position) <= std::max(main_boost->radius, 1000.0);
    if (under && jump_ring_ != main_id) say(RaceNotice::Jump);
    jump_ring_ = under ? main_id : 0;

    auto aim = checkpoint;
    auto cue_distance = range;
    if (course) {
        aim = course->point;
        cue_distance = course->remaining;
    } else if (main_boost) {
        aim = main_boost->position;
        cue_distance = floating_launch(*main_boost) ? ground_distance(player, aim) : distance(player, aim);
    } else if (waypoint) {
        aim = waypoint->position;
    }
    const auto direction = relative_direction(player, aim, heading);
    out.aim = RaceAim{course ? RaceTarget::Route : main_boost ? RaceTarget::Booster :
                      waypoint ? RaceTarget::Arrow : RaceTarget::Checkpoint,
                      aim, player, main_id, direction.pan, direction.forward};
    // A car too fast for the turn circles a close checkpoint without passing
    // through it; slowing down is what closes the turn.
    if (!course && !input.robot && !main_boost && !waypoint && speed_ && *speed_ >= 3000.0 &&
        ground_distance(player, checkpoint) <= 8000.0 && direction.known && direction.forward < 0.5f &&
        due(input.now, brake_at_, 6000.0)) {
        brake_at_ = input.now;
        say(RaceNotice::Brake);
    }
    const auto cadence = main_boost ? ring_cadence(cue_distance) : beacon_cadence(cue_distance);
    const auto obstacle_valid = input.obstacle && std::isfinite(input.obstacle->pan) &&
                                std::isfinite(input.obstacle->distance) && input.obstacle->distance > 0;
    obstacle_hits_ = obstacle_valid ? std::min(obstacle_hits_ + 1, 2u) : 0;
    if (due(input.now, primary_at_, cadence.milliseconds)) {
        primary_at_ = input.now;
        playing_ = true;
        const auto gain = main_boost ? 1.2f : 1.8f;
        out.cue = GuidanceCue{main_boost ? GuidanceSound::Item : GuidanceSound::Beacon, direction.pan,
                              cadence.gain * gain, behind_pitch(direction.forward)};
        return out;
    }

    const auto period = std::ceil(cadence.milliseconds / 100.0) * 100.0;
    const auto phase = Milliseconds(input.now - *primary_at_).count();
    if (phase < std::min(200.0, period / 2.0) || period - phase < 100.0 || !due(input.now, secondary_at_, 200.0))
        return out;

    std::optional<RaceObstacle> ring;
    const auto obstacle = obstacle_hits_ == 2 ? input.obstacle : std::nullopt;
    if (!main_boost && (!obstacle || obstacle->distance >= 1500.0)) {
        if (course && boost) {
            ring = RaceObstacle{relative_direction(player, boost->position, heading).pan, distance(player, boost->position)};
        } else {
            ring = closest_ring(input.visible_rings, player, heading);
        }
    }
    const auto ring_due = ring && due(input.now, ring_at_, ring_cadence(ring->distance).milliseconds);
    const auto obstacle_due = obstacle && due(input.now, obstacle_at_, obstacle_cadence(obstacle->distance).milliseconds);
    if (obstacle_due && (!ring_due || ring_at_ >= obstacle_at_)) {
        obstacle_at_ = input.now;
        out.cue = GuidanceCue{GuidanceSound::Enemy, std::clamp(obstacle->pan, -1.0f, 1.0f),
                              0.7f * obstacle_cadence(obstacle->distance).gain};
    } else if (ring_due) {
        ring_at_ = input.now;
        out.cue = GuidanceCue{GuidanceSound::Item, ring->pan, 1.2f * ring_cadence(ring->distance).gain};
    }
    if (out.cue) {
        secondary_at_ = input.now;
        playing_ = true;
    }
    return out;
}

}
