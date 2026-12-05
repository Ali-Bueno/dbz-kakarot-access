#pragma once

#include "guidance.h"

#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

namespace kakarot::native {

struct OrbCandidate {
    std::string id;
    // Current visible anchor resolved to a terrain-checked pickup point.
    WorldPoint point;
    std::uint64_t world{};
    std::uint64_t generation{};
    bool visible{};
    bool available{};
    bool ordinary{};
};

struct OrbLegRequest {
    WorldPoint origin;
    WorldPoint destination;
};

enum class OrbLegStatus { Missing, Unavailable, Complete };

struct OrbLegResult {
    OrbLegStatus status{OrbLegStatus::Missing};
    std::span<const WorldPoint> points;
};

struct OrbExcursion {
    std::string id;
    std::vector<std::string> orb_ids;
    std::vector<WorldPoint> points;
    std::size_t rejoin{}; // Index into the baseline supplied to choose.
    double extra_cm{};
    std::uint64_t generation{};
    std::uint64_t selection{};
};

struct OrbPlan {
    std::optional<OrbExcursion> excursion;
    std::optional<OrbLegRequest> missing;
};

class OrbDetours {
public:
    // A returned view need only be valid until the next cache lookup.
    using Lookup = std::function<OrbLegResult(const OrbLegRequest&)>;

    // Keep the same ledger across route pauses, replans, and pawn geometry changes.
    void begin_trip(std::uint64_t world, std::uint64_t target, double initial_length_cm);
    void reset() noexcept;
    double remaining_cm() const noexcept;

    // The baseline starts at origin followed by the validated forward waypoint.
    // Lookup reads a cache. Only the scheduler runs the reported missing leg,
    // under the same trace budget as the baseline and its live waypoint checks.
    OrbPlan choose(WorldPoint origin, WorldPoint goal, std::span<const WorldPoint> baseline,
                   std::span<const OrbCandidate> candidates, std::uint64_t generation,
                   const Lookup& lookup);
    bool commit(const OrbExcursion& excursion);
    // A vanished or changed placement requires fresh baseline planning.
    bool still_visible(std::span<const OrbCandidate> candidates, std::uint64_t generation) const;
    // Cancelling and completing both clear the active selection and retain its charge.
    void finish() noexcept;

private:
    struct Active {
        std::string id;
        WorldPoint point;
        double extra_cm{};
        std::uint64_t generation{};
        std::uint64_t selection{};
        bool committed{};
    };

    std::uint64_t world_{};
    std::uint64_t target_{};
    std::uint64_t selection_{};
    double budget_cm_{};
    double spent_cm_{};
    std::optional<Active> active_;
    std::unordered_set<std::string> done_;
};

}
