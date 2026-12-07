#include "guidance.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;

constexpr double centimeters_per_meter = 100.0;
constexpr double pickup_radius = 80.0;
constexpr double destination_radius = 100.0;
constexpr double marker_radius = 800.0;
constexpr double level_tolerance = 150.0;
constexpr double rearm_radius = 1200.0;
constexpr double flight_height_tolerance = 70.0;

bool due(GuidanceTime now, std::optional<GuidanceTime> before,
         std::chrono::duration<double, std::milli> interval) noexcept
{
    return !before || now - *before >= interval;
}

bool contains(const MarkerBounds& box, WorldPoint point, double extra) noexcept
{
    const auto& size = box.half_extent;
    return finite(box.center) && finite(size) && size.x >= 0 && size.y >= 0 && size.z >= 0 &&
           std::abs(point.x - box.center.x) <= size.x + extra &&
           std::abs(point.y - box.center.y) <= size.y + extra &&
           std::abs(point.z - box.center.z) <= size.z + extra;
}

HeightBand height_band(double difference, double tolerance = level_tolerance) noexcept
{
    if (difference > tolerance) return HeightBand::Above;
    if (difference < -tolerance) return HeightBand::Below;
    return HeightBand::Level;
}

}

bool finite(WorldPoint point) noexcept
{
    return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
}

double distance(WorldPoint first, WorldPoint second) noexcept
{
    return std::hypot(first.x - second.x, first.y - second.y, first.z - second.z);
}

double ground_distance(WorldPoint first, WorldPoint second) noexcept
{
    return std::hypot(first.x - second.x, first.y - second.y);
}

std::optional<PlanarHeading> heading_from_yaw(double degrees) noexcept
{
    if (!std::isfinite(degrees)) return std::nullopt;
    const auto angle = std::remainder(degrees, 360.0) * std::numbers::pi / 180.0;
    return PlanarHeading{std::cos(angle), std::sin(angle)};
}

RelativeDirection relative_direction(WorldPoint from, WorldPoint to,
                                     std::optional<PlanarHeading> heading) noexcept
{
    if (!heading) return {};
    const auto span = ground_distance(from, to);
    const auto heading_length = std::hypot(heading->x, heading->y);
    if (span < 1.0 || !std::isfinite(span) || heading_length < 0.000001 || !std::isfinite(heading_length))
        return {};
    const auto dx = (to.x - from.x) / span;
    const auto dy = (to.y - from.y) / span;
    const auto fx = heading->x / heading_length;
    const auto fy = heading->y / heading_length;
    const auto pan = std::clamp(dx * -fy + dy * fx, -1.0, 1.0);
    const auto forward = std::clamp(dx * fx + dy * fy, -1.0, 1.0);
    return {static_cast<float>(pan), static_cast<float>(forward), true};
}

std::optional<Bearing> RelativeDirection::bearing() const noexcept
{
    if (!known) return std::nullopt;
    if (std::abs(forward) >= std::abs(pan)) return forward >= 0 ? Bearing::Ahead : Bearing::Behind;
    return pan >= 0 ? Bearing::Right : Bearing::Left;
}

std::optional<unsigned> RelativeDirection::clock_hour() const noexcept
{
    if (!known || !std::isfinite(pan) || !std::isfinite(forward)) return std::nullopt;
    const auto angle = std::atan2(static_cast<double>(pan), static_cast<double>(forward));
    const auto hour = static_cast<int>(std::floor(angle * 6.0 / std::numbers::pi + 0.5));
    return static_cast<unsigned>(hour > 0 ? hour : hour + 12);
}

float behind_pitch(float forward) noexcept
{
    return forward < 0 ? std::max(0.6f, 1.0f + 0.3f * forward) : 1.0f;
}

CueCadence beacon_cadence(double centimeters) noexcept
{
    constexpr double near = 500.0, far = 20000.0;
    const auto t = std::clamp((centimeters - near) / (far - near), 0.0, 1.0);
    return {static_cast<float>(1.0 - 0.6 * t), 100.0 + 750.0 * t};
}

