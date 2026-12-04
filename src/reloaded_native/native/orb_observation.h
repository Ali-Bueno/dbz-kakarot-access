#pragma once

#include "terrain_route.h"

#include <functional>

namespace kakarot::native {

// The collector supplies a placement only after proving the Native actor's
// render state and the availability of this particular ordinary orb.
struct OrbPlacement {
    std::string id;
    WorldPoint point;
    std::optional<double> pickup_radius;
    std::uint64_t world{};
    std::uint64_t generation{};
};

struct OrbSnapshot {
    std::span<const OrbPlacement> placements;
    std::string_view unavailable;
};

class OrbObservation {
public:
    explicit OrbObservation(Unreal421& engine);
    ~OrbObservation();

    OrbSnapshot observe(const ObjectRef& world, const ObjectRef& pawn,
                        const TerrainSample& terrain, GuidanceTime now);
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

enum class OrbAdmissionStatus { Rejected, Deferred, Verified };

struct OrbAdmission {
    OrbAdmissionStatus status{OrbAdmissionStatus::Rejected};
    WorldPoint point;
};

// An empty probe result means the shared budget was used up. A clear trace is
// an affirmative result from the validated collision provider.
using OrbProbe = std::function<std::optional<TerrainHit>(TerrainProbe, WorldPoint, WorldPoint)>;

OrbAdmission admit_orb(const OrbPlacement& orb, const TerrainSample& terrain,
                       std::uint64_t world, const OrbProbe& probe);

}
