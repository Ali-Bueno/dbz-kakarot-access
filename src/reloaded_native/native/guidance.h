#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>

namespace kakarot::native {

using GuidanceTime = std::chrono::steady_clock::time_point;

// Unreal world coordinates in centimeters. A heading lives in the XY plane.
struct WorldPoint {
    double x{}, y{}, z{};
};

struct PlanarHeading {
    double x{}, y{};
};

enum class Bearing { Ahead, Right, Behind, Left };
enum class HeightBand { Level, Above, Below };

struct RelativeDirection {
    float pan{};
    float forward{1.0f};
    bool known{};

    std::optional<Bearing> bearing() const noexcept;
    std::optional<unsigned> clock_hour() const noexcept;
};

struct CueCadence {
    float gain{};
    double milliseconds{};
};

enum class GuidanceSound { Beacon, Item, Enemy, Arrival };

struct GuidanceCue {
    GuidanceSound sound{};
    float pan{};
    float gain{1.0f};
    float pitch{1.0f};
};

bool finite(WorldPoint point) noexcept;
double distance(WorldPoint first, WorldPoint second) noexcept;
double ground_distance(WorldPoint first, WorldPoint second) noexcept;
std::optional<PlanarHeading> heading_from_yaw(double degrees) noexcept;
RelativeDirection relative_direction(WorldPoint from, WorldPoint to,
                                     std::optional<PlanarHeading> heading) noexcept;
float behind_pitch(float forward) noexcept;
CueCadence beacon_cadence(double centimeters) noexcept;
unsigned rounded_meters(double centimeters) noexcept;

// Eight compass points, clockwise. The game's maps draw world -Y as north.
enum class CompassPoint { North, NorthEast, East, SouthEast, South, SouthWest, West, NorthWest };

// Degrees clockwise from map north, in [0, 360).
std::optional<double> compass_degrees(PlanarHeading heading) noexcept;
CompassPoint compass_point(double degrees) noexcept;

// Names the compass point the camera settles on after it turns into a new one.
class CameraCompass {
public:
    std::optional<CompassPoint> update(std::optional<PlanarHeading> camera, GuidanceTime now);
    void reset() noexcept;

private:
    std::optional<CompassPoint> announced_;
    std::optional<double> anchor_;
    GuidanceTime still_since_{};
};

enum class FieldTargetKind { QuestMarker, Destination, Pickup, GatheringArea, Interaction, Hunt };

struct MarkerBounds {
    WorldPoint center;
    WorldPoint half_extent;
};

// Only provide a target and optional bounds from the current visible marker.
// identity distinguishes placement lifetimes. Zero is reserved for no target.
struct FieldTarget {
    std::uint64_t identity{};
    WorldPoint position;
    FieldTargetKind kind{FieldTargetKind::QuestMarker};
    std::optional<MarkerBounds> bounds;
};

struct FieldObservation {
    GuidanceTime now{};
    bool field_open{};
    std::uint64_t world_identity{};
    std::optional<WorldPoint> player;
    std::optional<PlanarHeading> camera;
    std::optional<FieldTarget> target;
    std::optional<WorldPoint> waypoint;
    // This is a native visible reticle/aim confirmation for this exact target.
    bool reticle_on_target{};
    bool pause_steering{};
    bool flight_waypoint{};
    bool allow_proximity_arrival{true};
    bool interaction_ready{};
    bool face_interaction{};
};

struct FieldPositionReport {
    unsigned distance_m{};
    HeightBand height{};
    unsigned height_m{};
    RelativeDirection direction;
};

enum class FieldNotice { Direction, Height, Distance, NearMarker, Arrived, ArrivedPickup,
                         ArrivedArea, OnTarget, FlightHeight, AtMarker, InteractionReady, FaceInteraction };

struct FieldResponse {
    bool silence{};
    std::optional<GuidanceCue> cue;
    std::optional<FieldPositionReport> position;
    RelativeDirection steering;
    std::optional<FieldPositionReport> leg;
    std::array<FieldNotice, 4> notices{};
    unsigned notice_count{};

    std::span<const FieldNotice> speech() const noexcept { return {notices.data(), notice_count}; }
};

class FieldGuidance {
public:
    FieldResponse update(const FieldObservation& observation) noexcept;
    void reset() noexcept;

private:
    std::uint64_t world_{};
    std::uint64_t target_{};
    bool arrived_{};
    bool near_marker_{};
    bool on_target_{};
    std::optional<Bearing> last_bearing_;
    std::optional<HeightBand> last_height_;
    std::optional<HeightBand> last_flight_height_;
    std::optional<GuidanceTime> ping_at_;
    std::optional<GuidanceTime> direction_at_;
    std::optional<GuidanceTime> height_at_;
    std::optional<GuidanceTime> flight_height_at_;
    std::optional<GuidanceTime> distance_at_;
};

}
