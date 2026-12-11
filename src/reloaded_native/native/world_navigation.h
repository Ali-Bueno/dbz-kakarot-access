#pragma once

#include "input.h"
#include "race.h"
#include "terrain_route.h"
#include "ui.h"

#include <memory>

namespace kakarot::native {

enum class QuestKind;
struct QuestItem;

enum class WorldVector { ActorLocation, ActorRotation, CameraRotation, RacePlayer, RaceCheckpoint };

struct VisibilityHit {
    bool blocking{};
    double distance{};
    double normal_z{};
};

// The game-side implementation verifies the exact reflected signatures before
// calling read-only vector getters. All getters run on the viewport thread.
class WorldNavigationSource {
public:
    virtual ~WorldNavigationSource() = default;
    virtual ObjectRef world() const = 0;
    virtual bool in_world(const ObjectRef& object) = 0;
    virtual bool is_a(const ObjectRef& object, std::string_view path) = 0;
    virtual ObjectRef component_owner(const ObjectRef&) { return {}; }
    virtual std::optional<WorldPoint> vector(const ObjectRef& object, WorldVector kind) = 0;
    // Teleports an actor (the race robot back onto its route). The only
    // game-state write the guidance makes; signatures are verified first.
    virtual bool place(const ObjectRef&, WorldPoint, double) { return false; }
    virtual std::optional<MarkerBounds> bounds(const ObjectRef&, bool) { return {}; }
    virtual std::optional<VisibilityHit> visibility_ray(const ObjectRef&, WorldPoint, WorldPoint,
                                                        const ObjectRef& = {}) { return {}; }
    virtual ObjectRef lock_on(Ui&, const ObjectRef&) { return {}; }
    virtual void begin_marker_read(Ui&) {}
    virtual std::vector<std::string> drop_names(Ui&, const ObjectRef&, bool) { return {}; }
    virtual std::optional<std::size_t> references(const ObjectRef& owner, std::string_view member,
                                                   std::size_t offset, std::span<ObjectRef> output) = 0;
};

enum class RadarCommand { None, Toggle, NextCategory, PreviousCategory, NextItem,
                          PreviousItem, Select, Stop };
enum class RadarNotice { None, Waiting, LoadingTimeout, Opened, Empty, Category, Item, Selected, Stopped,
                         Closed, Unavailable, ExploreOn, ExploreOff };

struct RadarFocus {
    std::uint64_t identity{};
    std::string_view category_key;
    std::string_view label_key;
    FieldPositionReport position;
    unsigned index{};
    unsigned count{};
    std::string resolved_label;
    bool rare{};
    std::optional<unsigned> level;
};

struct RadarPickerInput {
    GuidanceTime now{};
    ControllerSnapshot pad;
    RadarCommand keyboard{};
    bool modal_busy{};
    bool can_block_pad{};
    bool can_block_keyboard{};
};

struct RadarPickerResponse {
    RadarNotice notice{};
    std::optional<RadarFocus> focus;
    bool lease_pad{};
    bool lease_keyboard{};
    // Set when the picker opens: each listed group and its row count, for the log.
    std::string summary;
};

struct RaceTimerReading {
    std::string title;
    std::string text;
    std::optional<unsigned> seconds;
};

struct RaceStatusReading {
    std::string checkpoint;
    std::array<RaceTimerReading, 2> timers;
    std::optional<unsigned> distance_m;
    // 1 when the robot was put back on the route this update, -1 when that failed.
    int recovered{};
};

struct WorldNavigationObservation {
    GuidanceTime now{};
    bool gameplay{};
    bool transition{};
    bool muted{};
    bool autotrack{true};
    bool stick_pushed{};
    std::span<const QuestItem> requirements;
};

struct WorldNavigationResponse {
    FieldResponse field;
    RaceResponse race;
    std::optional<RadarFocus> tracking_started;
    // Why that target, for the log.
    std::string tracking_reason;
    // Log only: what a hunting area held when it was reached with no animal to track.
    std::string hunt_report;
    std::array<GuidanceCue, 2> explore_cues{};
    unsigned explore_cue_count{};
    std::optional<RadarFocus> explore_focus;
    bool field_open{};
    std::optional<PlanarHeading> camera;
    std::optional<TerrainResult> terrain;
    bool announce_terrain{};
    bool side_objective_unavailable{};
    bool sweep_done{};
    std::optional<RadarFocus> enemy_near;
    std::string_view stealth_key;
    std::optional<RadarFocus> aiming_at;
};

enum class CompanionNotice { Unavailable, Tracking, Quest };

struct CompanionResponse {
    CompanionNotice notice{};
    std::optional<RadarFocus> focus;
};

// The runtime owns speech, audio playback and the actual input leases. The
// picker reports which leases it needs while the player owns its modal.
class WorldNavigation {
public:
    explicit WorldNavigation(Unreal421& engine);
    explicit WorldNavigation(WorldNavigationSource& source, TerrainSource* terrain = nullptr);
    ~WorldNavigation();

    WorldNavigationResponse observe(Ui& ui, const WorldNavigationObservation& input);
    RadarPickerResponse picker(Ui& ui, const RadarPickerInput& input);
    void objective_changed(std::optional<QuestKind> advanced, std::optional<QuestKind> finished,
                           bool autotrack, GuidanceTime now) noexcept;
    CompanionResponse cycle_companion(Ui& ui);
    bool toggle_radar() noexcept;
    bool toggle_route() noexcept;
    bool picker_open() const noexcept;
    std::optional<RadarFocus> picker_focus() const;
    std::optional<RadarFocus> tracking() const;
    std::optional<TerrainStatus> route_status() const noexcept;
    bool side_objective_missing() const noexcept;
    const std::optional<RaceStatusReading>& race_status() const noexcept;
    void reset() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
