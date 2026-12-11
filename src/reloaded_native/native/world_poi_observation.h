#pragma once

#include "world_navigation.h"

#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace kakarot::native {

enum class WorldPoiKind { Npc, Exit, Pickup, Medal, Mining, Hunt, Enemy, Villainous, Drone, Site,
                          Course, Fishing, Shop };

struct WorldPoi {
    ObjectRef actor;
    WorldPoint position;
    WorldPoiKind kind{};
    std::string label;
    std::string_view label_key;
    bool stateful{};
    bool rare{};
    std::optional<unsigned> level;
    std::vector<std::string> drop_names;
    bool living{};
};

// Extend the radar with current, visible field actors outside the minimap lists.
class WorldPoiObservation {
public:
    // The spoken name of a character actor (speakerID, CharacterName, then its Cpl code).
    std::string character_name(Ui& ui, const ObjectRef& actor);
    // A game message by id, or empty when it is unknown or this update's lookups are spent.
    std::string message_text(std::string_view id) { return resolve(id); }
    using Message = std::function<std::optional<std::string>(std::string_view)>;

    explicit WorldPoiObservation(Message message = {});
    explicit WorldPoiObservation(Unreal421& engine);

    // Call while the field radar owns the current world and can read actor state.
    // Revalidate the selected row before announcing or following it.
    std::span<const WorldPoi> update(WorldNavigationSource& source, Ui& ui, ObjectRef world,
                                     WorldPoint player, GuidanceTime now);
    std::optional<WorldPoi> revalidate(WorldNavigationSource& source, Ui& ui, ObjectRef world,
                                        ObjectRef actor, WorldPoiKind kind, WorldPoint player);
    // Log only: how many animals are loaded and why the nearest one is or is not listed.
    std::string animals_report(WorldNavigationSource& source, Ui& ui, WorldPoint player);
    bool ready() const noexcept { return ready_; }
    std::uint64_t revision() const noexcept { return revision_; }
    void request_refresh() noexcept;
    void reset();

private:
    struct Cached {
        WorldPoi poi;
        std::size_t bank{};
        ObjectRef indexed;
    };

    std::string resolve(std::string_view id);
    bool mined_out(Ui& ui, const ObjectRef& deposit, double range_cm);
    void sweep(WorldNavigationSource& source, Ui& ui, WorldPoint player, GuidanceTime now);
    std::optional<WorldPoi> read(WorldNavigationSource& source, Ui& ui, ObjectRef indexed,
                                  std::size_t bank, WorldPoint player, bool catalog);

    Message message_;
    ObjectRef world_;
    std::vector<Cached> observed_;
    std::vector<WorldPoi> published_;
    std::vector<ObjectRef> pending_;
    std::unordered_map<std::string, std::string> names_;
    std::unordered_set<std::uint64_t> mined_;
    std::optional<GuidanceTime> next_;
    std::size_t bank_{}, offset_{}, prune_{};
    std::uint64_t revision_{};
    unsigned lookups_{6};
    bool ready_{}, sweeping_{}, pending_loaded_{};
};

}