unsigned rounded_meters(double centimeters) noexcept
{
    if (!std::isfinite(centimeters) || centimeters <= 0) return 0;
    const auto meters = std::floor(centimeters / centimeters_per_meter + 0.5);
    return static_cast<unsigned>(std::min(meters, double{std::numeric_limits<unsigned>::max()}));
}

std::optional<double> compass_degrees(PlanarHeading heading) noexcept
{
    if (!std::isfinite(heading.x) || !std::isfinite(heading.y) || std::hypot(heading.x, heading.y) < 0.000001)
        return std::nullopt;
    // North is world -Y, east +X: the minimap pins the camera yaw to -90 when north-fixed.
    const auto degrees = std::atan2(heading.x, -heading.y) * 180.0 / std::numbers::pi;
    return degrees < 0 ? degrees + 360.0 : degrees;
}

CompassPoint compass_point(double degrees) noexcept
{
    constexpr double sector = 45.0;
    const auto turns = std::fmod(std::floor(degrees / sector + 0.5), 8.0);
    return static_cast<CompassPoint>(static_cast<int>(turns < 0 ? turns + 8.0 : turns));
}

std::optional<CompassPoint> CameraCompass::update(std::optional<PlanarHeading> camera, GuidanceTime now)
{
    // A camera that turns less than this between polls counts as settled.
    constexpr double still_tolerance = 3.0;
    constexpr auto settle = 300ms;
    // Past half a sector: a camera resting on a boundary does not alternate names.
    constexpr double hysteresis = 22.5 + 8.0;
    const auto degrees = camera ? compass_degrees(*camera) : std::nullopt;
    if (!degrees) {
        reset();
        return std::nullopt;
    }
    const auto gap = [](double a, double b) { return std::abs(std::remainder(a - b, 360.0)); };
    if (!anchor_ || gap(*degrees, *anchor_) > still_tolerance) {
        anchor_ = degrees;
        still_since_ = now;
    }
    // Entering the field starts from where the camera already looks, silently.
    if (!announced_) {
        announced_ = compass_point(*degrees);
        return std::nullopt;
    }
    if (now - still_since_ < settle) return std::nullopt;
    if (gap(*degrees, static_cast<int>(*announced_) * 45.0) <= hysteresis) return std::nullopt;
    announced_ = compass_point(*degrees);
    return announced_;
}

void CameraCompass::reset() noexcept
{
    announced_.reset();
    anchor_.reset();
}

void FieldGuidance::reset() noexcept
{
    *this = {};
}

