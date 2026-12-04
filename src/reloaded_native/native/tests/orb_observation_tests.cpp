#include "../orb_observation.h"

#include <cstdlib>
#include <iostream>

namespace {

using namespace kakarot;
using namespace kakarot::native;

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

constexpr ObjectRef world{1, 0x10000, 1, 2, 3};
constexpr ObjectRef pawn{2, 0x20000, 1, 2, 4};
constexpr TerrainSample sample{{0, 0, 110}, TerrainMovement::Ground, 40, 100, 45, 0.7, 10, 7};

void grounded_pickup_requires_support_and_clearance()
{
    const OrbPlacement orb{"12:3:4", {50, 40, 125}, 25, world.generation, sample.generation};
    unsigned calls = 0;
    const auto admitted = admit_orb(orb, sample, world.generation,
        [&](TerrainProbe probe, WorldPoint start, WorldPoint end) -> std::optional<TerrainHit> {
            ++calls;
            if (probe == TerrainProbe::Line) {
                require(start.z == 40 && end.z == -10, "orb floor probe ignored capsule and pickup dimensions");
                return TerrainHit{TerrainHitStatus::Hit, {50, 40, 0}, {0, 0, 1}, 40};
            }
            require(start.z == 110 && end.z == 110, "orb capsule did not check the measured support center");
            return TerrainHit{TerrainHitStatus::Clear};
        });
    require(admitted.status == OrbAdmissionStatus::Verified && admitted.point.z == 110 && calls == 2,
            "a reachable visible orb did not yield a checked ground pickup center");

    const auto blocked = admit_orb(orb, sample, world.generation,
        [](TerrainProbe probe, WorldPoint, WorldPoint) -> std::optional<TerrainHit> {
            if (probe == TerrainProbe::Line)
                return TerrainHit{TerrainHitStatus::Hit, {50, 40, 0}, {0, 0, 1}, 40};
            return TerrainHit{TerrainHitStatus::Blocked};
        });
    require(blocked.status == OrbAdmissionStatus::Rejected,
            "a blocked capsule endpoint still admitted an orb");

    const auto hovering = admit_orb(orb, sample, world.generation,
        [](TerrainProbe, WorldPoint, WorldPoint) -> std::optional<TerrainHit> {
            return TerrainHit{TerrainHitStatus::Clear};
        });
    require(hovering.status == OrbAdmissionStatus::Rejected, "unsupported air was accepted as a ground pickup");
}

void identity_and_budget()
{
    OrbPlacement orb{"12:3:4", {50, 40, 125}, 25, world.generation, sample.generation};
    unsigned calls = 0;
    const auto exhausted = [&](TerrainProbe, WorldPoint, WorldPoint) -> std::optional<TerrainHit> {
        ++calls;
        return {};
    };
    require(admit_orb(orb, sample, world.generation, exhausted).status == OrbAdmissionStatus::Deferred &&
            calls == 1, "a depleted trace budget emitted an orb pickup point");
    ++orb.generation;
    require(admit_orb(orb, sample, world.generation, exhausted).status == OrbAdmissionStatus::Rejected &&
            calls == 1, "a previous terrain generation probed the current world");

    Unreal421 hd(0, Edition::Hd);
    OrbObservation observation(hd);
    const auto snapshot = observation.observe(world, pawn, sample, {});
    require(snapshot.placements.empty() && snapshot.unavailable.find("HD") != std::string_view::npos,
            "HD exposed placements through an unidentified Original memory layout");
}
}

int main()
{
    grounded_pickup_requires_support_and_clearance();
    identity_and_budget();
}
