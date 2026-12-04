#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace kakarot::native {

using GuidanceTime = std::chrono::steady_clock::time_point;

struct WorldPoint {
    double x{}, y{}, z{};
};

bool finite(WorldPoint point) noexcept;
double distance(WorldPoint first, WorldPoint second) noexcept;
double ground_distance(WorldPoint first, WorldPoint second) noexcept;

// The adapter assigns a fresh identity for each live object lifetime.
struct ObjectRef {
    std::uint64_t generation{};
    explicit operator bool() const noexcept { return generation != 0; }
    bool operator==(const ObjectRef&) const = default;
};

enum class TerrainMovement { Ground, Flying };
enum class TerrainProbe { Line, Capsule };
enum class TerrainHitStatus { Clear, Hit, Blocked, Unknown };

struct TerrainHit {
    TerrainHitStatus status{TerrainHitStatus::Unknown};
    WorldPoint point;
    WorldPoint normal;
    double distance_cm{};
};

struct TerrainSample {
    WorldPoint position;
    TerrainMovement movement{};
    double radius{};
    double half_height{};
    double step_height{};
    double walkable_floor_z{};
    double floor_clearance{};
    std::uint64_t generation{};
};

std::optional<WorldPoint> survival_skills_waypoint(std::string_view world_name,
                                                   const TerrainSample& sample, WorldPoint goal);

class TerrainSource {
public:
    virtual ~TerrainSource() = default;
    virtual std::optional<TerrainSample> sample(const ObjectRef& world, const ObjectRef& pawn) = 0;
    virtual TerrainHit trace(TerrainProbe probe, const TerrainSample& snapshot,
                             WorldPoint start, WorldPoint end) = 0;
    virtual std::optional<WorldPoint> walking_waypoint(const TerrainSample&, WorldPoint) { return {}; }
    virtual std::optional<double> actor_radius(const ObjectRef&) { return {}; }
    virtual bool interaction_visible(const ObjectRef&, WorldPoint, WorldPoint) { return false; }
    virtual std::string_view reason() const { return {}; }
    virtual void release() {}
};

struct TerrainRequest {
    bool enabled{};
    ObjectRef world;
    ObjectRef pawn;
    std::uint64_t target{};
    std::optional<WorldPoint> goal;
    GuidanceTime now{};
    bool ground_approach{};
    ObjectRef interaction_actor;
    std::optional<WorldPoint> interaction_stand;
};

enum class TerrainStatus { Direct, Planning, Route, Advance, Fallback };

struct TerrainResult {
    TerrainStatus status{TerrainStatus::Direct};
    std::optional<WorldPoint> waypoint;
    unsigned queries{};
    bool around{};
    std::string_view reason;
    std::optional<TerrainMovement> movement;
    bool goal_leg_clear{};
    bool at_interaction_stop{};
};

class TerrainRoute {
public:
    explicit TerrainRoute(TerrainSource& source, unsigned query_budget = 16, bool time_budgeted = true);
    ~TerrainRoute();

    TerrainResult update(const TerrainRequest& request);
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