FieldResponse FieldGuidance::update(const FieldObservation& input) noexcept
{
    FieldResponse out;
    if (!input.field_open || !input.player || !finite(*input.player) || !input.target ||
        !input.target->identity || !finite(input.target->position)) {
        out.silence = target_ != 0;
        reset();
        return out;
    }
    const auto& target = *input.target;
    const auto player = *input.player;
    const auto range = distance(player, target.position);
    if (!std::isfinite(range)) {
        out.silence = target_ != 0;
        reset();
        return out;
    }
    if (target.identity != target_ || input.world_identity != world_) {
        out.silence = target_ != 0;
        reset();
        target_ = target.identity;
        world_ = input.world_identity;
    }

    const auto height = target.position.z - player.z;
    const auto band = height_band(height);
    out.position = FieldPositionReport{rounded_meters(range), band, rounded_meters(std::abs(height)),
                                       relative_direction(player, target.position, input.camera)};
    const auto say = [&out](FieldNotice notice) {
        out.notices[out.notice_count++] = notice;
    };

    const auto pickup = target.kind == FieldTargetKind::Pickup;
    const auto area = target.kind == FieldTargetKind::GatheringArea;
    const auto interaction = target.kind == FieldTargetKind::Interaction;
    const auto hunt = target.kind == FieldTargetKind::Hunt;
    const auto radius = pickup ? pickup_radius : (area ? marker_radius : destination_radius);
    const auto height_tolerance = area ? radius : level_tolerance;
    const auto inside = target.bounds && contains(*target.bounds, player, 0);
    const auto reached = interaction ? input.interaction_ready : !hunt &&
        (inside || (input.allow_proximity_arrival && range <= radius && std::abs(height) <= height_tolerance));
    if (reached) {
        if (!arrived_) {
            arrived_ = true;
            out.cue = GuidanceCue{GuidanceSound::Arrival};
            auto arrival = FieldNotice::Arrived;
            if (interaction) arrival = FieldNotice::InteractionReady;
            else if (area) arrival = FieldNotice::ArrivedArea;
            else if (pickup) arrival = FieldNotice::ArrivedPickup;
            else if (target.kind == FieldTargetKind::QuestMarker && !inside) arrival = FieldNotice::AtMarker;
            say(arrival);
        }
        return out;
    }

    if (range > rearm_radius) {
        if (!target.bounds || !contains(*target.bounds, player, rearm_radius - marker_radius)) arrived_ = false;
        near_marker_ = false;
    }
    if (input.pause_steering) return out;
    const auto waypoint = input.waypoint && finite(*input.waypoint);
    const auto aim = waypoint ? *input.waypoint : target.position;
    out.steering = relative_direction(player, aim, input.camera);
    if (waypoint) {
        const auto rise = aim.z - player.z;
        out.leg = FieldPositionReport{rounded_meters(distance(player, aim)),
            height_band(rise, input.flight_waypoint ? flight_height_tolerance : level_tolerance),
            rounded_meters(std::abs(rise)), out.steering};
    }
    const auto cadence = beacon_cadence(range);
    if (due(input.now, ping_at_, std::chrono::duration<double, std::milli>{cadence.milliseconds})) {
        ping_at_ = input.now;
        out.cue = GuidanceCue{GuidanceSound::Beacon, out.steering.pan, cadence.gain, behind_pitch(out.steering.forward)};
    }

    const auto bearing = out.steering.bearing();
    if (target.kind == FieldTargetKind::QuestMarker && range <= marker_radius && !near_marker_ && !input.flight_waypoint) {
        near_marker_ = true;
        last_bearing_ = bearing;
        last_height_ = band;
        direction_at_ = height_at_ = distance_at_ = input.now;
        say(FieldNotice::NearMarker);
    }
    if (bearing && bearing != last_bearing_ && due(input.now, direction_at_, 3000ms)) {
        last_bearing_ = bearing;
        direction_at_ = distance_at_ = input.now;
        say(input.face_interaction ? FieldNotice::FaceInteraction : FieldNotice::Direction);
    }
    if (!waypoint && band != last_height_ && due(input.now, height_at_, 7000ms)) {
        if (band != HeightBand::Level || last_height_) {
            distance_at_ = input.now;
            say(FieldNotice::Height);
        }
        last_height_ = band;
        height_at_ = input.now;
    }
    if (input.flight_waypoint && out.leg) {
        const auto next_height = out.leg->height;
        if (next_height != last_flight_height_ && due(input.now, flight_height_at_, 1500ms)) {
            if (next_height != HeightBand::Level || last_flight_height_) say(FieldNotice::FlightHeight);
            last_flight_height_ = next_height;
            flight_height_at_ = input.now;
        }
    } else {
        last_flight_height_.reset();
        flight_height_at_.reset();
    }
    if (!distance_at_) distance_at_ = input.now;
    if (due(input.now, distance_at_, 8000ms)) {
        distance_at_ = input.now;
        say(FieldNotice::Distance);
    }
    if (input.reticle_on_target && !on_target_) say(FieldNotice::OnTarget);
    on_target_ = input.reticle_on_target;
    return out;
}

}
