#pragma once

#include "guidance.h"

#include <bitset>
#include <string>
#include <string_view>
#include <vector>

namespace kakarot::native {

enum class RacePointFlag { Ordinary, Ledge, Launch, Boost };

struct RacePathPoint {
    WorldPoint position;
    RacePointFlag flag{};
};

struct RaceLeg {
    WorldPoint checkpoint;
    std::span<const RacePathPoint> points;
};

struct RacePathAim {
    WorldPoint point;
    double remaining{};
    bool launch_ahead{};
    bool launch_here{};
    bool ledge_jump{};
    // Where a stuck racer is put back: a fixed distance further along the
    // route, never past a launch the racer still has to take.
    WorldPoint ahead;
    double ahead_yaw_degrees{};
};

class RacePath {
public:
    std::optional<RacePathAim> aim(WorldPoint player, WorldPoint checkpoint,
                                   std::span<const RaceLeg> course) noexcept;
    void reset() noexcept;

private:
    static constexpr std::size_t max_points = 128;
    const RacePathPoint* leg_points_{};
    std::size_t segment_{};
    std::bitset<max_points> launched_;
    std::bitset<max_points> ledges_;
};

// Static data ported from the existing surveyed Area03 walking-robot course.
// Pass it only after the native HUD establishes this is that race.
std::span<const RaceLeg> walking_robot_course() noexcept;

struct RaceBody {
    WorldPoint position;
    std::optional<PlanarHeading> forward;
};

struct RaceRing {
    std::uint64_t identity{};
    WorldPoint position;
    double radius{400};
    double half_height{};
    std::optional<double> ground_height;
};

struct RaceWaypoint {
    std::uint64_t identity{};
    WorldPoint position;
};

struct RaceObstacle {
    float pan{};
    double distance{};
};

struct RaceObservation {
    GuidanceTime now{};
    bool rendered_hud{};
    bool muted{};
    bool transition{};
    std::string_view visible_checkpoint;
    std::optional<unsigned> visible_limit_seconds;
    std::optional<WorldPoint> checkpoint;
    std::optional<WorldPoint> player;
    std::optional<RaceBody> robot;
    std::optional<RaceBody> pawn;
    std::optional<PlanarHeading> camera;
    bool stick_pushed{};
    std::span<const RaceRing> visible_rings;
    std::span<const RaceWaypoint> visible_waypoints;
    std::span<const RaceLeg> surveyed_course;
    std::optional<RaceObstacle> obstacle;
};

struct RaceCount { unsigned current{}, total{}; };

std::optional<RaceCount> race_checkpoint_count(std::string_view shown) noexcept;
std::optional<unsigned> race_timer_seconds(std::string_view shown) noexcept;
std::vector<RaceWaypoint> group_race_arrows(std::span<const RaceWaypoint> visible_arrows);

enum class RaceNotice { Checkpoint, CheckpointChanged, LowTime, Booster, Stop, Jump, Recovered, Brake };

struct RaceRecovery {
    WorldPoint position;
    double yaw_degrees{};
};

enum class RaceTarget { Checkpoint, Booster, Arrow, Route };

// Where the guidance points this tick, for the log and the test driver.
struct RaceAim {
    RaceTarget target{};
    WorldPoint point, from;
    std::uint64_t ring{};
    float pan{}, forward{};
};

struct RaceResponse {
    bool owns_audio{};
    bool silence{};
    std::optional<GuidanceCue> cue;
    std::optional<unsigned> checkpoint_distance_m;
    // Set when the racer should be moved back onto the route; the caller
    // performs the move and adds RaceNotice::Recovered only if it worked.
    std::optional<RaceRecovery> recover;
    std::optional<RaceAim> aim;
    std::array<RaceNotice, 8> notices{};
    unsigned notice_count{};

    std::span<const RaceNotice> speech() const noexcept { return {notices.data(), notice_count}; }
};

// Advance on the shared 100 ms radar grid. All positions and texts are plain
// observations from the current race, with no UObject ownership in this class.
class RaceGuidance {
public:
    RaceResponse update(const RaceObservation& observation);
    bool owns_audio(GuidanceTime now) const noexcept;
    std::optional<PlanarHeading> motion_heading() const noexcept { return movement_; }
    double ground_speed() const noexcept { return speed_.value_or(0); }
    void reset() noexcept;

private:
    const RaceRing* select_ring(const RaceObservation& input, WorldPoint player, WorldPoint checkpoint,
                                std::optional<PlanarHeading> moving);
    std::optional<RaceObstacle> closest_ring(std::span<const RaceRing> rings, WorldPoint player,
                                             std::optional<PlanarHeading> heading) const;
    const RaceWaypoint* select_waypoint(std::span<const RaceWaypoint> waypoints, WorldPoint player,
                                        WorldPoint checkpoint);

    RacePath path_;
    std::optional<GuidanceTime> seen_hud_, primary_at_, ring_at_, obstacle_at_, secondary_at_;
    std::optional<GuidanceTime> position_at_, timer_at_, immobile_at_, progress_at_, brake_at_, below_at_;
    std::optional<double> progress_best_;
    std::optional<WorldPoint> previous_position_, motion_origin_, immobile_origin_;
    std::optional<WorldPoint> guidance_checkpoint_;
    std::optional<PlanarHeading> movement_;
    std::optional<double> speed_;
    std::string checkpoint_text_;
    std::vector<std::uint64_t> used_rings_, passed_waypoints_;
    std::uint64_t locked_ring_{}, guided_ring_{}, jump_ring_{};
    unsigned obstacle_hits_{}, stuck_prompts_{};
    bool playing_{}, low_warned_{}, route_present_{}, booster_said_{}, stop_said_{}, jump_said_{};
};

}
