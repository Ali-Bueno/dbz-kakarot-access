#pragma once

#include "guidance.h"
#include "ue421.h"

#include <memory>

namespace kakarot::native {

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

// The character's own movement state: acceleration is the player's input (any device), speed
// what the world let it do.
struct TerrainMotion {
    double acceleration{};
    double speed{};
};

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
    virtual std::optional<TerrainMotion> motion(const ObjectRef&) { return {}; }
    virtual void release() {}
};

struct TerrainRequest {
    bool enabled{};
    ObjectRef world;
    ObjectRef pawn;
    std::uint64_t target{};
    std::optional<WorldPoint> goal;
    GuidanceTime now{};
    bool orb_detours{};
    bool ground_approach{};
    ObjectRef interaction_actor;
    std::optional<WorldPoint> interaction_stand;
};

enum class TerrainStatus { Direct, Planning, Route, Advance, Fallback };
enum class OrbRouteEvent { None, Detour, Rejoin };

struct TerrainResult {
    TerrainStatus status{TerrainStatus::Direct};
    std::optional<WorldPoint> waypoint;
    unsigned queries{};
    bool around{};
    std::string_view reason;
    OrbRouteEvent orb_event{OrbRouteEvent::None};
    std::string_view orb_unavailable;
    std::optional<TerrainMovement> movement;
    bool goal_leg_clear{};
    bool at_interaction_stop{};
    // The player has pushed for a while without moving: blocked by something the route cannot see
    // (an unwalkable slope, a ledge). Independent of the route status.
    bool stuck{};
    // The route leads out of a building first, so it may start away from the target.
    bool leaving{};
};

class TerrainRoute {
public:
    explicit TerrainRoute(Unreal421& engine);
    explicit TerrainRoute(TerrainSource& source, unsigned query_budget = 16);
    ~TerrainRoute();

    TerrainResult update(const TerrainRequest& request);
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
